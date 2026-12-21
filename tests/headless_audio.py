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
                          cwd=directory, env=ENV, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as child:
        assert child.stdout.readline() == (
            "frame,update_ms,view_ms,compile_ms,ticks,steps,slots,commands,scene_depth\n")
        for frame in range(frames):
            row = child.stdout.readline().strip().split(",")
            assert len(row) == 9 and int(row[0]) == frame + 1 and row[4] == "1", row
            # The counter games emit a second clear only at state 500000.
            draws = "2" if frame + 1 == 500000 else "1"
            assert row[7:] == [draws, str(depths[frame % len(depths)])], row
        assert not child.stdout.read()
        stats = child.stderr.read().strip()
        assert child.wait() == 0 and stats == f"audio total={total} peak={peak}", stats


with tempfile.TemporaryDirectory() as directory:
    profile("silent.glyph", 500000, 0, 0, [1])
    profile("noisy.glyph", 500000, 500000, 1, [1])
    profile("root.glyph", 4, 6, 1, [2, 1])

    def run(game, frames):
        return [GLYPH, "--run", GAMES / game, "--frames", str(frames)]

    expected = (GAMES / "mixed.txt").read_text().replace("\n", os.linesep).encode()
    assert subprocess.check_output(run("mixed.glyph", 2), cwd=directory) == expected
    assert subprocess.check_output(run("mixed.glyph", 0), cwd=directory).endswith(
        os.linesep.join(["audio-commands: 1", "  - music/set-volume volume=0.75 pitch=1", ""]).encode())
    for game, total in [("silent.glyph", 0), ("noisy.glyph", 1000000)]:
        with subprocess.Popen(run(game, 1000000), cwd=directory, env=ENV, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, text=True) as child:
            header = [child.stdout.readline() for _ in range(8)]
            assert header[3] == "state: 1e+06\n"
            assert header[-1] == f"audio-commands: {total}\n"
            for _ in range(total):
                assert child.stdout.readline() == "  - music/stop volume=1 pitch=1\n"
            assert not child.stdout.read()
            assert child.wait() == 0
            assert child.stderr.read() == f"audio total={total} peak={int(bool(total))}\n"

    if os.name == "posix":
        import resource
        import signal

        def limit_file():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (64, 64))

        result = subprocess.run(run("noisy.glyph", 10000), cwd=directory, capture_output=True,
                                preexec_fn=limit_file, restore_signals=False)
        assert result.returncode == 1 and b"audio spool" in result.stderr, result.stderr
        with subprocess.Popen(run("noisy.glyph", 100000), cwd=directory, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, restore_signals=False) as child:
            child.stdout.close()
            assert child.wait() == 1 and b"write game transcript" in child.stderr.read()
