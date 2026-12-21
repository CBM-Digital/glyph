"""Export a fixed, canvas-only browser game into a fresh staging directory."""

import argparse
import base64
import html
import json
from pathlib import Path
import re
import shutil
import sys
import subprocess

from build_record import cache, digest
from doctor import check, require, revision
from offline_web import finalize
from package_web import package

ROOT = Path(__file__).resolve().parents[1]


def export(root, site, config):
    player = ROOT / "build/web/player"
    mode = config.get("webConfig")
    if mode is None and (player.parent / "CMakeCache.txt").is_file():
        mode = "compat" if cache(player.parent).get("GLYPH_WEB_WASM_EXCEPTIONS") == "OFF" else "native"
    features = check("web", ensure=True, config=mode)
    record = json.loads((player / "build-record.json").read_text())
    if record["capabilities"] != features:
        raise ValueError("Web player changed during export")
    require(
        "web",
        features,
        {
            "web": [
                "bundleLoader",
                "transactionalProfiles",
                "browserLifecycle",
                *config.get("requires", []),
            ]
        },
        revision(),
    )
    if not (player / "Notices/Emscripten.txt").is_file():
        raise ValueError("Rebuild web notices with tools/build-web.sh")
    if site.exists() and any(item.name != "Notices" for item in site.iterdir()):
        raise ValueError("Use a fresh staging directory")
    width, height = config["size"]
    color = config.get("background", "#000000")
    if not all(type(v) is int and v > 0 for v in (width, height)) or not re.fullmatch(
        "#[0-9a-fA-F]{6}", color
    ):
        raise ValueError("Expected positive canvas size and #RRGGBB background")
    options = dict(config)
    options.setdefault("gateKey", "glyph-gate:" + config["id"])
    if "retry" in options:
        files = options["retry"]
        if "retry.glyph" not in files or any(
            not re.fullmatch(r"[a-zA-Z0-9_-]+[.][a-zA-Z0-9_-]+", f) for f in files
        ):
            raise ValueError("Expected retry.glyph and simple fallback filenames")
        for value in files.values():
            base64.b64decode(value, validate=True)
    package(root, config["entry"], config["id"], site / "game")
    shutil.copytree(player / "Notices", site / "Notices", dirs_exist_ok=True)
    for name in ("glyph.js", "glyph.wasm"):
        shutil.copyfile(player / name, site / name)
        if digest(site / name) != record["artifacts"][name]:
            raise ValueError(f"Web player changed while staging {name}")
    template = (ROOT / "platform/web/canvas.html").read_text()
    page = (
        template.replace("WIDTH", str(width))
        .replace("HEIGHT", str(height))
        .replace("BACKGROUND", color)
    )
    before, after = page.split("SITE_CONFIG")
    page = (
        before.replace("PAGE_TITLE", html.escape(config["title"]))
        + json.dumps(options).replace("<", "\\u003c")
        + after
    )
    (site / "index.html").write_text(page, encoding="utf-8")
    finalize(site, config.get("namespace", "glyph"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("site", type=Path)
    parser.add_argument("--config", type=Path, help="JSON file, defaults to stdin")
    args = parser.parse_args()
    try:
        export(
            args.root,
            args.site,
            json.loads(args.config.read_text()) if args.config else json.load(sys.stdin),
        )
    except (OSError, KeyError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")
