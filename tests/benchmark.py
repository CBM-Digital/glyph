"""Black-box scenario isolation and deterministic replay."""
import csv
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

glyph = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    personal = root / "personal"
    personal.write_text("untouched")
    env = dict(os.environ, GLYPH_PROFILE_PATH=str(personal), TMPDIR=directory)
    fixture = root / "save"
    backup = root / "save.bak"
    data = "{:version 1 :data {:score 7}}"
    fixture.write_text(data)
    backup.write_text(data)
    (root / "game.glyph").write_text("""
(game counter :profile-schema 1 :title "Counter" :size [64 64]
  :initial initial :update advance :view draw)
(def initial [(profile/status) (profile/get :score 0) 0 (rand-int 100)])
(defn advance [dt s]
  (if (pressed? :add) (profile/set :score 9) nil)
  [(nth s 0) (profile/get :score 0) (+ (nth s 2) (if (pressed? :add) 1 0))
   (nth s 3) (:epoch (time/now))])
(defn draw [s] (do (music/stop) (clear "#000")))
""")
    scenario = root / "scenario.glyph"
    normal = """
(test "counter" (fn []
  (test/start "game.glyph" {:seed 42 :epoch 0 :fixture "save"})
  (test/eq (nth (test/state) 1) 7)
  (test/play [[:key :add]])
  (test/eq (nth (test/state) 0) :ready)
  (bench/run)
  (test/eq (nth (test/state) 1) 9)
  (test/eq (nth (test/state) 2) 1)
  (test/eq (nth (test/state) 4) 22)))
"""

    def run(source, code=0, *args):
        scenario.write_text(source)
        result = subprocess.run([glyph, "benchmark", scenario, *args], env=env, cwd=root,
                                text=True, capture_output=True, timeout=30)
        assert result.returncode == code, result
        assert personal.read_text() == "untouched" and backup.read_text() == data
        assert not list(root.glob("glyph-benchmark-*"))
        return result.stdout + result.stderr

    first = json.loads(run(normal))
    repeat = json.loads(run(normal))
    for key in ["scenario", "state", "ticks", "commands", "audio", "peaks", "seed", "epoch"]:
        assert first[key] == repeat[key]
    assert first["ticks"] == 1322 and first["commands"] == first["audio"] == 1320
    assert first["samples"] == 1200 and first["setup_ticks"] == 2
    assert fixture.read_text() == data
    run(normal.replace(':fixture "save"', '').replace('1) 7', '1) 0'))
    run(normal.replace('(test/eq (nth (test/state) 0) :ready)', ''), 1)
    fixture.write_text("damaged")
    assert ":recovered" in run(normal, 1)
    assert fixture.read_text() == "damaged"
    future = "{:version 1 :data {:score 7 :counter {:schema 2}}}"
    fixture.write_text(future)
    assert ":future" in run(normal.replace("1) 7", "1) 0"), 1)
    assert fixture.read_text() == future
    fixture.write_text(data)
    windows = normal.replace("(bench/run)", """(bench/run [
        [:warmup 57] [:sample 1 0 [:press :add]] [:sample 1 3]
        [:reload] [:sample 1 1 [:release :add]]])""").replace(
        "2) 1)", "2) 2)").replace("4) 22)", "4) 1)")
    run(windows, 0, "--json", "summary", "--csv", "frames")
    summary = json.loads((root / "summary").read_text())
    assert summary["ticks"] == 63 and summary["commands"] == summary["audio"] == 61
    assert summary["backend"] == "headless" and summary["samples"] == 3
    assert summary["schema"] == 1 and summary["build"]["revision"]
    rows = list(csv.DictReader((root / "frames").read_text().splitlines()))
    assert len(rows) == 61 and all(not row["draw_ms"] and not row["present_ms"] for row in rows)
    assert all(row["window"] == "warmup" for row in rows[:57])
    assert [(row["window"], int(row["start_tick"]), int(row["end_tick"])) for row in rows[-4:]] == [
        ("sample", 59, 59), ("sample", 59, 62), ("reload", 62, 62), ("sample", 62, 63)]
    times = sorted(float(row["frame_ms"]) for row in rows if row["window"] == "sample")
    assert summary["median_ms"] == times[1] and summary["p95_ms"] == summary["p99_ms"] == times[2]
    assert summary["worst_ms"] == times[2] and summary["misses"] == sum(t > 16.67 for t in times)
    teardown = json.loads(run(windows.replace("(test/eq (nth (test/state) 4) 1)",
        "(test/play [[:wait 60]]) (test/eq (nth (test/state) 4) 2)")))
    assert teardown["end_tick"] == 63 and teardown["ticks"] == 123 and teardown["state"] == summary["state"]
    run(windows, 2, "--max-commands", "0")
    run(windows, 1, "--max-steps", "-1")
    run(windows, 1, "--csv", fixture)
    assert fixture.read_text() == data
    run("(", 1)
    run("", 1)
    run(normal.replace("2) 1)", "2) 7)"), 1, "--json", "failed")
    assert not (root / "failed").exists()
    run(normal.replace("(bench/run)", "(bench/run [[:warmup 5]])"), 1)

    if os.name == "posix":
        import signal
        import time

        scenario.write_text(normal.replace("(bench/run)", "(bench/run [[:sample 1000000]])"))
        with subprocess.Popen([glyph, "benchmark", scenario], env=env, cwd=root,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE) as child:
            for _ in range(500):
                if list(root.glob("glyph-benchmark-*/profile.glyphdata")):
                    break
                time.sleep(.01)
            child.send_signal(signal.SIGINT)
            assert b"cancelled" in child.communicate(timeout=10)[1]
            assert child.returncode == 1
        assert not list(root.glob("glyph-benchmark-*"))
        assert personal.read_text() == "untouched" and fixture.read_text() == backup.read_text() == data

    audio = Path(__file__).resolve().parent / "benchmarks/audio"
    for scene in ["root.glyph", "child.glyph"]:
        (root / scene).write_bytes((audio / scene).read_bytes())
    navigation = """
(test "navigation" (fn []
  (test/start "root.glyph")
  (test/eq (test/state) 0)
  (bench/run [[:transition 2] [:sample 1 0]])
  (test/eq (test/state) 1)))
"""
    result = json.loads(run(navigation, 0, "--csv", "transition"))
    assert result["ticks"] == 2 and result["commands"] == result["audio"] == 3
    assert result["samples"] == 1
    assert [row["window"] for row in csv.DictReader((root / "transition").read_text().splitlines())] == [
        "transition", "transition", "sample"]
    run(navigation.replace("transition", "sample"), 1)
    if "--sdl" in sys.argv:
        assert "sdl/" in run(navigation, 0, "--sdl", "--csv", "sdl")
        for row in csv.DictReader((root / "sdl").read_text().splitlines()):
            assert float(row["draw_ms"]) >= 0 and float(row["present_ms"]) >= 0

    for name, draws, sounds, steps, slots in [
            ("idle", 1, 0, 9, 1), ("geometry", 513, 0, 3080, 4100), ("audio", 1, 1, 9, 1)]:
        path = audio.parent / "scenarios" / (name + ".bench.glyph")
        report = json.loads(subprocess.check_output([
            glyph, "benchmark", path, "--max-commands", str(draws), "--max-audio", str(sounds),
            "--max-steps", str(steps), "--max-slots", str(slots)], cwd=root, env=env))
        assert report["scenario"] == name and report["state"] == "1320"
        assert report["commands"] == 1320 * draws and report["audio"] == 1320 * sounds

