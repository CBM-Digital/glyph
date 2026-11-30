"""Copy a Glyph bundle to a static host directory and write its game manifest."""

import argparse
import json
from pathlib import Path
import re
import shutil


def package(root, entry, game_id, output):
    root = root.resolve(strict=True)
    output = output.resolve()
    if root == output or root in output.parents or output in root.parents:
        raise ValueError("source and output directories must be separate")
    if not re.fullmatch(r"[A-Za-z0-9_-]+", game_id):
        raise ValueError("use letters, digits, underscores or hyphens for the game ID")
    files = []
    for path in sorted(root.rglob("*")):
        relative = path.relative_to(root)
        if any(part.startswith(".") for part in relative.parts):
            continue
        if path.is_symlink():
            raise ValueError(f"bundle contains a symbolic link: {relative}")
        if path.is_file():
            if relative.as_posix() == "game.json" or "\\" in relative.as_posix():
                raise ValueError(f"unsupported bundle path: {relative}")
            files.append(relative.as_posix())
    if entry not in files or not entry.endswith(".glyph"):
        raise ValueError(f"entry must be a relative .glyph file in the bundle: {entry}")
    for name in files:
        target = output / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / name, target)
    manifest = {"id": game_id, "entry": entry, "files": files}
    (output / "game.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("entry")
    parser.add_argument("game_id")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        package(args.root, args.entry, args.game_id, args.output)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
