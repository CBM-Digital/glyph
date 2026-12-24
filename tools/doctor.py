"""Check an engine checkout, target prerequisites and optional linked player."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from build_record import INFO, ROOT, revision, source, verify_player

TOOLS = {
    "desktop": ("cmake", "curl") if os.name == "nt" else ("cmake", "pkg-config"),
    "web": ("git", "bash", "cmake", "ninja"),
    "ios": ("curl", "cmake", "ninja", "xcrun", "codesign", "ditto"),
    "android": ("curl",),
}


def require(target, report, requirements, expected):
    if report.get("version") != INFO["version"]:
        raise ValueError(
            f"Expected Glyph {INFO['version']}, found {report.get('version', 'unknown')}. Rebuild {target}."
        )
    if report.get("target") != target or report.get("api") != requirements.get("api", INFO["api"]):
        raise ValueError(f"Incompatible {target} player or API level. Found {report}")
    if expected != "unknown" and report.get("revision") != expected:
        raise ValueError(
            f"Expected Glyph {expected}, found {report.get('revision', 'unknown')}. Check the checkout and rebuild {target}."
        )
    missing = [
        key
        for group in ("common", target)
        for key in requirements.get(group, [])
        if report.get(key) is not True
    ]
    if missing:
        raise ValueError(f"Missing {target} capabilities: {', '.join(missing)}")


def prerequisites(target):
    missing = [name for name in TOOLS[target] if not shutil.which(name)]
    if missing:
        raise ValueError(f"Missing {target} tools: {', '.join(missing)}")
    if target == "android":
        from build_android import export_tools

        export_tools()
    if target == "ios":
        env = os.environ.copy()
        env.setdefault("DEVELOPER_DIR", "/Applications/Xcode.app/Contents/Developer")
        subprocess.run(
            ["xcrun", "--sdk", "iphonesimulator", "--show-sdk-path"],
            env=env,
            stdout=subprocess.DEVNULL,
            check=True,
        )
    if target == "desktop" and os.name != "nt":
        subprocess.run(
            [
                "pkg-config",
                "--print-errors",
                "--exists",
                "sdl2",
                "SDL2_image",
                "SDL2_ttf",
                "SDL2_mixer",
            ],
            check=True,
        )


def check(target, pin=None, requirements=None, built=False, ensure=False, config=None, release=False, sha=None,
          package=None, offline=False):
    selected = source()
    current = selected["revision"]
    if release and (selected["dirty"] or current == "unknown"):
        raise ValueError("Release provenance requires a clean resolved Git checkout")
    expected = pin.read_text().strip() if pin else (sha if sha is not None else current)
    if (pin or sha is not None) and not re.fullmatch("[0-9a-f]{40}", expected):
        raise ValueError(f"Expected a full Git revision in {pin or '--sha'}")
    report = dict(version=INFO["version"], api=INFO["api"], revision=current, target=target)
    report.update(dict.fromkeys(INFO["common"] + INFO[target], True))
    needs = json.loads(requirements.read_text()) if requirements else {}
    require(target, report, needs, expected)
    prerequisites(target)
    env = os.environ.copy()
    if offline:
        env["GLYPH_OFFLINE"] = "1"
    if target in ("ios", "android") and (ensure or built):
        if not package or config:
            raise ValueError("Pass mobile packaging arguments after --package, including build options")
        if target == "ios":
            from package_ios import options
        else:
            from package_android import options
        from mobile_record import verify_package
        args = options(package)
        if ensure:
            subprocess.run([sys.executable, ROOT / f"tools/package_{target}.py", *package],
                           check=True, stdout=sys.stderr, env=env)
        if source() != selected:
            raise ValueError("Engine source changed during packaging")
        report = verify_package(target, args, selected)["capabilities"]
        require(target, report, needs, expected)
        return report
    if package is not None:
        raise ValueError("--package requires ios or android with --ensure or --built")
    if target == "web" and config not in (None, "native", "compat"):
        raise ValueError("Web configuration must be native or compat")
    if target == "desktop" and config not in (None, "Release", "Debug", "RelWithDebInfo"):
        raise ValueError("Invalid desktop configuration")
    if ensure:
        if target == "desktop":
            command = [sys.executable, ROOT / "tools/desktop.py", "--config", config or "Release", "build"]
        elif target == "web":
            command = ["bash", ROOT / "tools/build-web.sh"]
            if config == "compat":
                command.append("--no-wasm-exceptions")
        subprocess.run(command, check=True, stdout=sys.stderr, env=env)
    if built or ensure:
        if source() != selected:
            raise ValueError("Engine source changed during check")
        directory = ROOT / ("build/web" if target == "web" else "build")
        record = verify_player(target, directory, "Release" if target == "web" else config or "Release", selected)
        if target == "web" and config and config != ("native" if record["configuration"]["wasmExceptions"] else "compat"):
            raise ValueError(f"Unexpected web exception configuration, expected {config}")
        report = record["capabilities"]
        require(target, report, needs, expected)
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=TOOLS)
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--pin", type=Path)
    selection.add_argument("--sha", help="Require a full commit without changing the checkout")
    parser.add_argument("--release", action="store_true", help="Require clean resolved Git provenance")
    parser.add_argument("--requirements", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--built", action="store_true")
    mode.add_argument("--ensure", action="store_true", help="Build incrementally, then verify the player")
    parser.add_argument("--offline", action="store_true", help="Use installed tools and cached dependencies only")
    parser.add_argument("--package", nargs=argparse.REMAINDER, help="Remaining arguments for the mobile packager")
    parser.add_argument("--config", help="Desktop build type or web native/compat")
    try:
        print(json.dumps(check(**vars(parser.parse_args())), sort_keys=True))
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Glyph setup failed: {error}\n")