# Compare deterministic costs only. Frame times depend on the host.
with tempfile.TemporaryDirectory() as directory:
    costs = []
    for name in ('grid-rects', 'grid-lines'):
        scenario = Path(__file__).parent / 'benchmarks/scenarios' / (name + '.bench.glyph')
        path = Path(directory) / (name + '.csv')
        result = json.loads(subprocess.check_output(
            [glyph, 'benchmark', scenario, '--allocations', '--csv', path]))
        assert result['state'] == '1320' and result['samples'] == 1200
        with path.open() as stream:
            costs.append([tuple(int(row[k]) for k in ('commands', 'requests', 'requested_bytes'))
                          for row in csv.DictReader(stream) if row['window'] != 'warmup'])
    assert len(costs[0]) == len(costs[1]) == 1200
    for control, grid in zip(*costs):
        assert control[0] == 2049 and grid[0] == 33
        assert all(g * 10 <= c * 3 for g, c in zip(grid, control)), (control, grid)

# Distinguish shared identity from equivalent freshly constructed trees.
with tempfile.TemporaryDirectory() as directory:
    for name in ('retained', 'geometry', 'changing'):
        scenario = Path(__file__).parent / 'benchmarks/scenarios' / (name + '.bench.glyph')
        path = Path(directory) / (name + '.csv')
        result = json.loads(subprocess.check_output(
            [glyph, 'benchmark', scenario, '--allocations', '--csv', path]))
        assert result['state'] == '1320' and result['samples'] == 1200
        with path.open() as stream:
            rows = list(csv.DictReader(stream))
        assert [int(r['command_reuse']) for r in rows] == [0] + [int(name == 'retained')] * 1319
        assert all(int(r['commands']) == 513 for r in rows)
        if name == 'retained':
            assert all(int(r['requested_bytes']) < 4096 for r in rows[1:])
