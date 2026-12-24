"""End-to-end neutral consumer. Run from a clean checkout with a native target."""
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[2]
CLI = ROOT / "tools/release.py"


def png():
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 192, 192, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress((b"\0" + b"\x11\x88\xcc\xff" * 192) * 192)) + chunk(b"IEND", b""))


def run(*args):
    subprocess.run([sys.executable, CLI, *args], check=True)


def main(target):
    sha = subprocess.check_output(["git", "-C", ROOT, "rev-parse", "HEAD"], text=True).strip()
    work = ROOT / "build/release-test"
    work.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp)
        bundle = source / "game"
        bundle.mkdir()
        script = (ROOT / "examples/moving-rect/game.glyph").read_text()
        script = script.replace(":title", ":profile-schema 1 :pause :game :title").replace(
            "(core/update state :x + (* 100 dt))",
            "(do (profile/set :count (+ 1 (profile/get :count 0))) (core/update state :x + (* 100 dt)))")
        (bundle / "game.glyph").write_text(script)
        (source / "icon.png").write_bytes(png())
        (source / "credits").mkdir()
        (source / "credits/Fixture.txt").write_text("Neutral fixture")
        game = dict(id="Rect", identifier="org.example.rect", version="1.2.3", build=4,
                    title="Moving Rect", appName="Moving Rect", executable="Test Game",
                    profileDirectory="Rect Test", profileFile="profile.dat",
                    gameRevision=sha, engineRevision=sha, notices="credits",
                    requires=dict(api=1, common=["gamePause"]), windows=dict(icon="icon.png"),
                    web=dict(size=[360, 640]))
        config = source / "config.json"
        config.write_text(json.dumps(game))
        out = work / target
        run("export", target, bundle, out, "--config", config, "--game-root", ROOT, "--game-revision", sha,
            *(["--smoke"] if target in ("mac", "windows") else []))
        run("verify", out, "--targets", target, "--game-revision", sha)
        run("verify-receipts", out / "receipt.json", "--targets", target, "--game-revision", sha)
        receipt = json.loads((out / "receipt.json").read_text())
        assert any(name.endswith("/Fixture.txt") for name in receipt["files"])
        payload = source / receipt["payload"]
        run("publish", out, "--payload", payload, "--archive", source / "game.zip")
        run("publish", out, "--payload", payload)
        if target in ("windows", "mac"):
            env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
                       GLYPH_SMOKE_FRAMES="8", LOCALAPPDATA=tmp)
            profile = source / "Rect Test/profile.dat"
            if target == "windows":
                cmd = [payload / "Test Game.exe"]
                env.pop("GLYPH_PROFILE_PATH", None)
            else:
                cmd = [payload / "Contents/MacOS/Test Game", "--frames", "8"]
                env["GLYPH_PROFILE_PATH"] = str(profile)
            count = 0
            for _ in range(2):
                subprocess.run(cmd, env=env, cwd=tmp, timeout=30, check=True)
                current = int(re.search(r":count (\d+)", profile.read_text())[1])
                assert current > count, "Save was not reopened"
                count = current
            assert Path(str(profile) + ".bak").is_file()


if __name__ == "__main__":
    main(sys.argv[1])
