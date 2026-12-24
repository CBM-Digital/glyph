"""Exercise a cold FFmpeg install, offline reuse and deterministic Vorbis output."""
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from encoder import check, resolve

for version in ("9.0", "9.0.2", "n9.0.2-17-g2a571b6068-20260930"):
    with patch("subprocess.check_output", return_value=f"ffmpeg version {version}\nconfiguration: --enable-libvorbis"):
        assert check("fixture") == "fixture"

for banner in ("ffmpeg version n9.0.2-other --enable-libvorbis",
               "ffmpeg version 9.0.20 --enable-libvorbis", "ffmpeg version 9.1 --enable-libvorbis",
               "ffmpeg version 9.0.2 --enable-libvorbis-extra", "ffmpeg version 9.0", ""):
    with patch("subprocess.check_output", return_value=banner):
        try:
            check("fixture")
        except ValueError:
            pass
        else:
            raise AssertionError(banner)

with tempfile.TemporaryDirectory() as work:
    cache = Path(work) / "encoder"
    try:
        resolve(cache, offline=True)
    except FileNotFoundError:
        pass
    else:
        raise AssertionError("an empty offline cache must fail")
    executable = resolve(cache)
    assert resolve(cache, offline=True) == executable

    def encode():
        return subprocess.check_output([
            executable, "-v", "error", "-f", "lavfi", "-i", "sine=frequency=440:duration=1",
            "-ac", "2", "-ar", "24000", "-c:a", "libvorbis", "-fflags", "+bitexact", "-f", "ogg", "-"])

    first = encode()
    assert first.startswith(b"OggS") and first == encode()
    pcm = subprocess.check_output([executable, "-v", "error", "-i", "-", "-f", "s16le", "-"], input=first)
    assert any(pcm) and len(pcm) == 24000 * 2 * 2, len(pcm)
