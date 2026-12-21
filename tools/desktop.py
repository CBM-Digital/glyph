"""Configure and build the media-enabled desktop player, run a game or test Glyph."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

from player_build import build

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
JOBS = str(min(6, os.cpu_count() or 1))


def run(*args):
    subprocess.run(args, check=True)


def snapshot_renderer():
    # SDL3's SDL2 compatibility layer rounds software rasterization differently.
    # Only the golden-image test loads this library. Real windows use the host SDL.
    from mobile_deps import prepare
    source = prepare(components={"SDL2"})["SDL2"]
    output = BUILD / "snapshot-runtime" / source.name
    run("cmake", "-S", source, "-B", output, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_POLICY_VERSION_MINIMUM=3.5", "-DSDL_STATIC=OFF", "-DSDL_TEST=OFF", "-DSDL_TESTS=OFF")
    run("cmake", "--build", output, "--target", "SDL2", "--parallel", JOBS)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", choices=("Release", "Debug", "RelWithDebInfo"), default="Release")
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("build")
    commands.add_parser("test")
    play = commands.add_parser("run")
    play.add_argument("scene", type=Path)
    play.add_argument("--frames", type=int)
    args = parser.parse_args()
    testing = args.action == "test"
    reference = testing and sys.platform == "darwin"
    required = ["cmake"] + (["ctest"] if testing else []) + (["ninja", "curl"] if reference else [])
    for program in required:
        if not shutil.which(program):
            parser.error(f"Missing desktop build tool: {program}")
    if args.action == "run" and not args.scene.is_file():
        parser.error(f"Missing scene: {args.scene}")
    settings = [f"-DCMAKE_BUILD_TYPE={args.config}", "-DGLYPH_REQUIRE_MEDIA=ON"]
    if reference:
        settings.append(f"-DGLYPH_SNAPSHOT_SDL_DIR={snapshot_renderer()}")
    run("cmake", "-S", ROOT, "-B", BUILD, *settings)
    build(BUILD, None if testing else "glyph", args.config, JOBS)
    if testing:
        run("ctest", "--test-dir", BUILD, "-C", args.config, "--output-on-failure")
    elif args.action == "run":
        name = "glyph.exe" if os.name == "nt" else "glyph"
        binary = BUILD / name
        if not binary.exists():
            binary = BUILD / args.config / name
        run(binary, "--desktop", args.scene.resolve(),
            *([] if args.frames is None else ["--frames", str(args.frames)]))


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        sys.exit(error.returncode)
