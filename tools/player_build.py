"""Incremental player build guard shared by the desktop and web entry points."""

import json
import subprocess
from pathlib import Path

from build_record import ROOT, digest, player, source, verify_player, write


def inputs():
    return {str(p): digest(p) for p in (ROOT / "src").rglob("*") if p.is_file()}


def build(directory, target, config, jobs=None):
    kind = "web" if target == "glyph_web" else "desktop"
    selected = source()
    binary = player(directory, kind, config)
    receipt = binary.parent / "build-record.json"
    try:
        verify_player(kind, directory, config, selected)
    except (OSError, ValueError, subprocess.CalledProcessError):
        # Never bless pre-existing bytes with a new receipt. A missing target
        # forces a real link even when a replacement has a newer timestamp.
        receipt.unlink(missing_ok=True)
        binary.unlink(missing_ok=True)
    state = directory / "player-inputs.json"
    files = inputs()
    if kind == "desktop":
        header = directory / "generated/BuildInfo.h"
        files[str(header)] = selected["revision"]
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
    # Track attempted inputs too. A failed build can leave partial objects.
    write(state, files)
    try:
        subprocess.run(command, check=True)
        if source() != selected:
            raise ValueError("Player sources changed during build. Retry.")
        verify_player(kind, directory, config, selected)
        return binary
    except Exception:
        receipt.unlink(missing_ok=True)
        raise


if __name__ == "__main__":
    build(ROOT / "build/web", "glyph_web", "Release")
