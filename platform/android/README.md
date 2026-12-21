# Glyph Android

This Gradle project builds the SDL host as `libglyph.so` and packages
`examples/arcade` into the APK assets as `examples/arcade`.

## Pinned build from the repository root

Install Python 3.12+, curl, JDK 17+ and Android SDK platform 35, build-tools 34.0.0, NDK 28.2.13676358 and CMake 3.31.6. Set `ANDROID_HOME` and `JAVA_HOME` if the SDK and Android Studio JDK are outside their default macOS locations.

```sh
python3 tools/build_android.py -- -Pglyph.abiFilters=arm64-v8a
```

This command downloads and verifies Gradle 8.10.2 and four SDL source archives. It uses WAV and Vorbis audio. Paths in Gradle arguments resolve from `platform/android`. To prefetch just the archives and source trees, run `python3 tools/mobile_deps.py --android`. Add `--offline` to check the cache without downloading. Gradle also needs its Maven dependencies on the first build. Use `--sdl-notices DIRECTORY` before `--` to collect the stock media notices, including vendored FreeType and stb Vorbis.

## Verified local APKs

For a staged game, use a separate notices directory and output file. The exporter checks every packaged asset and notice against the staged bytes and runs apksigner before replacing the output. It verifies architecture and 16 KiB ELF load alignment on every native library, plus 16 KiB ZIP alignment for uncompressed libraries. Run `python3 tools/build_android.py --check` to diagnose the JDK and SDK without downloading or building. Use `--sdk-packages` to list the exact sdkmanager inputs.

```sh
python3 tools/package_android.py examples/moving-rect build/rect.apk \
  --identifier org.example.movingrect --title "Moving Rect" --notices build/rect-notices
```

The exporter and pinned build default to `:app:assembleOptimized` (native CMake Release, non-debuggable). For debugging, add `--debug` to either Python command before any `--` separator and choose a separate APK filename. Both variants use the local debug keystore. Both builds install under the supplied ID, so one replaces the other on upgrade. Neither is intended for store distribution. The Gradle intermediate APK is `app/build/outputs/apk/optimized/app-optimized.apk`.

The default is arm64-v8a. Use `--abi x86_64` for Intel emulators. Pass `--asset-root`, `--entry`, `--version`, `--build`, `--icon`, `--orientation` and `--back-pauses` as needed. Keep the application ID and signing key stable for upgrades. The Android workflow runs the verifier tests and checks the sample APK signature.

## Manual Gradle setup

- Android Studio with SDK, NDK, CMake, and a device or emulator.
- SDL2 Android source checkout or Android distribution.
- SDL2_image, SDL2_ttf and SDL2_mixer Android source/prebuilt roots for production PNG, bundled-font and audio support.

Create `platform/android/local.properties` from the example:

```properties
sdk.dir=/Users/you/Library/Android/sdk
glyph.sdl2Root=/absolute/path/to/SDL2
glyph.sdl2ImageRoot=/absolute/path/to/SDL2_image
glyph.sdl2TtfRoot=/absolute/path/to/SDL2_ttf
glyph.sdl2MixerRoot=/absolute/path/to/SDL2_mixer
```

`glyph.sdl2Root` must contain SDL's Android Java sources at
`android-project/app/src/main/java`, because `GlyphActivity` extends SDL's
`org.libsdl.app.SDLActivity`.

`glyph.requireMedia` defaults to `ON`: missing release media dependencies fail configuration. For an explicitly limited engine-development build, use `-Pglyph.requireMedia=OFF`. The revised touch adapter has synthetic multi-contact tests; actual Android packaging, audio, safe-area controls, purchase restoration and device performance remain unvalidated. See [arcade status](../../docs/ARCADE_IMPLEMENTATION.md).

## Build and launch

```bash
cd platform/android
./gradlew :app:assembleOptimized
./gradlew :app:installOptimized
adb shell monkey -p com.glyph.runtime 1
```

Useful overrides:

```bash
./gradlew :app:assembleOptimized -Pglyph.abiFilters=arm64-v8a
./gradlew :app:assembleOptimized -Pglyph.compileSdk=35 -Pglyph.targetSdk=35
```

## Export another game

From `platform/android`, pass a directory containing only the files to ship. Relative paths resolve from this Gradle project. The entry is relative to that directory.

```sh
./gradlew :app:assembleOptimized -Pglyph.bundle=../../examples/moving-rect \
  -Pglyph.applicationId=org.example.movingrect -Pglyph.title="Moving Rect" \
  -Pglyph.entry=game.glyph -Pglyph.versionCode=1 -Pglyph.versionName=1.0
```

For a debuggable build, run `./gradlew :app:assembleDebug`. The debug APK is written to `app/build/outputs/apk/debug/app-debug.apk`. Keep the application ID and signing key stable to upgrade existing saves. The activity remains `com.glyph.runtime.GlyphActivity`. With no bundle, the project builds the arcade as before.

| Property | Effect |
| --- | --- |
| `glyph.assetRoot` | APK asset folder for a custom bundle, default `game` |
| `glyph.icon` | PNG launcher icon file |
| `glyph.notices` | Directory copied into `assets/Notices` |
| `glyph.orientation` | Android screen orientation, default `fullSensor` |
| `glyph.backPauses=true` | Route system Back through Escape for games with pause controls |
| `glyph.mediaPreset=wav-vorbis` | Build shared SDL libraries with vendored FreeType, WAV and stb Vorbis |

The asset sync removes files from the prior bundle when switching games. Keep the staged bundle outside the project's generated assets directory.
