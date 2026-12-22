"""Run three alternating rounds. Keep per-callback CSVs outside the source tree."""
import csv
import math
import pathlib
import statistics
import subprocess
import sys
import time

binary, output = sys.argv[1:]
root = pathlib.Path(output)
root.mkdir(parents=True, exist_ok=True)
scenes = ("moving", "still", "update")
modes = ("stock", "stock60", "auto", "60", "30", "15")


def rank(values, p):
    return sorted(values)[math.ceil(len(values) * p / 100) - 1]


for run in range(3):
    # Finish each pair of policies before starting the next. No scene
    # runs under stock and candidate at the same time.
    for pair in (modes[:2], modes[2:4], modes[4:]):
        jobs = []
        for mode in pair:
            for scene in scenes:
                path = root / f"{scene}-{mode}-{run}"
                with path.with_suffix(".csv").open("w") as data, path.with_suffix(".log").open("w") as log:
                    jobs.append(subprocess.Popen([binary, "--benchmark-cadence", scene, mode],
                                                 stdout=data, stderr=log))
                time.sleep(.073)
        if any([job.wait() for job in jobs]):
            raise SystemExit(f"cadence failed, see {root}")

print("scene mode CPU range views cold work median range p95 p99 max misses interval median/p95 wake95 audio95 hash")
for scene in scenes:
    hashes = set()
    for mode in modes:
        cpu, cold, medians, work, interval, wake, audio = ([] for _ in range(7))
        for run in range(3):
            path = root / f"{scene}-{mode}-{run}"
            _, _, seconds, views, pixels = path.with_suffix(".log").read_text().split()
            hashes.add(pixels)
            cpu.append(float(seconds))
            with path.with_suffix(".csv").open() as data:
                rows = list(csv.DictReader(data))
            cold.append(next(float(r["work"]) for r in rows if float(r["interval"]) >= 0))
            samples = []
            for row in rows:
                if int(row["slot"]) <= 240:
                    continue
                # Compare total work per fixed step, including inter-tick callbacks.
                if mode == "stock60" or int(row["slot"]) % 2:
                    samples.append(0)
                samples[-1] += float(row["work"])
                for field, column in (("interval", interval), ("wake", wake), ("audio", audio)):
                    if float(row[field]) >= 0:
                        column.append(float(row[field]))
            medians.append(rank(samples, 50))
            work.extend(samples)
        assert len(interval) == 3 * int(views) and len(hashes) == 1
        values = [statistics.median(cpu), min(cpu), max(cpu), int(views), statistics.median(cold),
                  rank(work, 50), min(medians), max(medians), rank(work, 95), rank(work, 99),
                  max(work), sum(w > 16.67 for w in work), rank(interval, 50), rank(interval, 95),
                  rank(wake, 95), rank(audio, 95)]
        print(scene, mode, *(round(x, 3) for x in values), pixels)
