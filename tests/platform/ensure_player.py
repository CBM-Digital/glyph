"""Exercise a real downstream build without moving the developer's checkout."""

import json
from pathlib import Path
import shutil
import subprocess as sp
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def run(*args, fail=False):
    result = sp.run(args, cwd=consumer, capture_output=True, text=True)
    assert (result.returncode != 0) == fail, (args, result.stdout, result.stderr)
    return result.stderr if fail else result.stdout.strip()


def git(*args):
    return run("git", "-C", engine, *args)


with tempfile.TemporaryDirectory() as work:
    consumer = Path(work)
    engine = consumer / "selected engine"
    engine.mkdir()
    for name in sp.check_output(["git", "ls-files", "-z"], cwd=ROOT, text=True).split("\0"):
        if name:
            (engine / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, engine / name)
    git("init", "-q")
    git("config", "user.name", "Fixture")
    git("config", "user.email", "fixture@example.invalid")
    git("add", ".")
    git("commit", "-qm", "base")
    base = git("rev-parse", "HEAD")
    pin = consumer / "historical.rev"
    pin.write_text(base)
    needs = consumer / "features.json"
    needs.write_text('{"desktop":["gameplayCapture"]}')
    doctor = [sys.executable, engine / "tools/doctor.py", "desktop", "--requirements", needs]
    ensure = [*doctor, "--ensure"]
    binary = engine / "build/glyph"
    assert json.loads(run(*ensure, "--release"))["revision"] == base
    receipt = binary.parent / "build-record.json"
    initial = json.loads(receipt.read_text())
    assert initial["schema"] == 1 and initial["dirty"] is False
    # A replaced executable must be rejected before attempting to execute it.
    binary.write_text("#!/bin/sh\ntouch unexpected-launch\n")
    assert "Stale" in run(*doctor, "--built", fail=True)
    run(*ensure)
    assert not (consumer / "unexpected-launch").exists()
    objects = list((engine / "build/CMakeFiles/glyph.dir").rglob("*.o"))
    assert objects
    times = {p: p.stat().st_mtime_ns for p in [binary, *objects]}
    run(*ensure)
    assert all(p.stat().st_mtime_ns == t for p, t in times.items())
    main = engine / "src/app/Main.cpp"
    header = main.with_name("Fixture.h")
    header.write_text('#define PREFIX "First "\n')
    main.write_text('#include "Fixture.h"\n' + main.read_text().replace('"Glyph "', "PREFIX"))
    assert "clean" in run(*ensure, "--release", fail=True)
    run(*ensure)
    local = json.loads(receipt.read_text())
    assert local["dirty"] and local["sourceFingerprint"] != initial["sourceFingerprint"]
    assert run(binary, "--version").startswith("First ")
    header.write_text('#define PREFIX "Second "\n')
    run(*ensure)
    assert run(binary, "--version").startswith("Second ")
    git("add", "src")
    git("commit", "-qm", "next")
    run("cmake", "--build", binary.parent, "--target", "glyph", "--parallel", "4")
    assert json.loads(run(binary, "--capabilities"))["revision"] == git("rev-parse", "HEAD")
    assert json.loads(run(*ensure))["revision"] == git("rev-parse", "HEAD")
    assert "Expected Glyph" in run(*ensure, "--pin", pin, fail=True)
    git("switch", "--detach", base)
    assert json.loads(run(*ensure, "--pin", pin))["revision"] == base
    assert run(binary, "--version").startswith("Glyph ")
    run(*ensure, "--config", "Debug")
    debug = json.loads(receipt.read_text())
    assert debug["configuration"]["type"] == "Debug"
    assert debug["buildFingerprint"] != initial["buildFingerprint"]
    run(*doctor, "--built", "--config", "Release", fail=True)
    needs.write_text('{"desktop":["missingFeature"]}')
    assert "missingFeature" in run(*ensure, fail=True)
    main.write_text('#error expected_build_failure\n')
    error = run(sys.executable, engine / "tools/desktop.py", "--config", "Debug", "run",
                engine / "examples/moving-rect/game.glyph", "--frames", "1", fail=True)
    assert "expected_build_failure" in error, error
    assert not receipt.exists()
    print("Incremental desktop, source/header edits, historical pin and failure gates passed")
