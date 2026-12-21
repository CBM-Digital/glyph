"""Incremental player build guard shared by the desktop and web entry points."""

import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inputs():
    return {str(p): digest(p) for p in (ROOT / "src").rglob("*") if p.is_file()}


def build(directory, target, config, jobs=None):
    state = directory / "player-inputs.json"
    files = inputs()
    command = ["cmake", "--build", directory, "--config", config]
    if jobs:
        command += ["--parallel", jobs]
    if target:
        command += ["--target", target]
    if state.exists():
        previous = json.loads(state.read_text())
        # Make can miss changes within one second. A restored file can also
        # predate its object, even on nanosecond-resolution build systems.
        changed = {path for path in files.keys() | previous.keys() if previous.get(path) != files.get(path)}
        if changed and (directory / "Makefile").exists():
            for dep in (directory / "CMakeFiles").rglob("*.o.d"):
                dependencies = dep.read_text().replace("\\ ", " ")
                if any(path in dependencies for path in changed):
                    dep.with_suffix("").unlink(missing_ok=True)
        elif any(not Path(p).exists() or Path(p).stat().st_mtime_ns <= state.stat().st_mtime_ns
                 for p in changed):
            command.append("--clean-first")
    subprocess.run(command, check=True)
    if inputs() != files:
        raise ValueError("Player sources changed during build. Retry.")
    state.write_text(json.dumps(files, sort_keys=True))


if __name__ == "__main__":
    build(ROOT / "build/web", "glyph_web", "Release")
