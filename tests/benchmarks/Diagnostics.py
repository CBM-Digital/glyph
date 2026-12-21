"""S21 machine output on a fixture with known resource sizes."""
import csv
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

player = Path(sys.argv[1]).resolve()
fixture = Path(__file__).parent / "scenarios/resources.bench.glyph"
with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
               GLYPH_PROFILE_PATH=str(root / "disposable"), TMPDIR=temp)

    def capture(name, *args):
        path = root / name
        report = json.loads(subprocess.check_output(
            [player, "benchmark", fixture, "--csv", path, *args], env=env, timeout=30))
        rows = list(csv.DictReader(path.read_text().splitlines()))
        assert [int(r["ticks"]) for r in rows] == [1, 0, 3]
        assert all(int(r["command_capacity_bytes"]) > 0 for r in rows)
        assert report["state"] == "4" and report["audio"] == 4
        return report, rows

    off, frames = capture("off")
    assert "allocations" not in off and "functions" not in off
    assert off["resources"] is off["text_cache"] is None and off["presentations"] == 0
    assert all(not f["interval_ms"] and not f["requests"] and not f["text_hits"] for f in frames)
    for value in off["memory"].values():
        assert value is None or value > 0
    counted, frames = capture("counted", "--allocations")
    assert "functions" not in counted
    groups = counted["allocations"]
    assert groups["total"]["live_bytes"] == int(frames[-1]["live_bytes"])
    for key in ["requests", "requested_bytes", "live_bytes"]:
        assert groups["total"][key] == sum(group[key] for name, group in groups.items() if name != "total")
    for group in groups.values():
        assert group["requested_bytes"] >= group["peak_bytes"] >= group["live_bytes"]
    traced, frames = capture("traced", "--trace")
    stats = {f["name"]: f for f in traced["functions"]}
    assert stats["advance"]["calls"] == 4 and stats["draw"]["calls"] == 3
    assert stats["sprite"]["file"] == "<native>" and stats["draw"]["line"] == 5
    assert stats["draw"]["inclusive"]["requested_bytes"] > 0

    if "--sdl" in sys.argv:
        display, frames = capture("display", "--sdl", "--trace")
        assert display["presentations"] == 3
        if display["text_cache"] is not None:
            assert display["text_cache"]["hits"] == 0
        else:
            assert not frames[0]["text_hits"]
        assert [int(row["presentations"]) for row in frames] == [1, 2, 3]
        assert not frames[0]["interval_ms"] and float(frames[1]["interval_ms"]) > 0
        resources = {r["kind"]: r for r in display["resources"]}
        sprite = resources["sprite"]
        assert sprite["decoded_bytes"] == sprite["estimated_texture_bytes"] == 24
        assert sprite["usage"]["decode_ms"] >= 0 and sprite["usage"]["upload_ms"] >= 0
        assert resources["filter"]["id"] == sprite["id"]
        variant = resources["filter"]["usage"]
        assert (variant["hits"], variant["misses"], variant["evictions"], variant["last_use_frame"]) == (1, 2, 1, 3)
        assert resources["capture"]["estimated_texture_bytes"] == 320 * 180 * 4
        assert resources["pcm"]["pcm_bytes"] == 48000 * 8 // 8
        assert resources["pcm"]["usage"]["hits"] == 4
        desktop = subprocess.run([player, "--desktop", fixture.parent / "resources.glyph", "--frames", "3"],
                                 check=True, env=dict(env, GLYPH_PROFILER="1"), text=True,
                                 capture_output=True, timeout=15)
        log = [json.loads(line) for line in desktop.stderr.splitlines() if line.startswith("{")]
        assert [row["presentations"] for row in log] == [1, 2, 3]
        assert log[0]["interval_ms"] is None and log[1]["interval_ms"] > 0
        assert all(row["commands"] == 3 for row in log)
