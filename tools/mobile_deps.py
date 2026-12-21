"""Install verified mobile SDK inputs and print their paths as JSON."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile
import zipfile

CACHE = Path(__file__).resolve().parents[1] / "build/mobile-deps/pinned"
SDL = {
    "SDL2": ("2.32.10", "5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165"),
    "SDL2_image": ("2.8.8", "2213b56fdaff2220d0e38c8e420cbe1a83c87374190cba8c70af2156097ce30a"),
    "SDL2_ttf": ("2.24.0", "0b2bf1e7b6568adbdbc9bb924643f79d9dedafe061fa1ed687d1d9ac4e453bfd"),
    "SDL2_mixer": ("2.8.1", "cb760211b056bfe44f4a1e180cc7cb201137e4d1572f2002cc1be728efd22660"),
}
GRADLE = ("8.10.2", "31c55713e40233a8303827ceb42ca48a47267a0ad4bab9177123121e71524c26")


def verify(path, expected):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    if digest.hexdigest() != expected:
        raise ValueError(f"SHA-256 mismatch for {path}. Expected {expected}, got {digest.hexdigest()}")


def install(cache, name, url, digest, offline):
    cache.mkdir(parents=True, exist_ok=True)
    archive = cache / url.rsplit("/", 1)[-1]
    target = cache / name
    required = "bin/gradle" if name.startswith("gradle-") else "CMakeLists.txt"

    def ready():
        stamp = target / ".glyph-sha256"
        return (target / required).is_file() and stamp.is_file() and stamp.read_text() == digest

    if ready():
        return target
    if target.exists():
        raise ValueError(f"Incomplete or unrecognized dependency at {target}. Move it aside and retry.")
    with tempfile.TemporaryDirectory(dir=cache) as tmp:
        work = Path(tmp)
        if not archive.is_file():
            if offline:
                raise FileNotFoundError(f"Offline cache missing {archive}. Run mobile_deps.py online first.")
            download = work / archive.name
            subprocess.run(["curl", "-fsSL", "--retry", "2", "-o", download, url], check=True)
            verify(download, digest)
            os.replace(download, archive)
        else:
            verify(archive, digest)
        if archive.suffix == ".zip":
            with zipfile.ZipFile(archive) as source:
                source.extractall(work)
            (work / name / required).chmod(0o755)
        else:
            with tarfile.open(archive) as source:
                source.extractall(work, filter="data")
        tree = work / name
        if not (tree / required).is_file():
            raise ValueError(f"Expected {name}/{required} in {archive}")
        (tree / ".glyph-sha256").write_text(digest)
        try:
            tree.rename(target)
        except OSError:
            if not ready():  # Another exporter may have completed the same install.
                raise
    return target


def prepare(cache=CACHE, *, android=False, offline=False, components=None):
    offline = offline or os.environ.get("GLYPH_OFFLINE") == "1"
    roots = {}
    for library, (version, digest) in SDL.items():
        if components is not None and library.upper() not in components:
            continue
        name = f"{library}-{version}"
        repo = library.replace("SDL2", "SDL")
        url = f"https://github.com/libsdl-org/{repo}/releases/download/release-{version}/{name}.tar.gz"
        roots[library.upper()] = install(cache, name, url, digest, offline)
    if android:
        version, digest = GRADLE
        name = f"gradle-{version}"
        url = f"https://services.gradle.org/distributions/{name}-bin.zip"
        roots["gradle"] = install(cache, name, url, digest, offline) / "bin/gradle"
    return roots


def add_source_options(parser):
    for library in SDL:
        parser.add_argument("--" + library.lower(), type=Path, help="Override the pinned source tree")
    parser.add_argument("--media", type=Path, help="Parent of existing SDL2_ttf and SDL2_mixer sources")
    parser.add_argument("--sdl-notices", type=Path, help="Collect runtime notices for the stock WAV/Vorbis build here")


def export_sources(args, *, android=False):
    media = args.pop("media")
    notices = args.pop("sdl_notices")
    sources = {}
    for library, (version, _) in SDL.items():
        path = args.pop(library.lower())
        if path is None and media and library in ("SDL2_ttf", "SDL2_mixer"):
            path = media / f"{library}-{version}"
        if path is not None:
            if not (path / "CMakeLists.txt").is_file():
                raise ValueError(f"Missing {library} source tree: {path}")
            sources[library.upper()] = path.resolve()
    missing = {key.upper() for key in SDL} - sources.keys()
    sources.update(prepare(android=android, components=missing))
    if notices:
        from media_notices import native
        native(notices, sources["SDL2_IMAGE"], sources["SDL2_TTF"], sources["SDL2_MIXER"],
               sdl=sources["SDL2"])
    return sources


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--android", action="store_true", help="Include the pinned Gradle distribution")
    parser.add_argument("--offline", action="store_true", help="Fail if a download would be needed")
    parser.add_argument("--cache", type=Path, default=CACHE)
    args = parser.parse_args()
    print(json.dumps(prepare(args.cache.resolve(), android=args.android, offline=args.offline), default=str))
