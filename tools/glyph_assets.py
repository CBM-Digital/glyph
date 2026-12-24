"""Standalone asset staging API. No imports from the caller's tools directory."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unicodedata
import wave


def relative(name):
    if not isinstance(name, str) or re.search(r'[\\:*?"<>|\x00-\x1f]', name):
        raise ValueError(f"Invalid relative path: {name!r}")
    for part in name.split("/"):
        if (not part or part.endswith((" ", ".")) or
                re.fullmatch(r"(?i)(con|prn|aux|nul|com[1-9]|lpt[1-9])", part.split(".")[0])):
            raise ValueError(f"Invalid path component: {part!r}")
    return name


def portable(name):
    return unicodedata.normalize("NFC", name).casefold()


def linked(path):
    return path.is_symlink() or (hasattr(path, "is_junction") and path.is_junction())


def separate(source, output, *, nested=False):
    if linked(source) or linked(output):
        raise ValueError("Expected real directories")
    source, output = source.resolve(strict=True), output.resolve()
    if not source.is_dir() or source.is_relative_to(output) or (not nested and output.is_relative_to(source)):
        raise ValueError("Use separate source and destination directories")
    return source, output


def describe(path, name):
    with path.open("rb") as f:
        return dict(path=name, bytes=path.stat().st_size, sha256=hashlib.file_digest(f, "sha256").hexdigest())


def audio(path):
    with wave.open(str(path)) as f:
        frames = f.getnframes()
        width = f.getsampwidth()
        channels = f.getnchannels()
        if not frames or len(f.readframes(frames)) != frames * width * channels:
            raise ValueError(f"Empty or truncated PCM in {path}")
        return dict(frames=frames, sampleRate=f.getframerate(), channels=channels, sampleWidth=width)


def convert(binary, src, dest, quality, expected):
    base = [binary, "-nostdin", "-loglevel", "error", "-xerror"]
    for options in ([], ["-page_duration", "1"]):
        subprocess.run([*base, "-y", "-i", src, "-map_metadata", "-1", "-c:a", "libvorbis",
                        "-q:a", str(quality), "-fflags", "+bitexact", *options, dest], check=True)
        with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
            decoded = Path(tmp) / "decoded.wav"
            subprocess.run([*base, "-c:a", "vorbis", "-i", dest, "-c:a", "pcm_s16le", decoded], check=True)
            actual = audio(decoded)
        if all(actual[k] == expected[k] for k in ("frames", "sampleRate", "channels")):
            return actual
        # Short streams may need a separate first page to signal leading delay.
    raise ValueError(f"Decoded Vorbis mismatch for {src}: {expected} vs {actual}")


def runtime_entry(item, path):
    if isinstance(item, str):
        return path
    obj = dict(item, path=path)
    if "release-vorbis" in obj:
        del obj["release-vorbis"]
        if len(obj) == 1:
            return path
    return obj


def runtime_manifest(manifest):
    def clean(item):
        return runtime_entry(item, relative(item if isinstance(item, str) else item.get("path")))
    if isinstance(manifest, dict):
        return {k: clean(v) for k, v in manifest.items()}
    return [clean(v) for v in manifest]


def replace_all(changes):
    """Swap prepared siblings, restoring every previous destination on failure."""
    moved = []
    try:
        for new, dest, backup in changes:
            if linked(dest):
                raise ValueError(f"Linked destination: {dest}")
            if dest.exists():
                dest.rename(backup)
            moved.append((new, dest, backup))
            if new is not None:
                new.rename(dest)
    except BaseException:
        for new, dest, backup in reversed(moved):
            if new is not None and dest.exists():
                dest.rename(new)
            if backup.exists():
                backup.rename(dest)
        raise


def update_assets(stage, output, report):
    output.mkdir(exist_ok=True)
    index = ".glyph-assets.json"
    state = output / index
    if linked(state):
        raise ValueError("Linked asset index")
    previous = json.loads(state.read_text())["glyphAssets"] if state.exists() else {}
    current = {r["output"]["path"]: r["output"]["sha256"] for r in report}
    if any(portable(k) == index for k in current):
        raise ValueError("Reserved asset index")
    (stage / index).write_text(json.dumps(dict(glyphAssets=current), sort_keys=True))
    changes = []
    for name in sorted(previous.keys() | current.keys()) + [index]:
        dest = output
        for component in relative(name).split("/"):
            dest /= component
            if linked(dest):
                raise ValueError(f"Linked asset destination: {dest}")
        if dest.exists():
            value = describe(dest, name)["sha256"]
            if name != index:
                if value == current.get(name):
                    continue
                if value != previous.get(name):
                    raise ValueError(f"Refusing to replace unrelated or edited asset: {dest}")
        elif name not in current and name != index:
            continue
        dest.parent.mkdir(parents=True, exist_ok=True)
        new = stage / name if name in current or name == index else None
        changes.append((new, dest, stage.parent / f"old-{len(changes)}"))
    replace_all(changes)


def stage_assets(source, output, manifest, *, quality=None, pcm=None, ffmpeg=None, incremental=False):
    source, output = separate(Path(source), Path(output), nested=incremental)
    if not incremental and output.exists() and (not output.is_dir() or any(output.iterdir())):
        raise ValueError("Stage assets into a fresh directory")
    if isinstance(quality, dict):
        if not isinstance(manifest, dict) or quality.keys() - manifest.keys():
            raise ValueError("Unknown asset quality key")
        levels = quality.values()
    else:
        levels = [] if quality in (None, "marked") else [quality]
    if any(type(v) is not int or not 0 <= v <= 10 for v in levels):
        raise ValueError("Expected integer Vorbis quality 0..10")
    if not isinstance(manifest, (dict, list)):
        raise ValueError("Expected an asset mapping or list")
    pcm = {} if pcm is None else pcm
    if (not isinstance(pcm, dict) or pcm.keys() - {"frames", "sampleRate", "channels", "sampleWidth"}
            or any(type(v) is not int or v <= 0 for v in pcm.values())):
        raise ValueError("Invalid PCM requirements")
    runtime, report, seen = [], [], {}
    binary = None
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        stage = Path(tmp) / "assets"
        stage.mkdir()
        for asset, item in manifest.items() if isinstance(manifest, dict) else enumerate(manifest):
            obj = dict(item) if isinstance(item, dict) else {"path": item}
            name = relative(obj.get("path"))
            src = source
            for part in name.split("/"):
                src /= part
                if linked(src):
                    raise ValueError(f"Linked asset: {name}")
            if src.is_relative_to(output) or not src.is_file():
                raise ValueError(f"Missing asset: {name}")
            wav = src.suffix.lower() == ".wav"
            marker = obj.pop("release-vorbis", None)
            level = quality.get(asset) if isinstance(quality, dict) else quality
            if quality == "marked":
                level = marker
            if level is not None and (type(level) is not int or not 0 <= level <= 10):
                raise ValueError(f"Invalid Vorbis quality for {asset}")
            encode = wav and level is not None
            target = Path(name).with_suffix(".ogg").as_posix() if encode else name
            runtime.append(runtime_entry(item, target))
            key = portable(target)
            if key in seen:
                if seen[key] != (name, level):
                    raise ValueError(f"Asset output collision: {target}")
                continue
            seen[key] = (name, level)
            dest = stage / target
            dest.parent.mkdir(parents=True, exist_ok=True)
            info = audio(src) if wav else {}
            if wav and any(info[k] != v for k, v in pcm.items()):
                raise ValueError(f"Unexpected PCM for {name}: {info}")
            original = describe(src, name)
            if encode:
                if binary is None:
                    binary = subprocess.check_output(
                        [sys.executable, Path(__file__).with_name("encoder.py"),
                         *(["--check", str(ffmpeg)] if ffmpeg else []),
                         *(["--offline"] if os.getenv("GLYPH_OFFLINE") == "1" else [])], text=True).strip()
                    version = subprocess.check_output([binary, "-version"], text=True).splitlines()[0]
                info = convert(binary, src, dest, level, info) | {"encoder": version}
            else:
                shutil.copyfile(src, dest)
            result = describe(dest, target)
            if describe(src, name) != original or (not encode and result != original):
                raise ValueError(f"Asset changed while staging: {name}")
            report.append(dict(source=original, output=result,
                               format="vorbis" if encode else src.suffix[1:].lower(),
                               quality=level if encode else None, **info))
        if incremental:
            update_assets(stage, output, report)
        else:
            replace_all([(stage, output, Path(tmp) / "old")])
    return (dict(zip(manifest, runtime)) if isinstance(manifest, dict) else runtime), report
