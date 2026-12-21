"""Run Glyph's Android project with pinned Gradle and SDL sources."""

import argparse
import os
from pathlib import Path
import subprocess
import shutil
import re

from mobile_deps import add_source_options, export_sources

PROJECT = Path(__file__).resolve().parents[1] / "platform/android"


def environment():
    env = os.environ.copy()
    studio = Path("/Applications/Android Studio.app/Contents/jbr/Contents/Home")
    if not env.get("JAVA_HOME") and (studio / "bin/java").is_file():
        env["JAVA_HOME"] = str(studio)
    java = (
        Path(env["JAVA_HOME"]) / "bin" / ("java.exe" if os.name == "nt" else "java")
        if env.get("JAVA_HOME")
        else shutil.which("java")
    )
    if not java or not os.access(java, os.X_OK):
        raise ValueError(f"Set JAVA_HOME to a JDK 17+ installation. Checked {java or 'PATH'}")
    version = subprocess.run([java, "-version"], capture_output=True, text=True)
    match = re.search(r'version "(\d+)', version.stderr + version.stdout)
    if version.returncode or not match or int(match[1]) < 17:
        raise ValueError(f"Expected JDK 17+ at {java}. Check JAVA_HOME")
    sdk = Path(
        env.get("ANDROID_HOME")
        or env.get("ANDROID_SDK_ROOT")
        or Path.home() / "Library/Android/sdk"
    )
    if not (sdk / "platforms/android-35/android.jar").is_file():
        raise ValueError(f"Set ANDROID_HOME to an Android SDK with platform 35. Checked {sdk}")
    env["ANDROID_HOME"] = str(sdk.resolve())
    return env


def sdk_packages(sdk):
    signer = sdk / "build-tools/34.0.0" / ("apksigner.bat" if os.name == "nt" else "apksigner")
    return {
        "platforms;android-35": sdk / "platforms/android-35/android.jar",
        "build-tools;34.0.0": signer,
        "ndk;28.2.13676358": sdk / "ndk/28.2.13676358/source.properties",
        "cmake;3.31.6": sdk / "cmake/3.31.6/bin" / ("cmake.exe" if os.name == "nt" else "cmake"),
    }


def export_tools():
    env = environment()
    sdk = Path(env["ANDROID_HOME"])
    required = sdk_packages(sdk)
    missing = [name for name, path in required.items() if not path.is_file()]
    if missing:
        raise ValueError(
            f"Missing SDK packages under {sdk}. Run sdkmanager " + " ".join(map(repr, missing))
        )
    return env, required["build-tools;34.0.0"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_source_options(parser)
    parser.add_argument(
        "--debug", action="store_true",
        help="Assemble debug instead of optimized when no Gradle task is supplied",
    )
    parser.add_argument(
        "--sdk-packages", action="store_true", help="Print required sdkmanager packages"
    )
    parser.add_argument(
        "--check", action="store_true", help="Verify Java and Android export prerequisites"
    )
    parser.add_argument(
        "gradle_args", nargs=argparse.REMAINDER, help="Pass Gradle arguments after --"
    )
    args = vars(parser.parse_args())
    if args.pop("sdk_packages"):
        print(*sdk_packages(Path(".")), sep="\n")
        return
    if args.pop("check"):
        try:
            env, signer = export_tools()
        except ValueError as error:
            parser.error(str(error))
        print(
            f"Android SDK {env['ANDROID_HOME']}, Java {env.get('JAVA_HOME', 'PATH')}, signer {signer}"
        )
        return
    debug = args.pop("debug")
    flags = args.pop("gradle_args")
    if flags[:1] == ["--"]:
        flags = flags[1:]
    if debug and any(not flag.startswith("-") for flag in flags):
        parser.error("Use --debug or an explicit Gradle task, not both")
    if debug or not flags:
        flags.insert(0, ":app:assembleDebug" if debug else ":app:assembleOptimized")
    try:
        env = environment()
    except ValueError as error:
        parser.error(str(error))
    roots = export_sources(args, android=True)
    subprocess.run(
        [
            roots["gradle"],
            "--console=plain",
            *(["--offline"] if env.get("GLYPH_OFFLINE") == "1" else []),
            f"-Pglyph.sdl2Root={roots['SDL2']}",
            f"-Pglyph.sdl2ImageRoot={roots['SDL2_IMAGE']}",
            f"-Pglyph.sdl2TtfRoot={roots['SDL2_TTF']}",
            f"-Pglyph.sdl2MixerRoot={roots['SDL2_MIXER']}",
            "-Pglyph.cmakeVersion=3.31.6",
            "-Pglyph.mediaPreset=wav-vorbis",
            *flags,
        ],
        cwd=PROJECT,
        env=env,
        check=True,
    )


if __name__ == "__main__":
    main()
