# Glyph iOS simulator target

The CMake iOS target builds a bundled app named `glyph_ios` and packages
`examples/arcade` under `Resources/examples/arcade`. The app entrypoint launches
`examples/arcade/index.glyph`.

Install the SDL2 iOS framework bundles before configuring:

```sh
mkdir -p ios/Frameworks
cp -R /path/to/SDL2.xcframework ios/Frameworks/
cp -R /path/to/SDL2_image.xcframework ios/Frameworks/
cp -R /path/to/SDL2_ttf.xcframework ios/Frameworks/
cp -R /path/to/SDL2_mixer.xcframework ios/Frameworks/
```

Framework bundles can also live elsewhere if CMake is configured with
`-DGLYPH_IOS_SDL2_ROOT=/path/to/sdl2/root` and
`-DGLYPH_IOS_SDL2_IMAGE_ROOT=/path/to/sdl2-image/root`, with equivalent
`GLYPH_IOS_SDL2_TTF_ROOT` and `GLYPH_IOS_SDL2_MIXER_ROOT` settings.

Configure and build with full Xcode selected:

```sh
sudo xcode-select -s /Applications/Xcode.app/Contents/Developer
cmake -S . -B build/ios-sim -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator -DGLYPH_REQUIRE_MEDIA=ON
cmake --build build/ios-sim --config Release --target glyph_ios
```

The arcade bundles Noto Sans rather than relying on macOS fonts. Safe-area layout, purchases/restoration and physical lifecycle/performance testing remain release work; see [arcade status](../docs/ARCADE_IMPLEMENTATION.md).

## Export a staged game for Apple Silicon Simulator

Use full Xcode, Ninja, CMake, curl and Python 3.12 or later. Stage a self-contained directory with `game.glyph` at its root. The command below builds the stock player with static media libraries, signs the simulator app locally and creates a ZIP. Missing source arguments default to verified SDL release archives, including vendored FreeType.

```sh
python3 tools/package_ios.py examples/moving-rect "build/Moving Rect.app" \
  --identifier org.example.movingrect --title "Moving Rect" --archive build/rect.zip
```

Optional `--version`, `--build` and `--icon` set release metadata and the PNG icon. Reuse the identifier when upgrading a game. The exporter keeps its compiler cache in `build/ios-export` and stages the game from scratch each time. This target runs in landscape and requires iOS Simulator 15 or later.


Run `python3 tools/mobile_deps.py` to prepare all SDL inputs ahead of time. Add `--offline` to check cache availability. Explicit `--sdl2`, `--sdl2_image`, `--sdl2_ttf` and `--sdl2_mixer` source paths override individual pins. Use `--sdl-notices DIRECTORY` to collect the stock media notices, including vendored FreeType and stb Vorbis.

## Offline reinstall check

Run `python3 tests/ios_bundle.py` to build a two-visit counter and verify that the second launch reads the first save. To exercise a game that writes progress on each startup, run `python3 tools/check_ios.py build/game.zip build/new-results`. Use a new output directory. Optional `--seed PATH` copies a test profile into the fresh app container before launch.

This requires an installed runtime supporting iPhone 16. The check creates and deletes its own simulator. It extracts the signed ZIP, verifies the signature, installs twice, checks the save before relaunch and compares primary and backup after each run. The results directory contains screenshots and profile copies. Compare game-specific progress in those files. Two test libraries loaded by simctl deny and probe IPv4 and IPv6 TCP and UDP sockets in the game process only. Neither library is packaged. System services and physical-device airplane mode are outside this check.

For staged games, `tools/package_ios.py --orientation auto` allows portrait
and both landscape directions. SDL chooses the initial orientation from the
game window aspect ratio. Use `--orientation portrait` or `--orientation landscape`
to restrict the app. The bundled arcade CMake sample remains landscape.
