"""Alternate three pairs of headless runs. Timings are diagnostic."""
import argparse
import csv
import json
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile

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
    parser.add_argument("--profile-modes", action="store_true",
                        help="also alternate candidate allocation and function profiling")
    args = parser.parse_args()
    directory = ROOT / ("build/s21-compare" if args.profile_modes else "build/s20-compare")
    subprocess.run(["cmake", "-S", ROOT, "-B", directory, "-DCMAKE_BUILD_TYPE=Release"], check=True)
    candidate = build(directory, "glyph", "Release", "4")
    players = [args.baseline.resolve() if args.baseline else candidate, candidate]
    records = [identity(player) for player in players]
    if records[0]["configuration"] != records[1]["configuration"]:
        raise ValueError("Mismatched build configurations")
    modes = [("baseline", 0, []), ("candidate", 1, [])]
    if args.profile_modes:
        modes.extend([("counters", 1, ["--allocations"]), ("trace", 1, ["--trace"])])
    medians = {label: [] for label, _, _ in modes}
    expected = None
    for pair in range(3):
        for label, i, flags in modes:
            player = players[i]
            command = [player, "benchmark", args.scenario.resolve(), *flags]
            extra = {}
            if args.profile_modes:
                with tempfile.TemporaryDirectory() as temp:
                    path = Path(temp) / "rows.csv"
                    result = json.loads(subprocess.check_output([*command, "--csv", path]))
                    with path.open(newline="") as stream:
                        first = next(csv.DictReader(stream))
                    extra = dict(firstWindow=first["window"], firstFrameMs=float(first["frame_ms"]))
                if (flags and "allocations" not in result) or (label == "trace" and "functions" not in result):
                    raise ValueError(f"Missing profiling data for {label}")
            else:
                result = json.loads(subprocess.check_output(command))
            if result["build"] != records[i]["capabilities"]:
                raise ValueError(f"Stale capabilities for {player}")
            workload = {key: result[key] for key in (
                "schema", "scenario", "backend", "viewport", "epoch", "seed", "setup_ticks",
                "end_tick", "ticks", "frames", "samples", "state", "commands", "audio")}
            if expected is not None and workload != expected:
                print("Workload or final state changed", file=sys.stderr)
                return 2
            expected = workload
            medians[label].append(result["median_ms"])
            print(json.dumps(dict(pair=pair + 1, player=label, **extra,
                                  buildFingerprint=records[i]["buildFingerprint"], result=result)))
    for label, series in medians.items():
        print(f"{label} median {statistics.median(series):.6f} ms, "
              f"median spread {max(series) - min(series):.6f} ms")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(compare())
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
