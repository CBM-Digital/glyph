"""Measure the stock desktop loop with dummy SDL and isolated saves on macOS."""
import math
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import time

fixtures = Path(__file__).parent / "scenarios"
player = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
root.mkdir(parents=True, exist_ok=True)
scenes = ("still", "moving", "update")
rates = (":auto", "60", "30", "15")


def cpu(pid):
    value = subprocess.check_output(["ps", "-p", str(pid), "-o", "time="], text=True)
    minutes, seconds = value.strip().split(":")
    return 60 * int(minutes) + float(seconds)


def visit(folder, scene, rate):
    folder.mkdir()
    shutil.copy(fixtures / "beep.tone", folder)
    source = (fixtures / f"cadence-{scene}.glyph").read_text()
    source = source.replace(":initial 0", ":pause :game :initial 0")
    source = source.replace("(do", """(do
    (if (or (= n 119) (= n 1319)) (profile/set :ticks (+ n 1)) nil)""", 1)
    (folder / "game.glyph").write_text(f"(window/fps {rate})\n" + source)
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
               GLYPH_PROFILE_PATH=str(folder / "save"), GLYPH_RANDOM_SEED="42",
               GLYPH_CADENCE_TRACE="1")
    with (folder / "trace").open("w") as log:
        return subprocess.Popen([player, "--desktop", "game.glyph"], cwd=folder, env=env, stderr=log)


def batch(run, rate):
    jobs = {}
    try:
        for scene in scenes:
            folder = root / f"{scene}-{rate.strip(':')}-{run}"
            jobs[folder] = visit(folder, scene, rate)
        for ticks in (120, 1320):
            pending = set(jobs)
            deadline = time.monotonic() + 35
            while pending:
                for folder in list(pending):
                    proc = jobs[folder]
                    if proc.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError(f"missing tick {ticks}, see {folder}/trace")
                    save = folder / "save"
                    if save.exists() and f":ticks {ticks}" in save.read_text():
                        with (folder / "cpu").open("a") as out:
                            print(cpu(proc.pid), file=out)
                        pending.remove(folder)
                time.sleep(.01)
    finally:
        for proc in jobs.values():
            if proc.poll() is None:
                proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


def summarize():
    print("scene rate CPU_s[min,max] views[min,max] cold_ms interval_p50,p95,p99,max,over16.67")
    for scene in scenes:
        for rate in rates:
            durations, counts, cold, intervals = [], [], [], []
            for run in range(3):
                folder = root / f"{scene}-{rate.strip(':')}-{run}"
                start, end = map(float, (folder / "cpu").read_text().split())
                durations.append(end - start)
                now = 0
                frames = []
                for line in (folder / "trace").read_text().splitlines():
                    if not line.startswith("cadence "):
                        continue
                    data = dict(pair.split("=") for pair in line.split()[1:])
                    now += float(data["dt"])
                    if data["presented"] == "1":
                        frames.append(now + sum(float(data[k]) for k in ("input","simulation","view","presentation")))
                cold.append(frames[0])
                steady = [t for t in frames if 2000 <= t < 22000]
                counts.append(len(steady))
                intervals.extend(b-a for a,b in zip(steady, steady[1:]))
            intervals.sort()
            ranks = [intervals[math.ceil(len(intervals)*q/100)-1] for q in (50,95,99,100)]
            print(scene, rate, *(round(x, 3) for x in (statistics.median(durations), min(durations),
                  max(durations), statistics.median(counts), min(counts), max(counts),
                  statistics.median(cold), *ranks)), sum(x > 16.67 for x in intervals))


if "--summary" not in sys.argv:
    for run in range(3):
        for rate in rates:
            print(run, rate, flush=True)
            batch(run, rate)
summarize()
