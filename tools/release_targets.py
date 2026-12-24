"""Target adapters for the release CLI. All writes go to fresh staging paths."""
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import zipfile
import tempfile

from build_record import ROOT, verify_player
from release_files import files


def environment(key, value):
    os.environ[key] = value
    if os.getenv("GITHUB_ENV"):
        with open(os.environ["GITHUB_ENV"], "a", encoding="utf-8") as out:
            print(f"{key}={value}", file=out)


def setup(target):
    if target == "windows":
        import windows_sdk
        windows_sdk.prepare()
    elif target in ("mac", "ios"):
        subprocess.run(["brew", "install", "cmake", "ninja", "pkg-config", "sdl2", "sdl2_image",
                        "sdl2_ttf", "sdl2_mixer", "readline"], check=True)
        prefix = subprocess.check_output(["brew", "--prefix", "readline"], text=True).strip()
        environment("PKG_CONFIG_PATH", os.pathsep.join(filter(None, [prefix + "/lib/pkgconfig",
                                                                     os.getenv("PKG_CONFIG_PATH")])))
    elif target == "android":
        from build_android import export_tools, sdk_packages
        if os.getenv("JAVA_HOME_17_X64"):
            environment("JAVA_HOME", os.environ["JAVA_HOME_17_X64"])
        sdk = Path(os.environ.get("ANDROID_HOME") or os.environ["ANDROID_SDK_ROOT"])
        manager = "sdkmanager.bat" if os.name == "nt" else "sdkmanager"
        subprocess.run([sdk / "cmdline-tools/latest/bin" / manager, *sdk_packages(sdk)], check=True)
        export_tools()
    elif target == "web":
        subprocess.run(["bash", ROOT / "tools/build-web.sh"], check=True)
    if target in ("ios", "android", "windows"):
        import mobile_deps
        components = {"SDL2_TTF", "SDL2_MIXER"} if target == "windows" else None
        mobile_deps.prepare(android=target == "android", components=components)


def merge(src, dest):
    if src:
        for name, p in files(src).items():
            out = dest / name
            out.parent.mkdir(parents=True, exist_ok=True)
            with out.open("xb") as f:
                f.write(p.read_bytes())


def mac(bundle, dest, game, options, icon, notices, selection):
    import package_mac
    resources = dest / "Contents/Resources"
    shutil.copytree(bundle, resources)
    info = dict(CFBundleExecutable=game["executable"], CFBundleIdentifier=game["identifier"],
                CFBundleDisplayName=game["title"], CFBundleName=game["title"], CFBundlePackageType="APPL",
                CFBundleShortVersionString=game["version"], CFBundleVersion=str(game["build"]),
                NSHighResolutionCapable=True, GlyphTitle=game["title"], GlyphEntry=game["entry"],
                GlyphProfileDirectory=game["profileDirectory"], GlyphProfileFile=game["profileFile"],
                GlyphBlackLetterbox=game.get("blackLetterbox", False),
                GlyphLowLatencyAudio=game.get("lowLatencyAudio", False),
                GlyphPreviewTitle=options.get("previewTitle", "Preview"))
    if icon:
        if icon.suffix.lower() != ".icns":
            raise ValueError("Mac icon must be .icns")
        info["CFBundleIconFile"] = "Game.icns"
        shutil.copyfile(icon, resources / "Game.icns")
    (resources.parent / "Info.plist").write_bytes(plistlib.dumps(info))
    package_mac.package(dest, notices=notices)
    return verify_player("desktop", ROOT / "build", "Release", selection)


def mobile(target, bundle, dest, game, options, icon, notices, selection):
    from mobile_record import packaging, receipt, verify_package
    argv = [str(bundle), str(dest), "--identifier", game["identifier"], "--title", game["title"],
            "--version", game["version"], "--build", str(game["build"])]
    if icon:
        argv += ["--icon", str(icon)]
    if "media" in options:
        argv += ["--media", str(options["media"])]
    if "orientation" in options:
        argv += ["--orientation", options["orientation"]]
    if target == "ios":
        import package_ios
        from mobile_deps import export_sources
        args = package_ios.options(argv)
        params = args.copy()
        params["sdl_notices"] = bundle / "Notices"
        sources = export_sources(params)
        merge(notices, bundle / "Notices")
        with packaging(target, args):
            package_ios.export(**params, sources=sources)
    else:
        import package_android
        folder = dest.parent / "Notices"
        merge(notices, folder)
        argv += ["--notices", str(folder), "--entry", game["entry"],
                 "--asset-root", options.get("assetRoot", "game"), "--abi", options.get("abi", "arm64-v8a")]
        if options.get("backPauses"):
            argv.append("--back-pauses")
        if options.get("debug"):
            argv.append("--debug")
        args = package_android.options(argv)
        with packaging(target, args):
            package_android.export(**args)
        # The mobile builder writes stock notices before assembling the APK.
        if notices:
            for name, p in files(notices).items():
                if (folder / name).read_bytes() != p.read_bytes():
                    raise ValueError(f"Conflicting notice: {name}")
    result = verify_package(target, args, selection)
    receipt(args).unlink()
    return result


