"""Content identities for local Glyph builds. Records are receipts, not signatures."""

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
INFO = json.loads((ROOT / "engine.json").read_text())


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def fingerprint(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False, mode="w") as out:
        json.dump(value, out, sort_keys=True, indent=2)
        out.write("\n")
    os.replace(out.name, path)


def git(*args):
    return subprocess.check_output(["git", "-C", ROOT, *args])


def revision():
    if not (ROOT / ".git").exists():
        return "unknown"
    return git("rev-parse", "HEAD").decode().strip()


def source():
    sha = revision()
    roots = ["CMakeLists.txt", "engine.json", "src", "platform", "ios", "tools"]
    if sha == "unknown":
        dirty = True
        paths = []
        for name in roots:
            root = ROOT / name
            if root.is_file():
                paths.append(root)
            else:
                for base, directories, files in os.walk(root):
                    directories[:] = sorted(set(directories) - {"__pycache__", "build", ".gradle", ".cxx"})
                    paths.extend(Path(base) / file for file in files)
    else:
        dirty = bool(git("status", "--porcelain", "--untracked-files=normal"))
        names = git("ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", *roots)
        paths = (ROOT / os.fsdecode(name) for name in names.split(b"\0") if name)
    files = {p.relative_to(ROOT).as_posix(): digest(p) for p in paths if p.is_file()}
    return dict(revision=sha, dirty=dirty, sourceFingerprint=fingerprint(files))


def tree(path):
    if path.is_file():
        return digest(path)
    if not path.is_dir():
        raise ValueError(f"Missing artifact: {path}")
    return fingerprint({p.relative_to(path).as_posix(): digest(p)
                        for p in path.rglob("*") if p.is_file()})


def record(selection, report, configuration, artifacts):
    target = report["target"]
    if report["revision"] != selection["revision"]:
        raise ValueError("Source revision changed during build")
    result = dict(schema=1, **selection, target=target, version=report["version"], api=report["api"],
                  capabilities=report, configuration=configuration)
    result["buildFingerprint"] = fingerprint(result)
    result["artifacts"] = {name: tree(path) for name, path in artifacts.items()}
    return result


def cache(directory):
    values = {}
    for line in (directory / "CMakeCache.txt").read_text().splitlines():
        if line.startswith(("CMAKE_", "GLYPH_")) and "=" in line:
            key, value = line.split("=", 1)
            values[key.split(":")[0]] = value
    return values


def player(directory, target, config):
    if target == "web":
        return directory / "player/glyph.js"
    name = "glyph.exe" if os.name == "nt" else "glyph"
    if cache(directory).get("CMAKE_CONFIGURATION_TYPES"):
        return directory / config / name
    return directory / name


def player_record(target, directory, config, binary, selection):
    values = cache(directory)
    if Path(values["CMAKE_HOME_DIRECTORY"]).resolve() != ROOT:
        raise ValueError("Build directory belongs to another checkout")
    if not values.get("CMAKE_CONFIGURATION_TYPES") and values.get("CMAKE_BUILD_TYPE") != config:
        raise ValueError(f"Expected {config} player. Reconfigure the build.")
    configuration = dict(type=config, generator=values["CMAKE_GENERATOR"],
                         compiler=values["GLYPH_PLAYER_COMPILER"],
                         flags=values.get("CMAKE_CXX_FLAGS", "") + " " + values.get("CMAKE_CXX_FLAGS_" + config.upper(), ""))
    paths = {binary.name: binary}
    if target == "web":
        configuration["wasmExceptions"] = values["GLYPH_WEB_WASM_EXCEPTIONS"] == "ON"
        for name in ("glyph.wasm", "capabilities.json", "index.html"):
            paths[name] = binary.parent / name
    else:
        configuration["requireMedia"] = values.get("GLYPH_REQUIRE_MEDIA") == "ON"
    report = json.loads((directory / "glyph-features.json").read_text())
    if target == "web" and json.loads(paths["capabilities.json"].read_text()) != report:
        raise ValueError("Mismatched web capability sidecar")
    if report["target"] != target:
        raise ValueError("Mismatched player target")
    return record(selection, report, configuration, paths)


def verify_player(target, directory, config, selection):
    binary = player(directory, target, config)
    path = binary.parent / "build-record.json"
    saved = json.loads(path.read_text())
    expected = player_record(target, directory, config, binary, selection)
    if saved != expected:
        raise ValueError(f"Stale {target} build record or changed artifacts. Run doctor.py {target} --ensure")
    # Only execute a player after checking the bytes against its link receipt.
    if target == "desktop":
        actual = json.loads(subprocess.check_output([binary, "--capabilities"], text=True))
    else:
        actual = json.loads((binary.parent / "capabilities.json").read_text())
    if actual != saved["capabilities"]:
        raise ValueError(f"Mismatched {target} capabilities")
    return saved


if __name__ == "__main__":
    # CMake invokes this only after a successful link and sidecar copy.
    target, directory, config, binary = sys.argv[1:]
    receipt = player_record(target, Path(directory), config, Path(binary), source())
    write(Path(binary).parent / "build-record.json", receipt)
