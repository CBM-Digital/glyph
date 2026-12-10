"""Install a signed simulator ZIP twice on a disposable phone with app sockets denied."""

import argparse
import json
import os
from pathlib import Path
import plistlib
import subprocess
import tempfile
import time

TOOLS = Path(__file__).resolve().parent
os.environ.setdefault("DEVELOPER_DIR", "/Applications/Xcode.app/Contents/Developer")


def sim(*args, **kwargs):
    return subprocess.check_output(["xcrun", "simctl", *args], text=True, **kwargs).strip()


def check(archive, output, seed=None):
    output.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp).resolve()
        subprocess.run(["ditto", "-x", "-k", archive, work], check=True)
        (app,) = work.glob("*.app")
        subprocess.run(["codesign", "--verify", "--strict", app], check=True)
        identifier = plistlib.loads((app / "Info.plist").read_bytes())["CFBundleIdentifier"]
        libraries = []
        for source in ("simulator_offline", "simulator_probe"):
            lib = work / (source + ".dylib")
            subprocess.run(
                [
                    "xcrun",
                    "--sdk",
                    "iphonesimulator",
                    "clang",
                    "-dynamiclib",
                    "-target",
                    "arm64-apple-ios15.0-simulator",
                    TOOLS / (source + ".c"),
                    "-o",
                    lib,
                ],
                check=True,
            )
            libraries.append(str(lib))
        runtimes = json.loads(sim("list", "runtimes", "-j"))["runtimes"]
        ios = [r for r in runtimes if r["isAvailable"] and ".iOS-" in r["identifier"]]
        runtime = max(ios, key=lambda r: tuple(map(int, r["version"].split("."))))
        device = sim(
            "create",
            "Glyph Export QA",
            "com.apple.CoreSimulator.SimDeviceType.iPhone-16",
            runtime["identifier"],
        )
        try:
            sim("bootstatus", device, "-b", timeout=420)
            for visit in ("first", "restart"):
                sim("install", device, app)
                data = Path(sim("get_app_container", device, identifier, "data"))
                profile = data / "Library/Application Support/Glyph/Arcade/profile.glyphdata"
                if visit == "first" and seed:
                    profile.parent.mkdir(parents=True, exist_ok=True)
                    profile.write_bytes(seed.read_bytes())
                if (
                    visit == "restart"
                    and profile.read_bytes() != (output / "first.glyphdata").read_bytes()
                ):
                    raise RuntimeError("Reinstall changed the saved profile")
                previous = profile.read_bytes() if profile.exists() else None
                marker = data / "tmp" / ("network-" + visit)
                env = dict(
                    os.environ,
                    SIMCTL_CHILD_DYLD_INSERT_LIBRARIES=":".join(libraries),
                    SIMCTL_CHILD_GLYPH_NETWORK_MARKER=str(marker),
                )
                pid = sim("launch", device, identifier, env=env).split()[-1]
                for _ in range(180):
                    if (
                        marker.is_file()
                        and marker.read_text() == pid
                        and profile.is_file()
                        and profile.read_bytes() != previous
                    ):
                        break
                    time.sleep(0.25)
                else:
                    raise RuntimeError(
                        f"No verified offline startup or new profile write for {visit}"
                    )
                time.sleep(3)
                sim("io", device, "screenshot", output / (visit + ".png"))
                sim("terminate", device, identifier)
                primary = profile.read_bytes()
                if not primary or primary != profile.with_suffix(".glyphdata.bak").read_bytes():
                    raise RuntimeError(f"Missing or mismatched backup on {visit}")
                (output / (visit + ".glyphdata")).write_bytes(primary)
                print(f"{runtime['name']} {visit} PID {pid} verified socket denial and backup")
        finally:
            subprocess.run(["xcrun", "simctl", "shutdown", device])
            sim("delete", device)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("output", type=Path, help="New directory for captures and profiles")
    parser.add_argument("--seed", type=Path)
    check(**vars(parser.parse_args()))
