"""Build and verify a single-ABI, debug-signed local APK from a staged game."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import struct
import sys
import tempfile
from zipfile import ZIP_STORED, ZipFile

from build_android import PROJECT, export_tools

LIBRARIES = ("glyph", "glyph_script", "c++_shared", "SDL2", "SDL2_image", "SDL2_ttf", "SDL2_mixer")
MACHINES = {"arm64-v8a": 183, "x86_64": 62}


PAGE = 16 * 1024


def verify_library(data, name, abi):
    if (len(data) < 64 or data[:6] != b"\x7fELF\x02\x01"
            or int.from_bytes(data[18:20], "little") != MACHINES[abi]):
        raise ValueError(f"Wrong ELF architecture: {name}")
    table, = struct.unpack_from("<Q", data, 32)
    stride, count = struct.unpack_from("<HH", data, 54)
    if stride < 56 or table + stride * count > len(data):
        raise ValueError(f"Invalid ELF program headers: {name}")
    loaded = False
    for i in range(count):
        kind, _, offset, virtual, _, _, _, alignment = struct.unpack_from(
            "<II6Q", data, table + stride * i
        )
        if kind == 1:  # PT_LOAD
            loaded = True
            if alignment < PAGE or alignment & (alignment - 1) or (virtual - offset) % PAGE:
                raise ValueError(f"ELF segment lacks 16 KiB alignment: {name}")
    if not loaded:
        raise ValueError(f"Missing ELF load segment: {name}")


def verify(apk, bundle, notices, asset_root, abi):
    expected = {
        f"assets/{root}/{path.relative_to(folder).as_posix()}": path
        for folder, root in ((bundle, asset_root), (notices, "Notices"))
        for path in folder.rglob("*")
        if path.is_file() and path.name != ".DS_Store"
    }
    with ZipFile(apk) as archive:
        names = archive.namelist()
        if len(set(names)) != len(names):
            raise ValueError("Duplicate APK entries")
        actual = {name for name in names if name.startswith("assets/") and not name.endswith("/")}
        if actual != expected.keys():
            raise ValueError(f"Unexpected APK assets: {sorted(actual ^ expected.keys())}")
        for name, path in expected.items():
            if archive.read(name) != path.read_bytes():
                raise ValueError(f"APK asset differs from staged source: {name}")
        if {
            name.split("/")[1] for name in names if name.startswith("lib/") and name.endswith(".so")
        } != {abi}:
            raise ValueError(f"Expected only {abi} native libraries")
        for library in LIBRARIES:
            name = f"lib/{abi}/lib{library}.so"
            if name not in names:
                raise ValueError(f"Missing APK library: {name}")
        with open(apk, "rb") as raw:
            for info in archive.infolist():
                if not (info.filename.startswith("lib/") and info.filename.endswith(".so")):
                    continue
                verify_library(archive.read(info), info.filename, abi)
                if info.compress_type == ZIP_STORED:
                    # APK local header padding can differ from the central directory.
                    raw.seek(info.header_offset + 26)
                    filename, extra = struct.unpack("<HH", raw.read(4))
                    if (raw.tell() + filename + extra) % PAGE:
                        raise ValueError(f"APK entry lacks 16 KiB alignment: {info.filename}")


def export(
    bundle,
    output,
    *,
    notices,
    identifier,
    title,
    version,
    build,
    icon,
    asset_root,
    entry,
    orientation,
    back_pauses,
    abi,
    media,
    optimized=True,
):
    bundle, notices = bundle.resolve(), notices.resolve()
    if (
        output.suffix != ".apk"
        or output.is_symlink()
        or any(output.resolve().is_relative_to(root) for root in (bundle, notices))
    ):
        raise ValueError("Choose an .apk destination outside the staged assets")
    env, signer = export_tools()
    variant = "optimized" if optimized else "debug"
    props = dict(
        bundle=bundle,
        notices=notices,
        applicationId=identifier,
        title=title,
        versionName=version,
        versionCode=build,
        assetRoot=asset_root,
        entry=entry,
        orientation=orientation,
        backPauses=str(back_pauses).lower(),
        abiFilters=abi,
    )
    if icon:
        props["icon"] = icon.resolve()
    subprocess.run(
        [
            sys.executable,
            Path(__file__).with_name("build_android.py"),
            "--sdl-notices",
            notices,
            *(["--media", media] if media else []),
            "--",
            f":app:assemble{variant.capitalize()}",
            *(f"-Pglyph.{key}={value}" for key, value in props.items()),
        ],
        check=True,
    )
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        staged = Path(tmp) / "game.apk"
        shutil.copyfile(PROJECT / f"app/build/outputs/apk/{variant}/app-{variant}.apk", staged)
        verify(staged, bundle, notices, asset_root, abi)
        subprocess.run([signer, "verify", staged], env=env, check=True)
        os.replace(staged, output)
    print(output)


def options(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--identifier", required=True)
    parser.add_argument("--title", required=True)
    parser.add_argument("--notices", type=Path, required=True)
    parser.add_argument("--version", default="1.0")
    parser.add_argument("--build", type=int, default=1)
    parser.add_argument("--icon", type=Path)
    parser.add_argument("--asset-root", default="game")
    parser.add_argument("--entry", default="game.glyph")
    parser.add_argument("--orientation", default="fullSensor")
    parser.add_argument("--back-pauses", action="store_true")
    parser.add_argument("--abi", choices=MACHINES, default="arm64-v8a")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--debug", dest="optimized", action="store_false",
        help="Build a debuggable APK instead of the optimized, debug-signed default",
    )
    mode.add_argument("--optimized", action="store_true", help=argparse.SUPPRESS)
    parser.set_defaults(optimized=True)
    parser.add_argument("--media", type=Path)
    return vars(parser.parse_args(argv))


if __name__ == "__main__":
    from mobile_record import packaging
    args = options()
    try:
        with packaging("android", args):
            export(**args)
    except (ValueError, OSError) as exc:
        sys.exit(str(exc))
    except subprocess.CalledProcessError as exc:
        print(f"Android export failed at {exc.cmd[0]}", file=sys.stderr)
        sys.exit(exc.returncode)
