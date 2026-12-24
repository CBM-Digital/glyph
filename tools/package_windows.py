"""Build a metadata-specific GUI player against the pinned VC SDKs."""
import json
import os
import shutil
import struct
import subprocess
from pathlib import Path

import media_notices
import mobile_deps
import windows_sdk
from build_record import ROOT, record, verify_player
from player_build import build


def resources(folder, game, icon):
    folder.mkdir(parents=True, exist_ok=True)
    header = []
    for key, field in (("gameEntry", "entry"), ("profileDirectory", "profileDirectory"),
                       ("profileFile", "profileFile"), ("gameTitle", "title")):
        prefix = "" if key == "gameTitle" else "L"
        header.append(f"constexpr auto {key} = {prefix}{json.dumps(game[field], ensure_ascii=False)};")
    for key in ("blackLetterbox", "lowLatencyAudio"):
        header.append(f"constexpr bool {key} = {json.dumps(game.get(key, False))};")
    (folder / "GameConfig.h").write_text("\n".join(header), encoding="utf-8")
    parts = [int(v) for v in game["version"].split(".")]
    parts += [0] * (3 - len(parts)) + [game["build"]]
    if max(parts) > 65535:
        raise ValueError("Windows version components must fit uint16")
    version = ",".join(map(str, parts))
    title = game["title"].replace("\\", "\\\\").replace('"', '""')
    rc = '#pragma code_page(65001)\n'
    if icon:
        data = icon.read_bytes()
        if data.startswith(b"\x89PNG\r\n\x1a\n"):
            w, h, depth, color = struct.unpack_from(">IIBB", data, 16)
            if not 1 <= w == h <= 256 or (depth, color) != (8, 6):
                raise ValueError("Expected square 8-bit RGBA PNG up to 256px")
            data = struct.pack("<HHHBBBBHHII", 0, 1, 1, w % 256, h % 256, 0, 0, 1, 32, len(data), 22) + data
        if not data.startswith(b"\0\0\1\0"):
            raise ValueError("Expected PNG or ICO")
        (folder / "Game.ico").write_bytes(data)
        rc += '1 ICON "Game.ico"\n'
    rc += f'''1 VERSIONINFO
 FILEVERSION {version}
 PRODUCTVERSION {version}
 FILETYPE 1
BEGIN
 BLOCK "StringFileInfo"
 BEGIN
  BLOCK "040904b0"
  BEGIN
   VALUE "FileDescription", "{title}\\0"
   VALUE "ProductName", "{title}\\0"
   VALUE "FileVersion", "{version.replace(",", ".")}\\0"
   VALUE "ProductVersion", "{game["version"]}\\0"
   VALUE "OriginalFilename", "{game["executable"]}.exe\\0"
  END
 END
 BLOCK "VarFileInfo"
 BEGIN
  VALUE "Translation", 0x409, 1200
 END
END
'''
    (folder / "Game.rc").write_text(rc, encoding="utf-8")


def check_pe(path, gui=False):
    data = path.read_bytes()
    offset = struct.unpack_from("<I", data, 60)[0]
    if data[:2] != b"MZ" or data[offset:offset+6] != b"PE\0\0\x64\x86":
        raise ValueError(f"Expected x64 PE: {path}")
    if gui and struct.unpack_from("<H", data, offset + 24 + 68)[0] != 2:
        raise ValueError("Expected Windows GUI subsystem")


def export(bundle, dest, game, icon, selection):
    if os.name != "nt":
        raise ValueError("Build the Windows player on Windows with MSVC x64")
    sdk = windows_sdk.prepare()
    directory = ROOT / "build/win-release"
    config = directory / "bundle"
    resources(config, game, icon)
    subprocess.run(["cmake", "-S", ROOT, "-B", directory, "-A", "x64",
                    "-DGLYPH_REQUIRE_MEDIA=ON", f"-DGLYPH_VC_SDK={sdk}",
                    f"-DGLYPH_WINDOWS_BUNDLE={config}"], check=True)
    exe = build(directory, "glyph_game", "Release", "6").with_name("glyph_game.exe")
    player = verify_player("desktop", directory, "Release", selection)
    shutil.copytree(bundle, dest / "game")
    target = dest / (game["executable"] + ".exe")
    shutil.copy2(exe, target)
    check_pe(target, gui=True)
    artifacts = {target.name: target}
    for name in windows_sdk.SDK:
        dll = name + ".dll"
        shutil.copyfile(sdk / "lib/x64" / dll, dest / dll)
        check_pe(dest / dll)
        artifacts[dll] = dest / dll
    notices = dest / "Notices"
    shutil.copytree(sdk / "Notices", notices)
    sources = mobile_deps.prepare(components={"SDL2_TTF", "SDL2_MIXER"})
    external = sources["SDL2_TTF"] / "external"
    media_notices.common(notices, external / "freetype")
    shutil.copyfile(external / "harfbuzz/COPYING", notices / "HarfBuzz.txt")
    media_notices.stb(notices, sources["SDL2_MIXER"] / "src/codecs/stb_vorbis/stb_vorbis.h")
    return record(selection, player["capabilities"], player["configuration"] |
                  dict(sdk=windows_sdk.SDK, architecture="x64", subsystem="windows"), artifacts)
