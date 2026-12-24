"""Portable package trees, deterministic archives and transactional installation."""
from contextlib import ExitStack
import json
from pathlib import Path
import plistlib
import shutil
import tempfile
import zipfile

from build_record import digest, tree, write
from glyph_assets import linked, portable, relative, replace_all, separate


def files(root):
    if linked(root) or not root.is_dir():
        raise ValueError(f"Invalid directory: {root}")
    seen = set()
    result = {}
    for p in sorted(root.rglob("*")):
        name = relative(p.relative_to(root).as_posix())
        if linked(p) or portable(name) in seen or not (p.is_dir() or p.is_file()):
            raise ValueError(f"Linked, special or colliding path: {p}")
        seen.add(portable(name))
        if p.is_file():
            result[name] = p
    return result


def inventory(root):
    return {k: digest(p) for k, p in files(root).items() if k != "receipt.json"}


def archive(payload, path, web=False, create=True):
    if payload.is_file():
        entries = {payload.name: payload}
    else:
        prefix = "" if web else payload.name + "/"
        entries = {prefix + k: v for k, v in files(payload).items()}
    if create:
        with zipfile.ZipFile(path, "x") as z:
            for name, src in entries.items():
                info = zipfile.ZipInfo(name)
                info.create_system = 3
                mode = 0o755 if "/MacOS/" in name or name.endswith((".dylib", "/glyph_ios")) else 0o644
                info.external_attr = (0o100000 | mode) << 16
                z.writestr(info, src.read_bytes(), zipfile.ZIP_DEFLATED, compresslevel=9)
    with zipfile.ZipFile(path) as z:
        if z.namelist() != list(entries) or any(z.read(k) != p.read_bytes() for k, p in entries.items()):
            raise ValueError("ZIP does not match staged package")


def legacy(dest, receipt):
    game = receipt["game"]
    if receipt["target"] == "web":
        manifest = json.loads((dest / "game/game.json").read_text())
        version = json.loads((dest / "offline-version.json").read_text())
        allowed = {"index.html", "offline-version.json", "web-register.js", "web-offline.js",
                   "glyph.js", "glyph.wasm", "game/game.json"}
        allowed.update("game/" + relative(n) for n in manifest["files"])
        return (manifest["id"] == game["id"] and version.get("version") and
                (dest / "index.html").is_file() and
                all(k in allowed or k.startswith("Notices/") for k in files(dest)))
    if receipt["target"] == "mac" and dest.suffix == ".app":
        info = plistlib.loads((dest / "Contents/Info.plist").read_bytes())
        return (info.get("CFBundleIdentifier") == game["identifier"] and
                info.get("GlyphEntry") == game["entry"])
    return False


def publish(root, receipt, payload=None, archive=None, adopt=False):
    pairs = [(k, p) for k, p in (("payload", payload), ("archive", archive)) if p]
    if not pairs:
        raise ValueError("Choose --payload and/or --archive")
    changes = []
    with ExitStack() as stack:
        for key, path in pairs:
            _, dest = separate(root, path)
            marker = dest.with_name(dest.name + ".glyph-owner.json")
            if linked(marker) or any(p.is_relative_to(q) or q.is_relative_to(p)
                                     for p in (dest, marker) for _, q, _ in changes):
                raise ValueError("Overlapping or linked outputs")
            owner = dict(target=receipt["target"], identifier=receipt["game"]["identifier"],
                         id=receipt["game"]["id"], kind=key)
            if dest.exists():
                if dest.is_dir():
                    files(dest)
                if marker.exists():
                    if json.loads(marker.read_text()) != dict(owner, hash=tree(dest)):
                        raise ValueError(f"Unrelated or edited output: {dest}")
                elif not (adopt and key == "payload" and legacy(dest, receipt)):
                    raise ValueError(f"Unowned output: {dest}")
            elif marker.exists():
                raise ValueError(f"Orphan ownership file: {marker}")
            dest.parent.mkdir(parents=True, exist_ok=True)
            tmp = Path(stack.enter_context(tempfile.TemporaryDirectory(dir=dest.parent)))
            src = root / receipt[key]
            new = tmp / "new"
            (shutil.copytree if src.is_dir() else shutil.copy2)(src, new)
            if tree(new) != tree(src):
                raise ValueError("Installation copy mismatch")
            write(tmp / "owner", dict(owner, hash=tree(new)))
            changes.extend([(new, dest, tmp / "old"), (tmp / "owner", marker, tmp / "previous")])
        replace_all(changes)
