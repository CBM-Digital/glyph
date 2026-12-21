"""Check an engine checkout, target prerequisites and optional linked player."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
INFO = json.loads((ROOT / "engine.json").read_text())
TOOLS = {
    "desktop": ("cmake", "pkg-config"),
    "web": ("git", "bash", "cmake", "ninja"),
    "ios": ("curl", "cmake", "ninja", "xcrun", "codesign", "ditto"),
    "android": ("curl",),
}


def revision():
    if not (ROOT / ".git").exists() or not shutil.which("git"):
        return "unknown"
    return subprocess.check_output(["git", "-C", ROOT, "rev-parse", "HEAD"], text=True).strip()


def require(target, report, requirements, expected):
    if report.get("version") != INFO["version"]:
        raise ValueError(
            f"Expected Glyph {INFO['version']}, found {report.get('version', 'unknown')}. Rebuild {target}."
        )
    if report.get("target") != target or report.get("api") != requirements.get("api", INFO["api"]):
        raise ValueError(f"Incompatible {target} player or API level. Found {report}")
    if expected != "unknown" and report.get("revision") != expected:
        raise ValueError(
            f"Expected Glyph {expected}, found {report.get('revision', 'unknown')}. Check the checkout and rebuild {target}."
        )
    missing = [
        key
        for group in ("common", target)
        for key in requirements.get(group, [])
        if report.get(key) is not True
    ]
    if missing:
        raise ValueError(f"Missing {target} capabilities: {', '.join(missing)}")


def prerequisites(target):
    missing = [name for name in TOOLS[target] if not shutil.which(name)]
    if missing:
        raise ValueError(f"Missing {target} tools: {', '.join(missing)}")
    if target == "android":
        from build_android import export_tools

        export_tools()
    if target == "ios":
        env = os.environ.copy()
        env.setdefault("DEVELOPER_DIR", "/Applications/Xcode.app/Contents/Developer")
        subprocess.run(
            ["xcrun", "--sdk", "iphonesimulator", "--show-sdk-path"],
            env=env,
            stdout=subprocess.DEVNULL,
            check=True,
        )
    if target == "desktop":
        subprocess.run(
            [
                "pkg-config",
                "--print-errors",
                "--exists",
                "sdl2",
                "SDL2_image",
                "SDL2_ttf",
                "SDL2_mixer",
            ],
            check=True,
        )


def check(target, pin=None, requirements=None, built=False, ensure=False, config=None):
    current = revision()
    expected = pin.read_text().strip() if pin else current
    if pin and not re.fullmatch("[0-9a-f]{40}", expected):
        raise ValueError(f"Expected a full Git revision in {pin}")
    report = dict(version=INFO["version"], api=INFO["api"], revision=current, target=target)
    report.update(dict.fromkeys(INFO["common"] + INFO[target], True))
    needs = json.loads(requirements.read_text()) if requirements else {}
    require(target, report, needs, expected)
    prerequisites(target)
    if ensure:
        if target == "desktop":
            command = [sys.executable, ROOT / "tools/desktop.py", "--config", config or "Release", "build"]
        elif target == "web":
            command = ["bash", ROOT / "tools/build-web.sh"]
            if config == "compat":
                command.append("--no-wasm-exceptions")
            elif config not in (None, "native"):
                raise ValueError("Web configuration must be native or compat")
        else:
            raise ValueError("Use the mobile packager for this target")
        subprocess.run(command, check=True, stdout=sys.stderr)
    if built or ensure:
        if target == "desktop":
            binary = ROOT / "build/glyph"
            if sys.platform == "win32":
                binary = binary.with_suffix(".exe")
                if not binary.exists():
                    binary = binary.parent / (config or "Release") / binary.name
            report = json.loads(subprocess.check_output([binary, "--capabilities"], text=True))
        elif target == "web":
            player = ROOT / "build/web/player"
            for name in ("glyph.js", "glyph.wasm"):
                if not (player / name).is_file():
                    raise ValueError(f"Missing {player / name}. Run tools/build-web.sh")
            report = json.loads((player / "capabilities.json").read_text())
        else:
            raise ValueError("--built supports desktop and web players")
        require(target, report, needs, expected)
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=TOOLS)
    parser.add_argument("--pin", type=Path)
    parser.add_argument("--requirements", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--built", action="store_true")
    mode.add_argument("--ensure", action="store_true", help="Build incrementally, then verify the player")
    parser.add_argument("--config", help="Desktop build type or web native/compat")
    try:
        print(json.dumps(check(**vars(parser.parse_args())), sort_keys=True))
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Glyph setup failed: {error}\n")
