"""Build the two reference renderers for Linux CTest. No system installation."""
import os
from pathlib import Path
import shutil
import subprocess

from desktop import snapshot_renderer
from mobile_deps import install

CACHE = Path(__file__).resolve().parents[1] / "build/test-media"


def build(name, url, sha, *options):
    source = install(CACHE, name, url, sha, os.getenv("GLYPH_OFFLINE") == "1")
    output = CACHE / (name + "-build")
    subprocess.run(["cmake", "-S", source, "-B", output, "-G", "Ninja",
                    "-DCMAKE_BUILD_TYPE=Release", *options], check=True)
    subprocess.run(["cmake", "--build", output, "--parallel", "4"], check=True)
    return output


def main():
    # Match the Apple adapter test's SDL2 compatibility renderer. Classic SDL2
    # truncates a fractional scene by one row at 1344x1032.
    sdl = build("SDL3-3.4.20",
                "https://github.com/libsdl-org/SDL/releases/download/release-3.4.20/SDL3-3.4.20.tar.gz",
                "f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f",
                "-DSDL_TEST_LIBRARY=OFF", "-DSDL_TESTS=OFF", "-DSDL_UNIX_CONSOLE_BUILD=ON",
                "-DSDL_X11=OFF", "-DSDL_WAYLAND=OFF", "-DSDL_OPENGL=OFF", "-DSDL_OPENGLES=OFF",
                "-DSDL_VULKAN=OFF", "-DSDL_GPU=OFF")
    compat = build("sdl2-compat-2.32.74",
                   "https://github.com/libsdl-org/sdl2-compat/releases/download/release-2.32.74/"
                   "sdl2-compat-2.32.74.tar.gz",
                   "ec68abde77e2e459c8abc4f9587b8976b5d2a657b2bfda2fb3a079b0f8924588",
                   f"-DSDL3_INCLUDE_DIRS={CACHE}/SDL3-3.4.20/include", "-DSDL2COMPAT_TESTS=OFF")
    # Golden frames use classic SDL's scalar alpha blending. x86 MMX
    # rounds the individual colour channels differently from the ARM baseline.
    classic = snapshot_renderer("-DSDL_MMX=OFF", "-DCMAKE_C_FLAGS=-mno-mmx")
    ft = build("freetype-VER-2-15-0",
               "https://codeload.github.com/freetype/freetype/tar.gz/refs/tags/VER-2-15-0",
               "87c7f1f8699b91e89f773f7dcfa505b044e1dae67f62a55d4e29c3afdcac4fb8",
               "-DBUILD_SHARED_LIBS=ON", "-DFT_DISABLE_HARFBUZZ=ON")
    for folder, libraries in {
        "adapter": [sdl / "libSDL3.so.0", compat / "libSDL2-2.0.so.0"],
        "snapshots": [classic / "libSDL2-2.0.so.0", ft / "libfreetype.so.6"],
    }.items():
        dest = CACHE / folder
        dest.mkdir(exist_ok=True)
        for lib in libraries:
            shutil.copyfile(lib, dest / lib.name)


if __name__ == "__main__":
    main()
