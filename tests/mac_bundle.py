"""Build and boot a stock app without access to Homebrew or the source checkout."""

import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
    app = Path(tmp).resolve() / "Moving Rect.app"
    resources = app / "Contents/Resources"
    resources.mkdir(parents=True)
    shutil.copy2(ROOT / "examples/moving-rect/game.glyph", resources)
    info = dict(
        CFBundleExecutable="Player",
        CFBundleIdentifier="local.glyph.rect",
        CFBundlePackageType="APPL",
        GlyphEntry="game.glyph",
        GlyphProfileDirectory="Moving Rect",
        GlyphProfileFile="save.glyphdata",
    )
    (resources.parent / "Info.plist").write_bytes(plistlib.dumps(info))
    subprocess.run([sys.executable, ROOT / "tools/package_mac.py", app], check=True)
    policy = f'(version 1)(allow default)(deny network-outbound (remote tcp)(remote udp))(deny file-read* (subpath "{ROOT}")(subpath "/opt/homebrew"))'
    subprocess.run(
        ["sandbox-exec", "-p", policy, app / "Contents/MacOS/Player", "--frames", "15"],
        cwd=tmp,
        check=True,
        timeout=30,
        env=dict(
            os.environ,
            SDL_VIDEODRIVER="dummy",
            SDL_AUDIODRIVER="dummy",
            GLYPH_PROFILE_PATH=str(Path(tmp) / "save"),
        ),
    )
