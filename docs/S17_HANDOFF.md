# S17 · Command lifetime and browser teardown

Local branch `codex/s17` started at main `68163812fc0f1e63d8d98d29095bd64ef52062ea`.
S17.01 landed in `d0a8f53`, S17.02 in `517c2bd`, S17.03 in `40c2c2f`.
Fixture and portability checks followed in `a9a7e07`.

## Adoption and reproduction

Use a Release desktop player and Python 3. On macOS the desktop test command scopes SDL 2.32.10 to snapshots. Run the same fixture commands against a separate build of the base revision to reproduce the growth. On macOS prefix each player command with `/usr/bin/time -l` for peak RSS.

```sh
python3 tools/desktop.py test
ctest --test-dir build -N
ctest --test-dir build -R glyph_headless_audio --output-on-failure
for game in silent noisy; do
  GLYPH_AUDIO_STATS=1 build/glyph --profile tests/benchmarks/audio/$game.glyph --frames 500000 >/dev/null
done
GLYPH_AUDIO_STATS=1 build/glyph --run tests/benchmarks/audio/noisy.glyph --frames 1000000 >/dev/null
build/glyph --run tests/benchmarks/audio/mixed.glyph --frames 2 | cmp - tests/benchmarks/audio/mixed.txt
```

Setting `GLYPH_AUDIO_STATS` adds total commands and peak pending commands to stderr for these two headless modes. Leave it unset for normal output. CSV and transcript formats are unchanged. The profiler drains after load, each fixed step before navigation, scene activation and view evaluation. Script loading still discards compile-time audio. SDL playback and the script test runner retain their existing delivery paths.

The run transcript uses an anonymous temporary file on the first nonempty batch. Allow disk space proportional to command count (20 MB for one million on this build). RAM scales with the largest batch. A failed spool or interrupted output exits unsuccessfully. Consumers should check the exit code.

Rebuild and deploy the web player files together. Embedders using `glyph_start` directly receive context-loss monitoring automatically. Keep calling `installLifecycle` after successful start if using stock focus, PNG and audio handlers. Replacement retires the old session even if loading the new game fails. Loss still reports an error and stops the session. Context restoration remains separate.

```sh
tools/build-web.sh
# With Playwright, its browsers and Pillow installed as in .github/workflows/web.yml
python3 tests/web/lifecycle.py build/web/player
python3 tests/web/png_export.py build/web/player
python3 tests/web/smoke.py build/web/player chromium firefox webkit chrome-mobile
```

## Verification

All 19 configured Release CTests passed, including unchanged snapshots, software frames, platform, runner, parity and CLI checks. The two 500,000-step profiles produced 0 and 500,000 audio commands with peaks 0 and 1. Both emitted a second clear only at counter 500,000. Two push/pop cycles delivered six commands including child views. The mixed transcript matched the base bytes. Both million-step counters reached the expected state and the noisy transcript contained exactly one million ordered stops. POSIX tests forced a file size limit and a closed stdout pipe.

The base left one context-loss listener after the first quit. Chromium returned to baseline on 100 quits alternating stock and direct starts on one canvas. Replacement and failed startup also cleaned up. A simulated loss reached only the active module once. Restart cleared the flag and exercised focus, PNG event interception and audio unlock. PNG export and smoke checks passed in their respective runners, including Chromium, Firefox, WebKit and Chrome iPhone 13 and Pixel 7 emulation for smoke. Physical phones, native mobile, Linux, Windows, alternate Wasm exception mode and real GPU loss were unverified.

## Measurements and build identity

Three alternating base and candidate passes used the same deterministic 64×64 games, fixed dt, empty input, no RNG, saves or renderer. Peak RSS from macOS `/usr/bin/time -l` in decimal MB follows, with median and range. The candidate adds about 0.43 MB on the silent control. Its noisy profile stays within the silent footprint.

| Workload | Base | S17 |
|---|---|---|
| Silent profile, 500k | 14.04 (14.02–14.06) | 14.47 (14.47–14.52) |
| Noisy profile, 500k | 34.39 (34.37–34.70) | 14.50 (14.42–14.52) |
| Noisy run, 1M | 54.98 (54.97–55.00) | 14.29 (14.25–14.40) |

For a timing diagnostic repeat the two profile commands with 1,320 frames and capture CSV. Sum update, view and compile per row. The table shows microseconds, median of three runs for each percentile, range of run medians and overall worst after 120 warm-up frames. First-frame values are separate. No sample exceeded 16.67 ms. These counters exclude output, spool and presentation costs. Navigation was tested separately for correctness. No speed claim.

| Profile | First median | Median (range) | p95 | p99 | Worst |
|---|---:|---:|---:|---:|---:|
| Base silent | 11.500 | 0.791 (0.750–0.791) | 0.833 | 0.834 | 1.166 |
| S17 silent | 9.916 | 0.792 (0.792–0.792) | 0.834 | 0.876 | 7.293 |
| Base noisy | 10.916 | 0.792 (0.792–0.833) | 0.875 | 0.958 | 23.459 |
| S17 noisy | 10.375 | 0.833 (0.833–0.833) | 0.875 | 0.917 | 17.208 |

Glyph 1.0.0-dev Release, native arm64 Darwin 25.5.0 Apple clang 21.0.0 (clang-2100.1.1.101), `-O3 -DNDEBUG`, media enabled. Web Release used Emscripten 4.0.23 with native Wasm exceptions. Candidate source and final build revision were `40c2c2f276226075cec7df69623a041c4105e5d6`. The initial browser smoke run used identical JS and Wasm bytes with pre-commit capabilities revision `517c2bd69fd5b97bb128dbccac1614d51a38b89a`. SHA-256 values follow.

```text
1e0fadeab4c76aa6eafdf843c5ff8f39a061ae33b008964b94a838214f5aaa97  base glyph
5e6e09db56284512a4dfc8c534da3a7176f8820940cfb81cd25984ec64f915c0  S17 glyph
823218a63f0bcee954db042e0722219af44996c1cf3a56dac2cf04685c757041  glyph.js
e58f303895a8d8d6b57067ed63c95818b1fb7d9548ad59f35dcae10f0f4337c2  glyph.wasm
```
