"""Exercise the actual headless CLI with isolated, deterministic games."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

GLYPH = Path(sys.argv[1]).resolve()
GAMES = Path(__file__).parent.resolve() / "benchmarks/audio"
ENV = dict(os.environ, GLYPH_AUDIO_STATS="1")


def profile(game, frames, total, peak, depths):
    with subprocess.Popen([GLYPH, "--profile", GAMES / game, "--frames", str(frames)],
                          env=ENV, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as child:
        assert child.stdout.readline() == (
            "frame,update_ms,view_ms,compile_ms,ticks,steps,slots,commands,scene_depth\n")
        for frame in range(frames):
            row = child.stdout.readline().strip().split(",")
            assert len(row) == 9 and int(row[0]) == frame + 1 and row[4] == "1", row
            assert row[7:] == ["1", str(depths[frame % len(depths)])], row
        assert not child.stdout.read()
        stats = child.stderr.read().strip()
        assert child.wait() == 0 and stats == f"audio total={total} peak={peak}", stats


with tempfile.TemporaryDirectory() as directory:
    os.chdir(directory)
    profile("silent.glyph", 500000, 0, 0, [1])
    profile("noisy.glyph", 500000, 500000, 1, [1])
    profile("root.glyph", 4, 6, 1, [2, 1])
