# Arcade snapshot tests

`glyph_visual_snapshot_tests` loads the real `examples/arcade` games, drives timed input
steps, renders through SDL's software renderer at each game's logical resolution, and
compares PNG screenshots under `tests/integration/snapshots/arcade`.

When SDL_ttf is available, the harness uses the same TrueType text path as the desktop
runtime so text stays representative of player-facing builds. Without SDL_ttf it falls
back to the built-in bitmap text renderer.

Run the comparison:

```bash
ctest --test-dir build -R glyph_visual_snapshot_tests --output-on-failure
```

Update snapshots after an intentional visual change:

```bash
GLYPH_UPDATE_SNAPSHOTS=1 build/glyph_visual_snapshot_tests
```

When a snapshot differs, the test writes the actual PNG frame to `snapshot_failures/`.
Add or edit scenarios in `tests/integration/PixelSnapshotTests.cpp` by appending an
`InputStep` with a name, elapsed seconds, pressed/released buttons, axis values, or
pointer state.

### Linux x86-64 CI renderer setup

On Ubuntu 24.04 with the SDL2 development packages, Ninja and CMake installed,
run the following from the repository root to use the same pixel checks as CI.

```sh
python3 tools/linux_test_media.py
cmake -S . -B build -DGLYPH_REQUIRE_MEDIA=ON -DGLYPH_LINUX_TEST_MEDIA="$PWD/build/test-media"
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

Only two CTest processes load the reference libraries. The adapter test uses
sdl2-compat over SDL3 to match the Mac fractional viewport behavior. The arcade
snapshot test uses classic SDL2 with scalar blending and FreeType 2.15 for
consistent text hinting. System SDL2 can round fractional viewports differently
and x86 MMX blending can change individual channels by one or two levels.
The player and other tests retain system libraries.
