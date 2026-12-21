# Interpreter comparison

Dots filters 180 values through a predicate passed to a function, maps 120 survivors and calls an indirect drawing function for each. The harness checks the draw count and the first moving rectangle every frame. It drives one fixed 1/60 s update and one view per iteration without sleeping. Timings include view compilation and exclude loading, display, input polling, audio and draw list destruction. Compare the sum to a 16.67 ms frame budget with room left for those costs.

## Native profiling and allocation checks

With a static Release desktop build in `build`, run

```sh
build/glyph --profile tests/benchmarks/dots/game.glyph --frames 600 > dots.csv
build/glyph_allocation_tests tests/benchmarks/dots/game.glyph
build/glyph_platform_tests --benchmark-text
```

See [Profiling frames](../../USAGE.md#profiling-frames) for the CSV fields and live panel. The separate allocation executable counts ordinary C++ `operator new` requests and bytes on the simulation thread across 120 frames after 120 warm-ups. It also checks the command count. The totals exclude SDL, direct C allocation and over-aligned allocation. Live heap size is measured separately. The Release test uses generous ceilings to catch structural regressions across standard libraries. It has no wall-time threshold.

For an independent check, run `build/glyph_profiler_tests tests/benchmarks/dots/game.glyph` and compare the Dots line with `glyph_allocation_tests`. Add `--soak` to the profiler test to exercise 108,000 paced frames with counters and function tracing. It checks live bytes, the interval ring and function table once per minute for 30 minutes. Use the [scenario guide](../../docs/BENCHMARKS.md#find-cpu-and-memory-costs) for desktop reports and the [S21 handoff](../../docs/S21_HANDOFF.md) for allocator coverage and instrumentation overhead.

The text benchmark requires SDL_ttf. It draws the same label 4,000 times on an SDL software renderer in each condition. The cold loop clears the texture cache before every draw and includes eviction cost. Both loops reuse the open font. The normal platform test also checks pixel equality, movement, cache keys, eviction and reset.

## Web

Activate Emscripten 4.0.23 and the Python environment used by [the browser tests](../web/smoke.py). Use CMake 3.20+ and Ninja. From the repository root run

```sh
bash tests/benchmarks/build-web.sh
python3 tests/benchmarks/web.py build/interpreter chromium firefox webkit
python3 tests/web/smoke.py build/interpreter/wasm-exceptions/player chromium firefox webkit
```

The build script sets `GLYPH_WEB_WASM_EXCEPTIONS` off and on in separate build directories and builds Release players and separate timing modules linked to the same interpreter libraries. It leaves the stock player and build/web alone. Each browser runs the pair in forward and reverse order with a fresh page per run. Each run discards 120 warm-up frames and records five 120-frame batch means. Reported medians for update, view and their sum are computed independently. Browser timer resolution, power settings and concurrent jobs can affect results. Use the same host and browser version for paired comparisons.

The runner also toggles the profiler in a running player and checks malformed source, excessive range size, recursion and undefined symbols in update and view. It checks the start result and the diagnostic received by the JavaScript error callback. A browser without support for the emitted Wasm exception instructions may reject the module before this callback exists. Check target devices before shipping.

## Android

Follow the [Android prerequisites](../../platform/android/README.md). To isolate Gradle outputs from a concurrent build, run these commands inside a clean copy of the repository. Set ANDROID_SERIAL to a dedicated arm64 emulator and ANDROID_HOME to its SDK. Use the NDK host directory for your machine.

```sh
export PATH="$ANDROID_HOME/platform-tools:$PATH"
mkdir -p build/dots
for variant in debug optimized; do
    flags=()
    if [ "$variant" = debug ]; then flags+=(--debug); fi
    python3 tools/package_android.py tests/benchmarks/dots "build/dots/$variant.apk" \
        --identifier org.example.glyphdots --title Dots --notices build/dots/notices "${flags[@]}"
    adb install -r "build/dots/$variant.apk"
    adb shell am start -W -n org.example.glyphdots/com.glyph.runtime.GlyphActivity
    sleep 6
    adb shell dumpsys meminfo org.example.glyphdots
    adb shell am force-stop org.example.glyphdots
    unzip -jo "build/dots/$variant.apk" 'lib/arm64-v8a/libglyph_script.so' \
        'lib/arm64-v8a/libc++_shared.so' assets/game/game.glyph -d "build/dots/$variant"
done
ndk="$ANDROID_HOME/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64"
"$ndk/bin/aarch64-linux-android23-clang++" -std=c++20 -O3 -DNDEBUG -Isrc \
    tests/benchmarks/interpreter.cpp -Lbuild/dots/optimized -lglyph_script -o build/dots/bench
adb push build/dots/bench build/dots/debug build/dots/optimized /data/local/tmp/
for variant in debug optimized optimized debug; do
    adb shell "cd /data/local/tmp/$variant && LD_LIBRARY_PATH=. ../bench"
done
```

Each line gives update and view milliseconds per frame. The same driver loads the actual packaged interpreter and C++ runtime for each variant. Keep the two library directories separate. Check the VM and SDL host flags in platform/android/app/.cxx/{Debug,Release}/*/arm64-v8a/compile_commands.json.

## Local sample on Apple M1

The engine at `1898f83` and harness at `17a57a5` produced these median milliseconds per simulated frame. Android used the packaged arm64 libraries on an API 35 emulator. Playwright used Emscripten 4.0.23 Release with `-O3 -DNDEBUG` in both builds. Browser timings were collected after shutting down the emulator.

| Target | Debug or `-fexceptions` | Optimized or `-fwasm-exceptions` |
| --- | ---: | ---: |
| Android | 44.54 | 5.49 |
| Chromium 145.0.7632.6 | 3.36 | 1.13 |
| WebKit 26.0 | 1.72 | 1.00 |
| Firefox 146.0.1 | 10.43 | 7.93 |

Other work on the host affected absolute timings. Android batch means ranged from 24.23 to 77.52 ms in debug and 3.73 to 9.41 ms optimized. A separate Firefox run overlapping compilation and emulator activity reversed the order (56.25 vs 60.36 ms). Repeat on target hardware before estimating any frame rate gain.

Both APKs launched and rendered Dots. The optimized APK was 1,780,674 bytes versus 2,443,979 debug. Both contained the same script and 12 notices, seven arm64 libraries and the same local debug certificate. Only debug had the debuggable flag. The native-EH player saved 103,418 bytes across JS and Wasm (11,885 bytes when gzipped separately at level 9). All three engines passed the native-EH arcade smoke test and reported identical parse, update and view errors in both modes. Older browsers and embedded WebViews were untested. The stock web build now uses native EH. Run `tools/build-web.sh --no-wasm-exceptions` for the compatibility build.

## Phase 2 comparison on Apple M1

The same host ran the Phase 1 baseline (`d1215c0`) and Phase 2 runtime (`cf2dd62`) in alternating order. Native Dots numbers are medians of 15 batch means per build. Chromium 145 used the Web procedure above with both revisions in the same forward and reverse sequence. These measurements cover update plus view and compilation.

| Dots, ms/frame | Phase 1 | Phase 2 |
| --- | ---: | ---: |
| macOS Release | 0.2497 | 0.2066 |
| Chromium compatibility exceptions | 1.7246 | 1.4066 |
| Chromium native Wasm exceptions | 0.3171 | 0.2413 |

The compatibility slowdown was concentrated in per-expression evaluation bookkeeping. In diagnostic builds of Phase 1, omitting the script call-depth guard alone gave 1.7192 ms. Bypassing the expression guard and its depth bookkeeping gave 1.4738 ms. Those experiments weakened limits and were discarded. Moving exceptional depth restoration to the public VM boundaries while retaining all limits (`2615766`) gave 1.6200 ms. Reusing callback arguments and compiling flat render fields accounted for further gains. Keep native Wasm exceptions as the default. Older WebViews still need testing on device.

Ordinary allocation requests fell from 1,184 to 279 per Dots frame and requested bytes from 220,776 to 180,688. The SDL software label benchmark measured 27.81 µs cold and 2.95 µs warm. These results depend on the allocator, CPU load and renderer.
