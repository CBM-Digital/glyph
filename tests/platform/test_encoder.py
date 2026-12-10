"""Exercise a cold FFmpeg install, offline reuse and deterministic Vorbis output."""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from encoder import resolve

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
