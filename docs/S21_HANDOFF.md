# S21 handoff to P02

P02 can freeze private baselines using the [profiling guide](BENCHMARKS.md#find-cpu-and-memory-costs), [Dots](../tests/benchmarks/scenarios/dots.bench.glyph), [dense geometry](../tests/benchmarks/scenarios/geometry.bench.glyph) and the [resource example](benchmark-v1.profile.example.json). Use uninstrumented runs for comparisons and separate instrumented runs to explain costs. The schema v1 additions are optional for older results. The legacy `--profile` columns, game language and save format are unchanged. Keep raw captures and private scenarios local. Consumer verification remains independent.

## Source and build identity

Local and tracked main were `0209f2f18363d3b1f7dae61c2dc233c9b130cfbf`. Its only changes after the S20 player were documentation. The stored S20 executable matched its build record. Before implementation Dots recorded 279 ordinary new requests and 180,688 requested bytes per frame. The initial headless medians were 0.204917 ms for Dots and 0.427959 ms for geometry. The alternating measurements below supersede those single runs.

| Ticket | Local commit | Verified behavior |
|---|---|---|
| S21.01 | `fa1c335` | Ordinary allocation and release counters, retained aliases and five storage categories. The shared vector raised live bytes once, retained them through the last alias and returned to zero. Unloading the Dots shell cleared all groups. |
| S21.02 | `ba7360d` | Live SDL inventory, cache access and separate process memory readings. Filter replacement, invalidation, lazy reupload, repeated load, capture, previews, pitch variants and release exercised against owners. |
| S21.03 | `868581f` | One root call, four recursive calls, four equality tests and three subtractions. Summed self nanoseconds, requests and bytes matched the outer call exactly. A failing native unwound through its script caller, and the next root invocation succeeded. The capacity test forced overflow beyond 512 sites. |
| S21.04 | `3a1b538` | F3, console JSON, benchmark JSON and CSV, profiling modes and comparison helper. Added per-owner timing and VM pixel inventory. Console-only presentation and the capture slot matched the unprofiled pixels. The three-frame fixture reported one, zero and three ticks, three presentations and four audio commands. |

All comparison runs used macOS 26.5.2 arm64, CMake 4.0.2, Unix Makefiles, AppleClang 21.0.0.21000101 and `-O3 -DNDEBUG`. The two clean SDL candidate configurations produced identical player bytes. The existing top-level build cache reported AppleClang 17, so fresh build directories supplied all comparison identities.

| Build | Build fingerprint | Executable SHA-256 |
|---|---|---|
| S20 comparison | `ef91a4743e7c4cfb147f345908fa20f060323c9b9f678b8edb5f3c5da07d82c4` | `e27cff340e603c80522a6771bb3fdcc9f1c69868f77c5a4a0865d8ec708f2b08` |
| S21 comparison | `089bd250253a53f32ba914d899bbcf5e079269f6d4ae87abdfb8f9ee78d95631` | `043192c15997259e356f62558cab144555c6f393ef475716501ba222dc8038d0` |
| S21 media required | `309b6403967a7244cd551d3ba83a70fbe38903402368f999fd334a601d39985b` | `043192c15997259e356f62558cab144555c6f393ef475716501ba222dc8038d0` |
| S21 without SDL | `5215db18929a6e3c3765dae9a4cacdf7b06721a854ff27e6f8db520bcc7132a9` | `2758d06822d68e9345ee233cea7292c4c09000d67bbdc68d2b335c4d9b26318a` |

- S20 revision `da8a5a480250164ad9e58837265b8ca3af30c05d`, source fingerprint `2ffe68c83cc8d75c0a190885bcaf165b22f930b8c98f54639edcddf903d6aa7d`.
- S21 revision `3a1b538d7c93eac3ad700e6536a592aa8c47663c`, source fingerprint `5232459d5d4f8b4b9f357d2c4ffa9c2e24a5f3f4fa32464eb575d412fd65e267`.

## Paired timings

Three rounds alternated S20, S21 with profiling off, S21 counters and S21 tracing with counters. Both workloads used headless execution, seed 42, epoch zero, an empty disposable profile, no input events and a simulated 60 Hz clock. Each run recorded 120 warm-ups and 1,200 steady samples. The first warm-up measures the first recorded frame after setup and the initial view check. Startup and teardown were untimed. Neither scene transitions. Separate navigation and reload tests exercised those windows.

Times are milliseconds. First frame, median, p95 and p99 are medians across the three runs, using nearest rank within a run. Worst is the largest sample, spread is the range of run medians and misses total all 3,600 samples over 16.67 ms per row.

| Scene | Mode | First | Median | p95 | p99 | Worst | Spread | Misses |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Dots | S20 | 0.214791 | 0.205416 | 0.209000 | 0.212125 | 0.250959 | 0.000792 | 0 |
| Dots | S21 off | 0.218375 | 0.207125 | 0.210333 | 0.217208 | 0.392833 | 0.000666 | 0 |
| Dots | counters | 0.244375 | 0.226708 | 0.229375 | 0.234917 | 0.384542 | 0.000375 | 0 |
| Dots | trace | 0.514834 | 0.498500 | 0.503917 | 0.512875 | 0.567042 | 0.003208 | 0 |
| Dense | S20 | 0.471958 | 0.427000 | 0.446625 | 0.459333 | 0.546500 | 0.002416 | 0 |
| Dense | S21 off | 0.450292 | 0.432209 | 0.436542 | 0.445458 | 0.538292 | 0.000167 | 0 |
| Dense | counters | 0.524416 | 0.502583 | 0.507125 | 0.523417 | 0.606833 | 0.019917 | 0 |
| Dense | trace | 0.891625 | 0.858291 | 0.865708 | 0.896709 | 1.047583 | 0.019584 | 0 |

Profiling off cost 0.83% more on Dots and 1.22% more on dense geometry than S20. These small increases exceeded the measured spread. The player retains source metadata, dispatch checks, storage guards and an ordinary allocation hook even with counting disabled. Against S21 off, counters added 9.45% and 16.28% respectively. Tracing with counters added 140.68% and 98.58%. These shared-host results measure instrumentation cost. They establish no optimization, eviction budget or energy benefit.

All 24 summaries validated against the draft 2020-12 schema and agreed within each workload on final state, viewport, tick boundaries, command counts and audio. Dots at 360 × 640 ran from tick 1 to 1,321, ended measurement at x = 241 and returned to the initial view at tick 1,441. Dense at 320 × 180 reached state 1,320 with the original static view. Totals were 159,720 and 677,160 commands respectively. A separate local replay linked each build's runtime and SDL objects and hashed all 1,320 software-rendered ARGB8888 frames in order. Both revisions produced the same SHA-256 for each stream.

| Scene | Pixel stream SHA-256 | Serialized measurement state SHA-256 |
|---|---|---|
| Dots | `42ad07c9f61eeb6755e8ad069b6e14a2e558f489c3f57620fe6ad135fbaf6484` | `e120995dd5ae56c7b01fe6b21f4b5f675b70050261bb444733f3cc22f07c26b6` |
| Dense | `44fdfe193fea779a6357e9869eb2568d7bb57ac174c46572527e5c4e4dc88be9` | `5f0fbfc126a9876e177921aeb69a9705447e5b4f29fc96631ab4ac6d31c62717` |

## Memory and attribution

Both [the independent counter](../tests/benchmarks/Allocations.cpp) and [the new test](../tests/benchmarks/Profiler.cpp) measured 279 ordinary requests and 180,752 bytes per Dots frame over 120 frames after 120 warm-ups. Function source metadata added 64 bytes across the two anonymous functions created per update compared with S20. The scenario runner reported one extra 32-byte request per frame. Constructing the same StepHooks callbacks in isolation reproduced that allocation on this libc++ build.

| Scenario counters | Requests per sample | Requested bytes per sample | Logical slots | Command capacity bytes | Final live bytes | Peak live bytes |
|---|---:|---:|---:|---:|---:|---:|
| Dots | 280 | 180,784 | 1,326 | 45,056 | 287,270 | 417,974 |
| Dense | 1,050 | 1,016,392 | 4,100 | 360,448 | 501,774 | 1,309,406 |

These separate counter runs used relative scene paths. Live and peak totals include setup and can vary with path lengths. Only successful ordinary new requests on the calling thread are tracked. Keys, report rows, direct C allocations, other allocators, over-aligned storage and driver memory are outside that count. See [coverage and scope](BENCHMARKS.md#read-the-result). Every trace's self times summed exactly to update and view root times. The final Dots trace counted 158,400 calls to `dot` and 73,497,600 self bytes requested inside `rect`. Dense made 675,840 calls to `rect` with 313,589,760 self bytes requested across all windows.

The resource fixture recorded 24 decoded sprite bytes, 24 estimated base texture bytes, 24 estimated filter bytes, a 230,400-byte capture target and 48,000 PCM bytes. The filter slot reported one hit, two misses and one eviction. A separate preserve-state reload started fresh owners and retained four inventory rows. The benchmark initially decoded just eight PCM bytes because the silent backend had no sample rate. The fix and regression test set the queued decode format explicitly. Further tests covered five previews, renderer resets, PNG source release, a six-byte RGB sample map across failed reload and a live mixer pitch variant.

## History bounds

The paced Dots run completed 108,000 frames in 1,800.004 seconds. All 30 one-minute checks reported 120 intervals, 17 function sites, zero overflow and 92,074 live bytes. The local soak executable used the S21.03 runtime with the S21.04 frame ring and soak harness in progress, SHA-256 `4aa5ca0b69b9cd9d7f00e7ca15777e54d32f49bce40f6070c3bf4a8c86f7c248`. The harness's live-byte print argument was subsequently corrected to match the size format. The exit check compares integer counters directly.

A second run linked the final S21.04 runtime and removed only the sleep from the test driver. All 30 checkpoints over 108,000 frames again had 120 intervals, 17 sites and zero overflow. Live bytes remained at 92,114 throughout. The two builds have different fixed storage. Neither grew its history. The tests exercise the profiler in a headless fixed-step loop. The separate S20 CSV recording buffer grows with the requested recording up to its existing one-million-row limit.

## Verification and reproduction

Both `python3 tools/desktop.py test` and the fresh media-required Release build passed 23 of 23 tests. Inventory inspection found the original 21 tests plus `glyph_profiler_tests` and `glyph_diagnostics`. Only the visual snapshot test loaded pinned SDL 2.32.10. Goldens were unchanged. The separate build without SDL passed the benchmark, diagnostics, allocation and profiler tests.

Emscripten 4.0.23 with Wasm exceptions produced build fingerprint `5373a593c2225247dcd03f456d844a9a4bcbb4525e7762f332d3d11fdc366cf7` and Wasm SHA-256 `7fe56986e53ee5ab0172876c36773305d153ff38b9cb9154c53132491037fd90`. The stock web smoke tests passed in Chromium, Firefox and WebKit. Each also reported 18,481,152 bytes of heap capacity and null RSS and footprint across ten dense console frames. To repeat, add `:diagnostics :console` to the dense game declaration in a disposable copy, direct the Emscripten module's `printErr` to a JSON line collector, start the game and call `glyph_profiler` with 1 as described in [Usage](../USAGE.md#profiling-frames).

The shared runtime and ten SDL adapter translation units compiled for the iOS 26.5 simulator with SDL 2.32.10 and SDL_image 2.8.8, and for Android arm64 API 26 with NDK 28.2.13676358 and SDL 2.32.10. These checks cover compilation only. Mobile runtime behavior, physical devices, Windows, Linux, GPU memory and GPU execution timing remain unverified.

Use clean source revisions and new output directories. On macOS the first command provisions the snapshot library. Use a matching S20 binary and build record in `build/s21-base` or change the baseline path below. The helper verifies the binary hash and configuration. See the [S20 handoff](S20_HANDOFF.md#reproduction) for the original build.

```sh
python3 tools/desktop.py test
cmake -S . -B build/s21-release -DCMAKE_BUILD_TYPE=Release -DGLYPH_REQUIRE_MEDIA=ON \
  -DGLYPH_SNAPSHOT_SDL_DIR="$PWD/build/snapshot-runtime/SDL2-2.32.10"
cmake --build build/s21-release --parallel 4
ctest --test-dir build/s21-release -N
ctest --test-dir build/s21-release -C Release --output-on-failure
ctest --test-dir build/s21-release -R 'profiler_tests|allocation_tests' -V
SDL_VIDEODRIVER=dummy python3 tests/benchmark.py build/s21-release/glyph --sdl
python3 tests/benchmarks/Diagnostics.py build/s21-release/glyph --sdl
build/s21-release/glyph_profiler_tests tests/benchmarks/dots/game.glyph --soak

for scene in dots geometry; do
  python3 tools/compare_benchmark.py --profile-modes --baseline build/s21-base/glyph \
    "tests/benchmarks/scenarios/$scene.bench.glyph"
done

cmake -S . -B build/s21-nosdl -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL2=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_image=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_mixer=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_ttf=ON
cmake --build build/s21-nosdl --parallel 4 --target glyph glyph_profiler_tests glyph_allocation_tests
ctest --test-dir build/s21-nosdl -R 'benchmark|diagnostics|allocation|profiler' --output-on-failure

bash tools/build-web.sh
python3 tests/web/smoke.py build/web/player chromium firefox webkit
```
