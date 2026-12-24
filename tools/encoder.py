"""Resolve a pinned build-only FFmpeg with libvorbis, without modifying global Python."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile

TOOLS = Path(__file__).resolve().parent
REQUIREMENTS = TOOLS / "encoder-requirements.txt"
CACHE = TOOLS.parent / "build/encoder" / hashlib.sha256(REQUIREMENTS.read_bytes()).hexdigest()[:16]


# The pinned Linux x86_64 wheel includes the git revision in its version token.
VERSIONS = {"9.0", "9.0.2", "9.0.2-essentials_build-www.gyan.dev", "n9.0.2-17-g2a571b6068-20260930"}


def check(binary):
    output = subprocess.check_output([binary, "-version"], text=True)
    fields = output.split()
    if (len(fields) < 3 or fields[:2] != ["ffmpeg", "version"]
            or fields[2] not in VERSIONS or "--enable-libvorbis" not in fields):
        raise ValueError(f"Expected FFmpeg 9.0 or 9.0.2 with libvorbis at {binary}")
    return binary


def resolve(cache=CACHE, *, offline=False):
    def binary(folder):
        files = list((folder / "imageio_ffmpeg/binaries").glob("ffmpeg-*"))
        if len(files) != 1:
            raise RuntimeError(f"Expected one FFmpeg binary under {folder}. Move this cache aside and retry.")
        return check(files[0])

    if not cache.exists():
        if offline:
            raise FileNotFoundError(f"Missing encoder in {cache}. Run tools/encoder.py online first.")
        cache.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=cache.parent) as temp:
            stage = Path(temp) / "package"
            subprocess.run([sys.executable, "-m", "pip", "install", "--disable-pip-version-check",
                            "--no-deps", "--only-binary=:all:", "--require-hashes", "--no-compile",
                            "--target", stage, "-r", REQUIREMENTS], check=True, stdout=sys.stderr)
            binary(stage)
            try:
                stage.rename(cache)
            except OSError:
                if not cache.exists():
                    raise
    return binary(cache)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--offline", action="store_true", help="Only use the installed encoder")
    parser.add_argument("--check", type=Path)
    args = parser.parse_args()
    try:
        print(check(args.check.resolve(strict=True)) if args.check else resolve(offline=args.offline))
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Encoder setup failed: {error}\n")
