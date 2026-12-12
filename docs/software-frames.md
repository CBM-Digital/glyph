# SDL software frame benchmark

Use [the game setting](../USAGE.md) for scenes with a logical pixel grid and substantial sprite overlap. The SDL session reuses one ARGB8888 render target across window resizes (about 900 KiB at 640 × 360). Each frame still runs the draw commands, including lighting, unlit controls and any session overlays. The final copy replaces destination pixels without blending the frame a second time. No scene contents are cached between frames.

## Reproduce

Run from Glyph on a desktop with SDL media libraries and a working window system. Leave the video driver unset for timings. The benchmark opens visible software windows up to 2560 × 1440 and verifies their output sizes.

```sh
cmake -S . -B build/logical -DCMAKE_BUILD_TYPE=Release -DGLYPH_REQUIRE_MEDIA=ON
cmake --build build/logical --target glyph_platform_tests
build/logical/glyph_platform_tests --benchmark-frames
build/logical/glyph_platform_tests --benchmark-frames logical
ctest --test-dir build/logical -R glyph_software_frame_tests --output-on-failure
# Additional accelerated check on macOS
build/logical/glyph_platform_tests --frames metal
```

The first invocation uses direct drawing. Commit `07d4567` adds the same baseline harness to stock `37792b7` without changing production code. The second invocation requests logical drawing and checks that it is active at 2× and 4×.

The fixture generates a 32 × 32 tile with transparent, translucent and opaque texels. It draws 920 tiles on a 16-pixel grid, 64 additional sprites, an ambient tint, 12 pixel-aligned lights, a white button and an untinted sprite. Moving runs advance the 64 sprites by three pixels per frame. Stationary runs redraw the same commands.

For each case, discard 20 warm-up frames and measure 120 frames with a steady clock from drawing through return from `SDL_RenderPresent`. The timer excludes event polling, motion updates, game logic and readback. It measures the CPU time elapsed including presentation waits, without requesting vsync or measuring physical scanout. Median averages samples 60 and 61 in sorted order. The 95th percentile is sample 114.

## Local results

Apple M1, macOS, Release, Cocoa, SDL2 compatibility library 2.32.74. Values are median / p95 milliseconds. Both passes used a stock renderer binary built before the production edits.

| Scale | Scene | Stock 1 | Logical 1 | Stock 2 | Logical 2 |
|---|---|---:|---:|---:|---:|
| 1x | stationary | 8.97 / 15.00 | 10.91 / 13.57 | 9.22 / 11.36 | 11.17 / 14.60 |
| 1x | moving | 7.68 / 11.18 | 7.65 / 8.85 | 7.01 / 8.99 | 7.37 / 7.86 |
| 2x | stationary | 34.19 / 42.90 | 8.87 / 9.38 | 29.83 / 36.34 | 9.18 / 12.92 |
| 2x | moving | 28.06 / 36.22 | 9.48 / 10.91 | 27.60 / 27.96 | 9.14 / 10.56 |
| 4x | stationary | 103.80 / 106.70 | 10.83 / 11.15 | 103.76 / 116.57 | 14.25 / 25.54 |
| 4x | moving | 103.92 / 164.87 | 12.15 / 25.46 | 103.72 / 104.17 | 10.80 / 11.10 |

At 4× the moving median fell from about 104 ms to 11–12 ms. At 1× both runs used direct drawing and the stationary median increased by about 2 ms. The cause of the 1× difference was not isolated. These results cover one machine and one dense synthetic workload. Sparse scenes may gain little because the final copy still scales with output area.

## Pixel and compatibility checks

At frames 0 and 17, all logical 2× and 4× pixels matched nearest-neighbour expansion of the 1× capture exactly. Compared with direct drawing at output size, 832 and 768 pixels respectively differed at 2×, and 3,328 and 3,072 at 4×. The largest channel difference was one level, consistent with blend rounding. This is under 0.1% of pixels in each comparison. Other scenes can differ more when they depend on subpixel placement or high-resolution detail.

The regression test also resizes one window through 1351 × 731, 957 × 827 and 480 × 270. It checks sampling, clear-coloured and black margins, pointer conversion, target reuse and recreation, direct drawing without a clear, and recovery from a failed target bind. The Metal run compares both settings pixel for pixel. Mac visit BMP captures were checked at integer and odd sizes.

On macOS, use `python3 tools/desktop.py test` for the full suite. Glyph selects native SDL2 for golden snapshots only. With the SDL compatibility layer forced for every test, the stock and changed builds both produce the same differing `demo_initial` snapshot. Forcing native SDL2 globally also reproduces stock failures in the Mac bundle and fractional letterbox tests.
