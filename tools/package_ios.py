"""Build and sign a local Apple Silicon iPhone Simulator app from a staged game."""
import argparse
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def supported_orientations(mode):
    landscape = ["UIInterfaceOrientationLandscapeLeft", "UIInterfaceOrientationLandscapeRight"]
    portrait = ["UIInterfaceOrientationPortrait"]
    return {"auto": portrait + landscape, "landscape": landscape, "portrait": portrait}[mode]


def export(bundle, output, *, identifier, title, version, build, icon, sources, archive=None,
           orientation="auto"):
    bundle, output = bundle.resolve(), output.absolute()
    if not (bundle / "game.glyph").is_file() or output.suffix != ".app":
        raise ValueError("Expected a bundle containing game.glyph and an .app destination")
    if output.is_symlink() or output.resolve().is_relative_to(bundle) or bundle.is_relative_to(output.resolve()):
        raise ValueError("Use separate source and output directories")
    if archive and (archive.suffix != ".zip" or archive.resolve().is_relative_to(bundle)
                    or archive.resolve().is_relative_to(output.resolve())):
        raise ValueError("Choose a .zip destination outside the source and app")
    for reserved in ("Info.plist", "glyph_ios", "_CodeSignature", "GlyphIcon.png"):
        if (bundle / reserved).exists():
            raise ValueError(f"Reserved iOS resource name: {reserved}")
    for key, path in sources.items():
        if not (path / "CMakeLists.txt").is_file():
            raise ValueError(f"{key} requires a source directory: {path}")
    if output.exists():
        with (output / "Info.plist").open("rb") as f:
            if plistlib.load(f).get("CFBundleIdentifier") != identifier:
                raise ValueError("Refusing to replace an unrelated app")
    for path in bundle.rglob("*"):
        if path.is_symlink():
            raise ValueError(f"Stage regular files before exporting: {path}")
    env = os.environ.copy()
    env.setdefault("DEVELOPER_DIR", "/Applications/Xcode.app/Contents/Developer")

    def run(*args, **kwargs):
        return subprocess.run(args, check=True, env=env, **kwargs)

    def xcrun(*args):
        return run("xcrun", *args, capture_output=True, text=True).stdout.strip()

    cache = ROOT / "build/ios-export"
    run("cmake", "-S", ROOT, "-B", cache, "-G", "Ninja",
        "-DCMAKE_SYSTEM_NAME=iOS", "-DCMAKE_OSX_ARCHITECTURES=arm64",
        "-DCMAKE_POLICY_VERSION_MINIMUM=3.5", "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_OSX_DEPLOYMENT_TARGET=15.0", "-DGLYPH_REQUIRE_MEDIA=ON",
        "-DGLYPH_IOS_EXTERNAL_BUNDLE=ON",
        "-DCMAKE_OSX_SYSROOT=" + xcrun("--sdk", "iphonesimulator", "--show-sdk-path"),
        "-DCMAKE_C_COMPILER=" + xcrun("--find", "clang"),
        "-DCMAKE_CXX_COMPILER=" + xcrun("--find", "clang++"),
        "-DCMAKE_OBJC_COMPILER=" + xcrun("--find", "clang"),
        *(f"-DGLYPH_IOS_{key}_ROOT={path.resolve()}" for key, path in sources.items()))
    run("cmake", "--build", cache, "--target", "glyph_ios", "--parallel", "8")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        staging = Path(temp)
        app = staging / output.name
        shutil.copytree(bundle, app)
        executable = "glyph_ios"
        shutil.copy2(cache / "glyph_ios.app" / executable, app / executable)
        info = {
            "CFBundleIdentifier": identifier, "CFBundleName": title, "CFBundleDisplayName": title,
            "CFBundleExecutable": executable, "CFBundlePackageType": "APPL",
            "CFBundleInfoDictionaryVersion": "6.0", "CFBundleDevelopmentRegion": "en",
            "CFBundleShortVersionString": version, "CFBundleVersion": build,
            "CFBundleSupportedPlatforms": ["iPhoneSimulator"], "MinimumOSVersion": "15.0",
            "LSRequiresIPhoneOS": True, "UIDeviceFamily": [1, 2],
            "UILaunchScreen": {}, "UIRequiresFullScreen": True,
            "UISupportedInterfaceOrientations": supported_orientations(orientation),
        }
        if icon:
            shutil.copyfile(icon, app / "GlyphIcon.png")
            info["CFBundleIconFiles"] = ["GlyphIcon.png"]
        (app / "Info.plist").write_bytes(plistlib.dumps(info))
        run("codesign", "--force", "--sign", "-", app)
        run("codesign", "--verify", "--strict", app)
        if archive:
            archive.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=archive.parent) as work:
                zipped = Path(work) / "app.zip"
                run("ditto", "-c", "-k", "--norsrc", "--noextattr", "--noacl", "--keepParent", app, zipped)
                os.replace(zipped, archive)
        previous = staging / "previous"
        if output.exists():
            output.rename(previous)
        try:
            app.rename(output)
        except OSError:
            if previous.exists():
                previous.rename(output)
            raise


def options(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--identifier", required=True)
    parser.add_argument("--title", required=True)
    parser.add_argument("--version", default="1.0")
    parser.add_argument("--build", default="1")
    parser.add_argument("--icon", type=Path)
    parser.add_argument("--orientation", choices=("auto", "portrait", "landscape"), default="auto")
    parser.add_argument("--archive", type=Path)
    from mobile_deps import add_source_options
    add_source_options(parser)
    return vars(parser.parse_args(argv))


if __name__ == "__main__":
    from mobile_deps import export_sources
    from mobile_record import packaging
    args = options()
    with packaging("ios", args):
        build_args = args.copy()
        sources = export_sources(build_args)
        export(**build_args, sources=sources)
