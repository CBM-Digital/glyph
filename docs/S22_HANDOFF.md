# S22 handoff to P03

Use the [grid line contract](../USAGE.md#grid-lines) and [runnable scene](../examples/grid-lines/game.glyph) on a stock player reporting `gridLines: true`. Put `{"api":1,"common":["gridLines"]}` in needs.json and run `python3 tools/doctor.py desktop --ensure --requirements needs.json` or substitute web. Compare private pixels independently before switching any stroke. Keep the old implementation for half-open row sampling and its offset highlights. No consumer changes or golden updates were made.

## Scope and evidence

- S22.01 (`c92ab11`) began from local and tracked main `716ac3d298b978caa89f2d11ecb1fcfce509905c` after the [S21 handoff](S21_HANDOFF.md). The S21 headless rectangle control produced 2,049 commands and 4,252 ordinary allocation requests on frame two. The [rational oracle](../tests/grid_lines.py) distinguishes five inclusive samples from two row samples for a 4 by 2 stroke. Removing the grid option from the dense line scene failed software comparison at (2, 0). A helper that emits rectangles preserves these pixels at the cost measured below.
- S22.02 (`879e51b`) adds one optional field and leaves ordinary drawing on the existing path. The opt-in compiler test failed before implementation. Invalid fields, nonfinite spacing and excessive work fail during compilation. Integer interpolation visits at most 65,536 anchors. Clipping happens before converting screen coordinates to integers. Scratch space is 256 SDL rectangles (4 KiB on this host) per active draw, reused across flushes. Command slots grew from 352 to 360 bytes even for ordinary commands.
- S22.03 (`0a97b31`) passed all 24 configured media Release tests with only visual snapshots using pinned SDL 2.32.10, all 17 no-SDL tests and three doctor tests. Desktop and web advertise the feature. The no-SDL player omits it. The example returned state 2 and 33 commands after two ticks.
- All three scenes matched every RGB pixel on native SDL software and accelerated Metal, including direct drawing, capture-slot readback, resizing from 320×180 to 640×360 and back, and synthetic target and device resets. Chromium 145.0.7632.6 WebGL with SwiftShader matched the same oracle at both sizes and on return. Coverage includes octants and reversal, clipping, the sample limit, batch overflow, shared endpoints, half ties, a rotated wide stroke, zoom and tint. The row fixture deliberately uses rectangles. No physical phone, other OS, other browser, arbitrary fractional display scale or hardware WebGL claim.

## Paired measurements

Apple Silicon macOS 26.5.2, CMake 4.0.2, AppleClang 21.0.0.21000101, Unix Makefiles Release with -O3 -DNDEBUG. Same SDL dummy software player, 320×180, disposable empty profiles, no inputs, seed 42, epoch 0. Both forms draw 32 strokes of 64 samples, each advancing 63 horizontally and 17 vertically. Both end at state and tick 1320, with 1,320 presentations and unchanged views. No transition frames. First frame shown separately. Steady timings in milliseconds exclude 120 warm-up frames and cover 1,200 samples per run. CPU sums update, view, compile and draw per frame before taking the median. Frame timings include presentation. No run exceeded 16.67 ms.

| Run | First | Median CPU | Median frame | p95 | p99 | Worst |
|---|---:|---:|---:|---:|---:|---:|
| Rectangles 1 | 2.5421 | 2.09292 | 2.246917 | 2.27400 | 2.33067 | 2.65604 |
| Lines 1 | 0.1619 | 0.06100 | 0.082708 | 0.08308 | 0.08750 | 0.11013 |
| Rectangles 2 | 2.5531 | 2.09204 | 2.246542 | 2.27300 | 2.30996 | 2.49150 |
| Lines 2 | 0.1322 | 0.06083 | 0.082667 | 0.08308 | 0.08767 | 0.12313 |
| Rectangles 3 | 2.5530 | 2.09008 | 2.244000 | 2.26483 | 2.29758 | 2.46108 |
| Lines 3 | 0.1413 | 0.06100 | 0.082750 | 0.08321 | 0.08788 | 0.10950 |

Frame median ranges were 2.244000–2.246917 and 0.082667–0.082750 ms. The gain exceeded that spread in every pair. Shared-host timings are diagnostic. Separate allocation runs gave constant steady costs.

| Per frame | Rectangles | Grid lines |
|---|---:|---:|
| Compiler commands including clear | 2,049 | 33 |
| SDL fill calls excluding clear | 2,048 | 32 |
| Rectangles passed to SDL | 2,048 | 576 |
| Ordinary C++ allocation requests | 4,253 | 87 |
| Requested bytes | 4,136,024 | 67,160 |
| Live tracked bytes | 1,608,682 | 235,110 |
| Command capacity bytes | 1,474,560 | 23,040 |

SDL counts follow from the submission loop. Each visible stroke has 18 contiguous row spans and fits in one RenderFillRects call. These counts exclude driver internals. Commands fell 98.4%, requests 98.0% and requested bytes 98.4%. Replacing the two endpoint offsets in a disposable copy with (0, 0), (63, 0) and (319, 0) kept all 1,200 steady frames at 87 requests and 67,160 bytes for each length. This measures Glyph ordinary new traffic, excluding SDL malloc and GPU memory.

## Build identity and reproduction

Clean revision `0a97b319e1bf07ec02c8e17a5c0f14faf0ac2aac`, source fingerprint `79ccb068fdc0b4bfe3b850a315ee7d8ba798928097847062e779e856185f90e3`. Web used Emscripten 4.0.23 with Wasm exceptions.

| Release | Build fingerprint | Executable or Wasm SHA-256 |
|---|---|---|
| Media | `2f0a571be9ef2ac0ce77922cc3762f99d76ab9ec8157aca7543139c8e1fe78ae` | `138df3c9357ae5b25e77c904d19f45d1eb7cdee62265b5019d58bc5f032d2d4f` |
| No SDL | `f13b2c684da8096bc76a67b149e315d75a487cb83fd1edf45916b11d988487e4` | `1674126a92567441b2e1cad4aff7c902e5ee0cd8b972f2bfb08219ec83490ae9` |
| Web | `8da315370dc8ace19d61bf915799f329b9f0f37ea9a0907a3e8354764365edae` | `82615374fad7e51758753008e9bc448b2c40ee12c4f57a76a2c9309f84924e2f` |

Use the pinned library prepared by `python3 tools/desktop.py test` on Mac. Run the browser test with Playwright, Chromium and Pillow installed.

```sh
cmake -S . -B build/s22 -DCMAKE_BUILD_TYPE=Release -DGLYPH_REQUIRE_MEDIA=ON \
  -DGLYPH_SNAPSHOT_SDL_DIR="$PWD/build/snapshot-runtime/SDL2-2.32.10"
cmake -S . -B build/s22-nosdl -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL2=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_image=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_mixer=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_ttf=ON
for dir in build/s22 build/s22-nosdl; do
  cmake --build "$dir" --parallel 6
  ctest --test-dir "$dir" -N
  ctest --test-dir "$dir" -C Release --output-on-failure
done
python3 tests/platform/test_doctor.py
python3 tests/grid_lines.py build/s22/glyph_platform_tests metal
bash tools/build-web.sh
python3 tests/web/grid.py build/web/player
out=$(mktemp -d)
for run in 1 2 3 alloc; do
  for kind in rects lines; do
    set --
    if [ "$run" = alloc ]; then set -- --allocations; fi
    SDL_VIDEODRIVER=dummy build/s22/glyph benchmark \
      "tests/benchmarks/scenarios/grid-$kind.bench.glyph" --sdl "$@" \
      --csv "$out/$run-$kind.csv" --json "$out/$run-$kind.json"
  done
done
```
