"""Run Glyph's Android project with pinned Gradle and SDL sources."""
import argparse
import os
from pathlib import Path
import subprocess

from mobile_deps import add_source_options, export_sources

PROJECT = Path(__file__).resolve().parents[1] / "platform/android"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_source_options(parser)
    parser.add_argument("gradle_args", nargs=argparse.REMAINDER, help="Pass Gradle arguments after --")
    args = vars(parser.parse_args())
    flags = args.pop("gradle_args")
    if flags[:1] == ["--"]:
        flags = flags[1:]
    env = os.environ.copy()
    studio = Path("/Applications/Android Studio.app/Contents/jbr/Contents/Home")
    if (studio / "bin/java").is_file():
        env.setdefault("JAVA_HOME", str(studio))
    sdk = Path(env.get("ANDROID_HOME") or env.get("ANDROID_SDK_ROOT") or Path.home() / "Library/Android/sdk")
    if not (sdk / "platforms/android-35/android.jar").is_file():
        parser.error(f"Set ANDROID_HOME to an Android SDK with platform 35. Checked {sdk}")
    env["ANDROID_HOME"] = str(sdk.resolve())
    roots = export_sources(args, android=True)
    subprocess.run([roots["gradle"], "--console=plain",
                    f"-Pglyph.sdl2Root={roots['SDL2']}",
                    f"-Pglyph.sdl2ImageRoot={roots['SDL2_IMAGE']}",
                    f"-Pglyph.sdl2TtfRoot={roots['SDL2_TTF']}",
                    f"-Pglyph.sdl2MixerRoot={roots['SDL2_MIXER']}",
                    "-Pglyph.cmakeVersion=3.31.6", "-Pglyph.mediaPreset=wav-vorbis",
                    *(flags or [":app:assembleDebug"])], cwd=PROJECT, env=env, check=True)


if __name__ == "__main__":
    main()
