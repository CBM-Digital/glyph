"""Add scoped, versioned offline startup to a staged static Glyph site."""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import re
import shutil
from urllib.parse import quote

TEMPLATES = Path(__file__).with_name("web")


def finalize(site, namespace):
    if not re.fullmatch(r"[A-Za-z0-9_-]+", namespace):
        raise ValueError("Invalid cache namespace")
    index = site / "index.html"
    page = index.read_text(encoding="utf-8")
    if 'src="web-register.js"' not in page:
        if "</title>" not in page:
            raise ValueError("Expected </title> or a web-register.js script in index.html")
        index.write_text(page.replace("</title>", '</title>\n<script src="web-register.js"></script>', 1),
                         encoding="utf-8")
    shutil.copyfile(TEMPLATES / "web-register.js", site / "web-register.js")
    worker = site / "web-offline.js"
    version = site / "offline-version.json"
    files = []
    digest = hashlib.sha256()

    def include(path):
        name = path.relative_to(site).as_posix()
        checksum = hashlib.sha256(path.read_bytes()).digest()
        digest.update(name.encode() + b"\0" + checksum)
        return [quote(name, safe="/!~*'()"), "sha256-" + base64.b64encode(checksum).decode()]

    for path in sorted(site.rglob("*")):
        if path in (worker, version) or not path.is_file():
            continue
        if path.is_symlink() or any(p.startswith(".") for p in path.relative_to(site).parts):
            raise ValueError(f"Unexpected private or linked site file: {path}")
        item = include(path)
        if path.relative_to(site).parts[0] != "Notices":
            files.append(item)
    template = (TEMPLATES / worker.name).read_text(encoding="utf-8")
    template = template.replace("CACHE_NAMESPACE", json.dumps(namespace))
    digest.update(template.encode())
    release = digest.hexdigest()
    version.write_text(json.dumps({"version": release}) + "\n", encoding="utf-8")
    files.append(include(version))
    worker.write_text(template.replace("RELEASE_VERSION", json.dumps(release))
                      .replace("RELEASE_FILES", json.dumps(files)), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("site", type=Path)
    parser.add_argument("--namespace", default="glyph")
    args = parser.parse_args()
    finalize(args.site, args.namespace)
