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
cmake --build build/ios-sim --config Debug --target glyph_ios
```

The arcade bundles Noto Sans rather than relying on macOS fonts. Safe-area layout, purchases/restoration and physical lifecycle/performance testing remain release work; see [arcade status](../docs/ARCADE_IMPLEMENTATION.md).

## Export a staged game for Apple Silicon Simulator

Use full Xcode, Ninja, CMake and Python 3.10 or later. Stage a self-contained directory with `game.glyph` at its root. The command below builds the stock player with static media libraries, signs the simulator app locally and creates a ZIP. Supply source directories with the vendored FreeType sources present in SDL2_ttf.

```sh
python3 tools/package_ios.py examples/moving-rect "build/Moving Rect.app" \
  --identifier org.example.movingrect --title "Moving Rect" --archive build/rect.zip \
  --sdl2 build/mobile-deps/SDL2-2.32.10 --sdl2_image build/mobile-deps/SDL2_image-2.8.8 \
  --sdl2_ttf /path/to/SDL2_ttf-2.24.0 --sdl2_mixer /path/to/SDL2_mixer-2.8.1
```

Optional `--version`, `--build` and `--icon` set release metadata and the PNG icon. Reuse the identifier when upgrading a game. The exporter keeps its compiler cache in `build/ios-export` and stages the game from scratch each time. This target runs in landscape and requires iOS Simulator 15 or later.
