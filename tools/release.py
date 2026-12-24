"""Build and verify local game releases. See docs/release.md."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import release_targets
from build_record import digest, fingerprint, source, tree, write
from doctor import require
from glyph_assets import relative, replace_all, separate, stage_assets
from release_files import archive, files, inventory, publish

TARGETS = ("windows", "mac", "web", "ios", "android")


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def component(value):
    if "/" in relative(value) or value.startswith("."):
        raise ValueError(f"Expected a single component: {value}")
    return value


def revision(sha, root=None):
    if not re.fullmatch("[a-f0-9]{40}", sha) or sha == "0" * 40:
        raise ValueError("Expected full lowercase commit ID")
    if root:
        def git(*args):
            return subprocess.check_output(["git", "-C", root, *args], text=True).strip()
        if git("rev-parse", "HEAD") != sha or git("status", "--porcelain", "--untracked-files=normal"):
            raise ValueError(f"Expected clean game checkout at {sha}")


def metadata(game):
    if not re.fullmatch("[A-Za-z0-9_-]+", game["id"]):
        raise ValueError("Invalid game id")
    if not re.fullmatch(r"[A-Za-z][\w-]*(?:\.[A-Za-z][\w-]*)+", game["identifier"], re.ASCII):
        raise ValueError("Expected a reverse DNS identifier")
    if not game["title"].strip() or re.search(r"[\x00-\x1f]", game["title"]):
        raise ValueError("Invalid game title")
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,2}", game["version"]):
        raise ValueError("Invalid version")
    if type(game["build"]) is not int or game["build"] < 1:
        raise ValueError("Expected positive build number")
    for key in ("blackLetterbox", "lowLatencyAudio"):
        if type(game.get(key, False)) is not bool:
            raise ValueError(f"Expected boolean {key}")
    for key in ("id", "executable", "appName", "profileDirectory", "profileFile"):
        component(game[key])
    if not relative(game["entry"]).endswith(".glyph"):
        raise ValueError("Expected .glyph entry")
    revision(game["gameRevision"])
    revision(game["engineRevision"])


def paths(target, game):
    name = game["id"]
    return {"windows": name, "mac": game["appName"] + ".app", "ios": game["appName"] + ".app",
            "web": "site", "android": name + ".apk"}[target], name + ".zip"


def validate(receipt, engine, expected=None):
    core = {k: v for k, v in receipt.items() if k != "packageFingerprint"}
    if receipt["schema"] != 1 or fingerprint(core) != receipt["packageFingerprint"]:
        raise ValueError("Invalid package receipt")
    target, game, build = receipt["target"], receipt["game"], receipt["build"]
    metadata(game)
    if expected is not None and game["gameRevision"] != expected:
        raise ValueError("Unexpected game revision")
    if (target not in TARGETS or paths(target, game) != (receipt["payload"], receipt["archive"])
            or engine["dirty"] or game["engineRevision"] != engine["revision"]
            or any(build[k] != v for k, v in engine.items())):
        raise ValueError("Expected exact clean engine revision and source fingerprint")
    kind = "desktop" if target in ("windows", "mac") else target
    if build["target"] != kind or build["schema"] != 1 or not build["artifacts"]:
        raise ValueError("Invalid player build")
    data = {k: v for k, v in build.items() if k not in ("buildFingerprint", "artifacts")}
    if fingerprint(data) != build["buildFingerprint"]:
        raise ValueError("Invalid build fingerprint")
    require(kind, build["capabilities"], game.get("requires", {}), engine["revision"])
    if kind == "desktop" and not build["configuration"].get("requireMedia"):
        raise ValueError("Expected media player")
    if not all(re.fullmatch("[a-f0-9]{64}", v) for v in receipt["files"].values()):
        raise ValueError("Invalid file digest")
    for key in ("build-record.json", receipt["archive"]):
        if key not in receipt["files"]:
            raise ValueError(f"Missing digest for {key}")


def local(root, receipt):
    if inventory(root) != receipt["files"] or read(root / "build-record.json") != receipt["build"]:
        raise ValueError("Changed or unexpected package files")
    archive(root / receipt["payload"], root / receipt["archive"], receipt["target"] == "web", False)


def verify(outputs, game_revision=None, game_root=None, targets=None, receipts=False):
    engine = source()
    seen = set()
    reference = None
    for path in outputs:
        receipt = read(path if receipts else path / "receipt.json")
        validate(receipt, engine, game_revision)
        game = receipt["game"]
        revision(game["gameRevision"], game_root)
        identity = [game[k] for k in ("id", "identifier", "gameRevision", "version", "build", "title")]
        if reference is not None and identity != reference:
            raise ValueError("Mismatched game builds")
        reference = identity
        if receipt["target"] in seen:
            raise ValueError("Repeated package target")
        seen.add(receipt["target"])
        if not receipts:
            local(path, receipt)
    if targets and sorted(seen) != sorted(targets):
        raise ValueError(f"Expected {targets}, found {sorted(seen)}")
    return receipt


def export(target, bundle, output, config, smoke=False, game_revision=None, game_root=None):
    bundle, output = separate(bundle, output)
    engine = source()
    data = read(config)
    options = data.get(target, {})
    game = {k: v for k, v in data.items() if k not in TARGETS and k not in ("icon", "notices")}
    game.setdefault("entry", "game.glyph")
    game.setdefault("profileDirectory", game["identifier"])
    game.setdefault("profileFile", "save.glyphdata")
    game.setdefault("appName", game["id"])
    game.setdefault("executable", game["id"])
    game["build"] = int(game["build"]) if isinstance(game["build"], str) else game["build"]
    metadata(game)
    if engine["dirty"] or game["engineRevision"] != engine["revision"]:
        raise ValueError("Release requires the pinned clean engine checkout")
    if game_revision is not None and game_revision != game["gameRevision"]:
        raise ValueError("Unexpected game revision")
    revision(game["gameRevision"], game_root)
    if target == "android":
        component(options.get("assetRoot", "game"))
    if target == "ios" and game["entry"] != "game.glyph":
        raise ValueError("iOS requires game.glyph")
    if target == "mac":
        component(game["entry"])
    if target == "web" and isinstance(options, str):
        options = read(config.parent / options)
    if "media" in options:
        options["media"] = str((config.parent / options["media"]).resolve(strict=True))
    icon = options.get("icon", data.get("icon"))
    icon = config.parent / icon if icon and target != "web" else None
    notices = config.parent / data["notices"] if data.get("notices") else None
    if notices:
        separate(notices, output)
        files(notices)
    manifest = files(bundle)
    if game["entry"] not in manifest or any(part.startswith(".") for k in manifest for part in k.split("/")):
        raise ValueError("Stage the entry and only public game files")
    if target in ("mac", "ios") and any(k.split("/")[0].lower() in ("notices", "game.icns") for k in manifest):
        raise ValueError("Use separate notices and icon inputs")

    def inputs():
        return dict(bundle=tree(bundle), icon=digest(icon) if icon else None,
                    notices=tree(notices) if notices else None, settings=fingerprint(options))

    selected = inputs()
    old = None
    if output.exists() and any(output.iterdir()):
        old = read(output / "receipt.json")
        if old["target"] != target or any(game[k] != old["game"][k] for k in ("id", "identifier")):
            raise ValueError("Refusing to replace unrelated output")
        metadata(old["game"])
        if fingerprint({k: v for k, v in old.items() if k != "packageFingerprint"}) != old["packageFingerprint"]:
            raise ValueError("Damaged previous receipt")
        if paths(target, old["game"]) != (old["payload"], old["archive"]):
            raise ValueError("Invalid previous output paths")
        local(output, old)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        work = Path(tmp)
        stage = work / "release"
        stage.mkdir()
        copy = work / "bundle"
        shutil.copytree(bundle, copy)
        if tree(copy) != selected["bundle"]:
            raise ValueError("Staged bundle mismatch")
        payload, zipped = paths(target, game)
        build = release_targets.build(target, copy, stage / payload, game, options, icon, notices, engine)
        write(stage / "build-record.json", build)
        archive(stage / payload, stage / zipped, target == "web")
        if smoke:
            release_targets.smoke(stage / payload, target, game, zipped=stage / zipped,
                                  deny=[bundle, *([game_root] if game_root else [])])
        receipt = dict(schema=1, game=game, target=target, build=build, inputs=selected,
                       payload=payload, archive=zipped, files=inventory(stage),
                       gameCheckoutVerified=bool(game_root))
        receipt["packageFingerprint"] = fingerprint(receipt)
        validate(receipt, engine, game_revision)
        write(stage / "receipt.json", receipt)
        if source() != engine or inputs() != selected:
            raise ValueError("Release inputs changed during build")
        revision(game["gameRevision"], game_root)
        if old:
            if read(output / "receipt.json") != old:
                raise ValueError("Output changed during build")
            local(output, old)
        elif output.exists() and any(output.iterdir()):
            raise ValueError("Output appeared during build")
        replace_all([(stage, output, work / "previous")])
    print(output / "receipt.json")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    cmd = parser.add_subparsers(dest="command", required=True)
    cmd.add_parser("setup").add_argument("target", choices=TARGETS)
    build = cmd.add_parser("export")
    build.add_argument("target", choices=TARGETS)
    build.add_argument("bundle", type=Path)
    build.add_argument("output", type=Path)
    build.add_argument("--config", type=Path, required=True)
    build.add_argument("--smoke", action="store_true")
    build.add_argument("--game-root", type=Path)
    build.add_argument("--game-revision")
    for name in ("verify", "verify-receipts"):
        check = cmd.add_parser(name)
        check.add_argument("outputs", nargs="+", type=Path)
        check.add_argument("--game-revision")
        check.add_argument("--game-root", type=Path)
        check.add_argument("--targets", nargs="+", choices=TARGETS)
    install = cmd.add_parser("publish")
    install.add_argument("output", type=Path)
    install.add_argument("--payload", type=Path)
    install.add_argument("--archive", type=Path)
    install.add_argument("--adopt", action="store_true")
    smoke = cmd.add_parser("smoke")
    smoke.add_argument("output", type=Path)
    smoke.add_argument("--frames", type=int, default=15)
    smoke.add_argument("--deny", type=Path, action="append", default=[])
    assets = cmd.add_parser("assets")
    for key in ("source", "output", "manifest"):
        assets.add_argument(key, type=Path)
    assets.add_argument("--quality", type=lambda v: v if v == "marked" else json.loads(v))
    assets.add_argument("--pcm", type=json.loads)
    assets.add_argument("--ffmpeg", type=Path)
    assets.add_argument("--incremental", action="store_true")
    args = vars(parser.parse_args())
    action = args.pop("command")
    if action == "setup":
        release_targets.setup(**args)
    elif action == "export":
        export(**args)
    elif action.startswith("verify"):
        verify(**args, receipts=action == "verify-receipts")
    elif action == "assets":
        args["manifest"] = read(args["manifest"])
        runtime, report = stage_assets(**args)
        print(json.dumps(dict(manifest=runtime, report=report)))
    else:
        output = args.pop("output")
        receipt = verify([output])
        if action == "publish":
            publish(output, receipt, **args)
        else:
            release_targets.smoke(output / receipt["payload"], receipt["target"], receipt["game"],
                                  zipped=output / receipt["archive"], **args)


if __name__ == "__main__":
    main()
