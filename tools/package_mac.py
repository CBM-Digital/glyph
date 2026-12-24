"""Complete a staged Glyph .app with a relocatable PNG, WAV and Vorbis runtime."""

import argparse
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

import media_notices
import mobile_deps

ROOT = Path(__file__).resolve().parents[1]
OFF = {
    "image": "AVIF BMP GIF JPG JXL LBM PCX PNM QOI SVG TGA TIF WEBP XCF XPM XV JPG_SAVE PNG_SAVE SAMPLES BACKEND_STB",
    "ttf": "SAMPLES HARFBUZZ",
    "mixer": "CMD FLAC GME MOD MP3 MIDI OPUS WAVPACK SAMPLES",
}


def build(name, source):
    out = ROOT / "build/mac-media" / source.name
    prefix = "SDL2" + name.upper()
    flags = [f"-D{prefix}_{opt}=OFF" for opt in OFF[name].split()]
    if name == "ttf":
        flags += ["-DSDL2TTF_VENDORED=ON"]
    if name == "mixer":
        flags += ["-DSDL2MIXER_VORBIS=STB", "-DSDL2MIXER_WAVE=ON"]
    subprocess.run(
        [
            "cmake",
            "-S",
            source,
            "-B",
            out,
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
            "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-headerpad_max_install_names",
            *flags,
        ],
        check=True,
    )
    subprocess.run(["cmake", "--build", out, "--parallel", "5"], check=True)
    return out


def run(*args, **options):
    return subprocess.run(args, check=True, **options)


def output(*args):
    return subprocess.check_output(args, text=True)


def relocate(path, names):
    dylib = path.suffix == ".dylib"
    deps = [s.strip().split(" (")[0] for s in output("otool", "-L", path).splitlines()[1:]]
    options = ["install_name_tool"]
    if dylib:
        options += ["-id", "@loader_path/" + path.name]
    for dep in deps[1 if dylib else 0 :]:
        if dep.startswith(("/usr/lib/", "/System/Library/")):
            continue
        name = Path(dep).name
        if name not in names:
            raise ValueError(f"{path.name} requires unpackaged library {dep}")
        prefix = "@loader_path/" if dylib else "@executable_path/../Frameworks/"
        if dep != prefix + name:
            options.extend(["-change", dep, prefix + name])
    loads = output("otool", "-l", path).splitlines()
    for i, line in enumerate(loads):
        if line.strip() == "cmd LC_RPATH":
            options.extend(
                ["-delete_rpath", loads[i + 2].strip().split(" (offset")[0].removeprefix("path ")]
            )
    if len(options) > 1:
        run(*options, path)
    run("codesign", "--force", "--sign", "-", path)


def dependencies(frameworks, notices):
    brew = Path(output("brew", "--prefix").strip()) / "opt"
    libs = {
        "libSDL2-2.0.0.dylib": brew / "sdl2-compat/lib/libSDL2-2.0.0.dylib",
        "libSDL3.dylib": brew / "sdl3/lib/libSDL3.dylib",
    }
    # The Mac player uses a newer image release than the mobile hosts.
    roots = mobile_deps.prepare(components={"SDL2_TTF", "SDL2_MIXER"})
    image = mobile_deps.install(
        mobile_deps.CACHE,
        "SDL2_image-2.8.12",
        "https://github.com/libsdl-org/SDL_image/releases/download/release-2.8.12/SDL2_image-2.8.12.tar.gz",
        "393f5efb50536ec13ca4f4affb69cc9966d3c3f969e6c5e701faddf9f9785381",
        False,
    )
    sources = {"image": image, "ttf": roots["SDL2_TTF"], "mixer": roots["SDL2_MIXER"]}
    for option, source in sources.items():
        name = f"libSDL2_{option}-2.0.0.dylib"
        libs[name] = build(option, source) / name
    media_notices.native(notices, **sources, compat=brew / "sdl2-compat", sdl3=brew / "sdl3")
    for name, src in libs.items():
        dest = frameworks / name
        shutil.copyfile(src, dest)
        dest.chmod(0o755)
        relocate(dest, libs)
    return libs.keys()


def package(app, *, notices=None):
    contents = app / "Contents"
    info = plistlib.loads((contents / "Info.plist").read_bytes())
    for key in ("CFBundleExecutable", "GlyphEntry", "GlyphProfileDirectory", "GlyphProfileFile"):
        value = info.get(key)
        if not isinstance(value, str) or not value or value in (".", "..") or "/" in value:
            raise ValueError(f"Expected a single path component for {key}")
    resources = contents / "Resources"
    if not (resources / info["GlyphEntry"]).is_file():
        raise FileNotFoundError(resources / info["GlyphEntry"])
    macos = contents / "MacOS"
    libs = contents / "Frameworks"
    macos.mkdir()
    libs.mkdir()
    run(sys.executable, ROOT / "tools/desktop.py", "build")
    shared = dependencies(libs, resources / "Notices")
    if notices:
        from release_targets import merge
        merge(notices, resources / "Notices")
    exe = macos / info["CFBundleExecutable"]
    shutil.copy2(ROOT / "build/glyph", exe)
    relocate(exe, shared)
    run("codesign", "--force", "--sign", "-", app)
    run("codesign", "--verify", "--deep", "--strict", app)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    package(parser.parse_args().app.resolve())
