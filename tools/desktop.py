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


def snapshot_renderer(*options):
    # SDL3's SDL2 compatibility layer rounds software rasterization differently.
    # Only the golden-image test loads this library. Real windows use the host SDL.
    from mobile_deps import prepare
    source = prepare(components={"SDL2"})["SDL2"]
    output = BUILD / "snapshot-runtime" / source.name
    run("cmake", "-S", source, "-B", output, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_POLICY_VERSION_MINIMUM=3.5", "-DSDL_STATIC=OFF", "-DSDL_TEST=OFF", "-DSDL_TESTS=OFF", *options)
    run("cmake", "--build", output, "--target", "SDL2", "--parallel", JOBS)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", choices=("Release", "Debug", "RelWithDebInfo"), default="Release")
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("build")
    commands.add_parser("test")
    driver = commands.add_parser("driver")
    driver.add_argument("source", type=Path)
    driver.add_argument("-D", dest="definitions", action="append", default=[])
    driver.add_argument("--output", type=Path)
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
    if os.name == "nt":
        from windows_sdk import prepare
        settings += ["-A", "x64", f"-DGLYPH_VC_SDK={prepare()}"]
    if args.action == "driver":
        directory = BUILD / "consumer-driver"
        run("cmake", "-S", ROOT, "-B", directory, *settings,
            f"-DGLYPH_DRIVER_SOURCE={args.source.resolve(strict=True)}",
            "-DGLYPH_DRIVER_DEFINITIONS=" + ";".join(args.definitions))
        binary = build(directory, "glyph_driver", args.config, JOBS)
        driver = binary.with_name("glyph_driver" + binary.suffix)
        if args.output:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(driver, args.output)
            driver = args.output.resolve()
        print(driver)
        return
    if reference:
        settings.append(f"-DGLYPH_SNAPSHOT_SDL_DIR={snapshot_renderer()}")
    run("cmake", "-S", ROOT, "-B", BUILD, *settings)
    binary = build(BUILD, None if testing else "glyph", args.config, JOBS)
    if testing:
        run("ctest", "--test-dir", BUILD, "-C", args.config, "--output-on-failure")
    elif args.action == "run":
        run(binary, "--desktop", args.scene.resolve(),
            *([] if args.frames is None else ["--frames", str(args.frames)]))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as error:
        sys.exit(f"Desktop build failed: {error}")
    except subprocess.CalledProcessError as error:
        sys.exit(error.returncode)
