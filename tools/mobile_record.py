"""Publish a sibling receipt only after the stock mobile packager verifies its output."""

from contextlib import contextmanager
import json
from pathlib import Path

from build_record import INFO, record, source, tree, write
from mobile_deps import GRADLE, SDL


def configuration(target, args):
    settings = {key: str(value.resolve()) if isinstance(value, Path) else value
                for key, value in args.items()
                if key not in ("bundle", "output", "archive", "notices", "sdl_notices", "icon")}
    settings["bundleHash"] = tree(args["bundle"])
    if args.get("icon"):
        settings["iconHash"] = tree(args["icon"])
    settings["type"] = ("optimized" if args["optimized"] else "debug") if target == "android" else "Release"
    settings["defaultSDL"] = {key: version for key, (version, _) in SDL.items()}
    if target == "android":
        settings["gradle"] = GRADLE[0]
    else:
        settings["platform"] = "iphonesimulator-arm64"
    return settings


def package_record(target, args, selection, settings):
    output = args["output"]
    paths = {output.name: output}
    if args.get("archive"):
        paths[args["archive"].name] = args["archive"]
    report = dict(version=INFO["version"], api=INFO["api"], revision=selection["revision"], target=target)
    report.update(dict.fromkeys(INFO["common"] + INFO[target], True))
    return record(selection, report, settings, paths)


def receipt(args):
    return Path(str(args["output"]) + ".build-record.json")


@contextmanager
def packaging(target, args):
    selected = source()
    settings = configuration(target, args)
    yield
    if source() != selected or configuration(target, args) != settings:
        raise ValueError("Source or package inputs changed during export")
    write(receipt(args), package_record(target, args, selected, settings))


def verify_package(target, args, selected):
    saved = json.loads(receipt(args).read_text())
    if saved != package_record(target, args, selected, configuration(target, args)):
        raise ValueError(f"Stale {target} package or mismatched build record")
    return saved
