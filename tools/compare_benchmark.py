"""Alternate three pairs of headless runs. Timings are diagnostic."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import sys

from build_record import ROOT, digest
from player_build import build


def identity(binary):
    record = json.loads(binary.with_name("build-record.json").read_text())
    if record["artifacts"][binary.name] != digest(binary):
        raise ValueError(f"Stale player record for {binary}")
    return record


def compare():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scenario", type=Path, nargs="?",
                        default=ROOT / "tests/benchmarks/scenarios/geometry.bench.glyph")
    parser.add_argument("--baseline", type=Path, help="another S20 player with adjacent build-record.json")
    args = parser.parse_args()
    directory = ROOT / "build/s20-compare"
    subprocess.run(["cmake", "-S", ROOT, "-B", directory, "-DCMAKE_BUILD_TYPE=Release"], check=True)
    candidate = build(directory, "glyph", "Release", "4")
    players = [args.baseline.resolve() if args.baseline else candidate, candidate]
    records = [identity(player) for player in players]
    if records[0]["configuration"] != records[1]["configuration"]:
        raise ValueError("Mismatched build configurations")
    medians = [[], []]
    expected = None
    for pair in range(3):
        for i, player in enumerate(players):
            result = json.loads(subprocess.check_output([player, "benchmark", args.scenario.resolve()]))
            if result["build"] != records[i]["capabilities"]:
                raise ValueError(f"Stale capabilities for {player}")
            workload = {key: result[key] for key in (
                "schema", "scenario", "backend", "viewport", "epoch", "seed", "setup_ticks",
                "end_tick", "ticks", "frames", "samples", "state", "commands", "audio")}
            if expected is not None and workload != expected:
                print("Workload or final state changed", file=sys.stderr)
                return 2
            expected = workload
            medians[i].append(result["median_ms"])
            print(json.dumps(dict(pair=pair + 1, player=["baseline", "candidate"][i],
                                  buildFingerprint=records[i]["buildFingerprint"], result=result)))
    for label, series in zip(["baseline", "candidate"], medians):
        print(f"{label} median {statistics.median(series):.6f} ms, "
              f"median spread {max(series) - min(series):.6f} ms")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(compare())
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
