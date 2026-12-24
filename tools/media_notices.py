"""Collect Glyph runtime notices from the dependency sources used for a build."""
import argparse
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[1]


def common(output, freetype):
    output.mkdir(parents=True, exist_ok=True)
    stb(output, ROOT / "src/third_party/stb_image.h")
    for path, label in (("docs/FTL.TXT", "FTL"), ("LICENSE.TXT", "License"),
                        ("src/bdf/README", "BDF"), ("src/pcf/README", "PCF")):
        shutil.copyfile(freetype / path, output / f"FreeType-{label}.txt")
    for path, label in (("src/gzip/zlib.h", "zlib"), ("src/autofit/ft-hb.c", "HarfBuzz")):
        source = (freetype / path).read_text(encoding="utf-8")
        (output / f"FreeType-{label}.txt").write_text(source[:source.index("*/") + 2] + "\n", encoding="utf-8")


def stb(output, header):
    source = header.read_text(encoding="utf-8")
    (output / (header.stem + ".txt")).write_text(
        source[source.rindex("ALTERNATIVE A - MIT License"):].removesuffix("*/\n"), encoding="utf-8")


def native(output, image, ttf, mixer, *, sdl=None, compat=None, sdl3=None):
    common(output, ttf / "external/freetype")
    stb(output, mixer / "src/codecs/stb_vorbis/stb_vorbis.h")
    libraries = {"SDL2_image": image, "SDL2_ttf": ttf, "SDL2_mixer": mixer}
    if sdl:
        libraries["SDL2"] = sdl
    else:
        libraries.update({"sdl2-compat": compat, "sdl3": sdl3})
    for name, folder in libraries.items():
        shutil.copyfile(folder / "LICENSE.txt", output / (name + ".txt"))


def web(output, ports, emscripten):
    # Match the ports selected by tools/build-web.sh. Do not silently use
    # another SDK's sources if multiple releases share a cache.
    common(output, ports / "freetype/freetype-VER-2-13-3")
    shutil.copyfile(emscripten / "LICENSE", output / "Emscripten.txt")
    for name, source in {
        "SDL2": "sdl2/SDL-release-2.32.8/LICENSE.txt",
        "SDL2_image": "sdl2_image/SDL_image-release-2.6.0/LICENSE.txt",
        "SDL2_ttf": "sdl2_ttf/SDL_ttf-release-2.20.2/LICENSE.txt",
        "SDL2_mixer": "sdl2_mixer/SDL_mixer-release-2.8.0/LICENSE.txt",
        "HarfBuzz": "harfbuzz/harfbuzz-3.2.0/COPYING",
        "libjpeg": "libjpeg/jpeg-9f/README",
        "libpng": "libpng/libpng-1.6.39/LICENSE",
        "zlib": "zlib/zlib-1.3.1/LICENSE",
        "libogg": "ogg/libogg-1.3.5/COPYING",
        "libvorbis": "vorbis/libvorbis-1.3.7/COPYING",
    }.items():
        shutil.copyfile(ports / source, output / (name + ".txt"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    targets = parser.add_subparsers(required=True)
    for name, function, fields in [
        ("web", web, "output ports emscripten"),
        ("mac", native, "output image ttf mixer compat sdl3"),
    ]:
        target = targets.add_parser(name)
        target.set_defaults(function=function)
        for field in fields.split():
            target.add_argument(field, type=Path)
    args = vars(parser.parse_args())
    args.pop("function")(**args)