def build(target, bundle, dest, game, options, icon, notices, selection):
    if target == "windows":
        import package_windows
        result = package_windows.export(bundle, dest, game, icon, selection)
        merge(notices, dest / "Notices")
        return result
    if target == "mac":
        return mac(bundle, dest, game, options, icon, notices, selection)
    if target == "web":
        import export_web
        from offline_web import finalize
        config = dict(options)
        for key in ("entry", "id", "title"):
            if config.setdefault(key, game[key]) != game[key]:
                raise ValueError(f"Conflicting web {key}")
        export_web.export(bundle, dest, config)
        if notices:
            merge(notices, dest / "Notices")
            finalize(dest, config.get("namespace", "glyph"))
        return verify_player("web", ROOT / "build/web", "Release", selection)
    return mobile(target, bundle, dest, game, options, icon, notices, selection)


def smoke(payload, target, game, frames=15, deny=(), zipped=None):
    if target not in ("mac", "windows") or not 1 <= frames <= 10000:
        raise ValueError("Smoke requires a desktop target and 1..10000 frames")
    with tempfile.TemporaryDirectory() as tmp:
        cwd = Path(tmp).resolve()
        app = cwd / payload.name
        if zipped and target == "mac":
            subprocess.run(["ditto", "-x", "-k", zipped, cwd], check=True)
        elif zipped:
            with zipfile.ZipFile(zipped) as package:
                package.extractall(cwd)
        else:
            shutil.copytree(payload, app)
        from build_record import tree
        if tree(app) != tree(payload):
            raise ValueError("Installed archive differs from staged payload")
        profile = cwd / "isolated" / game["profileFile"]
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
                   GLYPH_PROFILE_PATH=str(profile), GLYPH_SMOKE_FRAMES=str(frames))
        if target == "mac":
            subprocess.run(["codesign", "--verify", "--deep", "--strict", app], check=True)
            exe = app / "Contents/MacOS" / game["executable"]
            for file in [exe, *(app / "Contents/Frameworks").glob("*.dylib")]:
                for line in subprocess.check_output(["otool", "-L", file], text=True).splitlines()[1:]:
                    dep = line.strip().split(" (")[0]
                    if not dep.startswith(("/usr/lib/", "/System/Library/", "@loader_path/",
                                           "@executable_path/../Frameworks/")):
                        raise ValueError(f"Unrelocated dependency: {dep}")
            paths = [ROOT, Path("/opt/homebrew"), Path("/usr/local"), *deny]
            policy = "(version 1)(allow default)(deny network*)"
            for path in paths:
                policy += f"(deny file-read* (subpath {json.dumps(str(path.resolve()))}))"
            policy += f"(deny file-write* (subpath {json.dumps(str(app))}))"
            cmd = ["sandbox-exec", "-p", policy, "/usr/bin/env", "DYLD_PRINT_LIBRARIES=1",
                   exe, "--frames", str(frames)]
        else:
            env["PATH"] = str(Path(os.environ["SYSTEMROOT"]) / "System32")
            cmd = [app / (game["executable"] + ".exe")]
        for _ in range(2):
            result = subprocess.run(cmd, cwd=cwd, env=env, timeout=45, capture_output=True)
            log = result.stderr.decode(errors="replace")
            if result.returncode or "warning:" in log or "scene activation failed" in log:
                raise ValueError(f"Desktop smoke failed ({result.returncode}): {log}")
            if target == "mac":
                for lib in (app / "Contents/Frameworks").glob("*.dylib"):
                    if str(lib) not in log:
                        raise ValueError(f"Bundled library was not loaded: {lib}")
            if tree(app) != tree(payload):
                raise ValueError("Player modified its installation")

