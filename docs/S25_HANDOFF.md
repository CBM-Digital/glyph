# S25 handoff to P06

**Keep automatic cadence after P06.** See the [CPU follow-up](#s2502-follow-up-after-p06) for the idle wait fix. With simulation at 60 Hz, automatic mode can omit views between updates. It cannot infer that two successive updates will produce the same image. Reconsider a scene control when device tests show repeatable energy savings at an acceptable animation rate and first-wake latency. The experimental rates exist only in the test executable. No gameplay API, capability, profile format, golden or consumer change.

## What changed

- **S25.01 · 4593f43**. The baseline called view and present on every foreground callback. A skipped unfocused presentation slept for 1 ms. The native loop now waits for an SDL event or the earlier of the next fixed step and the unfocused presentation deadline. Time already spent drawing and waiting on vsync counts toward the deadline. The event that ended the wait is consumed once after beginFrame. The browser keeps its own animation callbacks and never enters the native wait. Startup, fixed updates, events including expose and renderer resets, canvas changes, scene activation, reload, profiler changes and pending PNG work request fresh views. Live resize can still replay the previous commands. A bounded desktop run continues to count frames on a static pause menu.
- **S25.02 · 84e99a2**. A suspension resets the frame clock even if the same event pump delivers restoration. Foreground stalls retain the 250 ms clamp. Independent focus, hidden, minimized and app suspension reasons, manual pause, the unfocused cap, mute policy and per-callback effect drain remain in place. The scheduler adds a saved SDL event, flags and counters per session, with no new frame buffers or growing history.
- **S25.03 · 0be1d81**. The [driver](../tests/benchmarks/cadence.py) runs [moving](../tests/benchmarks/scenarios/cadence-moving.glyph), [still](../tests/benchmarks/scenarios/cadence-still.glyph) and [update-heavy](../tests/benchmarks/scenarios/cadence-update.glyph) scenes. See the [test adapter](../tests/platform/CadenceBench.h) for input and clock details.
- **S25.04**. Defer the public control. P06 retained automatic pacing and skipped the conditional foreground cap trial. Do not set a global cap based on the synthetic scenes.

## Reproduce

From the repository root on this Mac, with the pinned snapshot runtime already installed, run the following.

```sh
cmake -S . -B build/s25 -DCMAKE_BUILD_TYPE=Release \
  -DGLYPH_SNAPSHOT_SDL_DIR="$PWD/build/snapshot-runtime/SDL2-2.32.10"
cmake --build build/s25 --parallel 6
ctest --test-dir build/s25 -N
ctest --test-dir build/s25 -R 'cadence|platform|simulation_parity' --output-on-failure
ctest --test-dir build/s25 --output-on-failure
out=$(mktemp -d)
python3 tests/benchmarks/cadence.py build/s25/glyph_platform_tests "$out"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy GLYPH_PROFILE_PATH="$out/save" \
  GLYPH_CADENCE_TRACE=1 build/s25/glyph --desktop tests/platform/residency.glyph --frames 120
```

For interactive verification omit the dummy drivers and frame bound. Set GLYPH_CADENCE_TRACE only for diagnosis. Each stderr line reports milliseconds for callback spacing, previous native event wait (including event pumping), input dispatch, simulation including platform work, view including command compilation, and presentation including swap and PNG publication. A zero presented flag means no regular presentation. Live resize replays inside the event pump are charged to the pump. Disable tracing for comparisons.

## Identity and verification

Local and tracked main were `31563c7414d8f6b71a90ccdcc9782a20bfa53006`. The initial dummy desktop smoke ran 120 presentations in 2.219 seconds on the stored S24 Release executable from `221536bc008a2b461925c7c48d281901c9866166` (only the handoff changed afterward), SHA-256 `750d253ab64113d953a663f2f650d2fc6c5c8feefa6bfcc9ec4964a862680609`. This driver already paced the bounded run. The high-refresh control below forces the redundant callbacks directly.

Clean Release revision `0be1d81ed4a5b705ef8e4024683d494c47a92218`, macOS 26.5.2 arm64, AppleClang 21.0.0.21000101, CMake 4.0 Unix Makefiles, -O3 -DNDEBUG, SDL 2.32.74. Desktop build fingerprint `36f3175954bd70a62026b3ed83cf2e21905f4fe97c6df33503b92663f3e66a79`, player SHA-256 `71b437712444922e0c0cd7ceaaaed506f64ac9db89ed128bd2817f58e34de987`, platform tests SHA-256 `30efaa2cbd39e109880140057a24431cc92a8a7406962edc3da3564e04ee89b0`.

Release passed 26/26 including unchanged snapshots with SDL 2.32.10 scoped to that test. The new cadence test drives 30/60/90/120 Hz, checks 120 ticks in two seconds and 60/120/120/120 scheduled views, checks wait bounds and exercises redraws, export, drag, controller press and release, nested suspension, restore and stalls.

## Equal wall time

Each round runs the two stock policies, then automatic and 60, then 30 and 15. Each batch runs the three scenes in separate concurrent processes per policy. Three rounds use absolute deadlines, 320×180 dummy software SDL, an empty in-memory profile, seed 42, epoch zero, two seconds of warm-up and 20 seconds measured. No transitions. The same test binary drives RuntimeShell and the SDL presenter throughout. Stock models unconditional presentation at 120 Hz, stock60 at 60 Hz. Other modes receive 120 callbacks per second. Auto consults the production redraw gate. Caps decimate scheduled views and allow extra input presentations. This isolates rendering costs from native event waits. CPU includes process overhead and CSV production. Device energy was unavailable.

A synthetic confirm edge arrives halfway between ticks twice per second. Wake measures scheduled input to completed presentation, including scheduling lateness. Stock60 consumes the edge on its next callback. This measures the first redraw, which can precede the game update that consumes the edge. Audio measures lateness of the once-per-second sound command against its scheduled tick. Neither metric measures hardware latency. Every run required 44 delivered edges, 22 correctly scheduled audio commands, 1,320 ticks, state 1,320 and final epoch 22 including warm-up. Final ARGB checksums agreed across policies within each scene.

CPU is median process seconds with min–max. Views count actual steady view calls per run. Timings are milliseconds. Cold is median first draw callback. Work sums callback work per fixed step, excluding waits and CSV output. Brackets give the range of run medians. Remaining ranks pool three runs with 1,200 steady steps each. Misses count work above 16.67 ms. Intervals measure completed presentations, including intentional gaps. Wake and audio report p95.

| Scene | Mode | CPU s [range] | Views | Cold | Work p50 [range] | p95 | p99 | Worst | Misses | Interval p50 / p95 | Wake | Audio |
|---|---|---|---:|---:|---|---:|---:|---:|---:|---|---:|---:|
| moving | stock | 2.35 [1.948–2.353] | 2400 | 0.81 | 1.603 [1.387–1.933] | 2.973 | 3.856 | 138.666 | 4 | 8.327 / 9.466 | 2.943 | 2.541 |
| moving | stock60 | 1.167 [0.984–1.167] | 1200 | 0.872 | 0.767 [0.674–0.961] | 1.499 | 2.105 | 156.932 | 2 | 16.657 / 19.85 | 13.527 | 3.959 |
| moving | auto | 1.22 [1.181–1.423] | 1240 | 0.825 | 0.814 [0.702–0.98] | 2.226 | 2.636 | 13.886 | 0 | 16.665 / 18.103 | 2.817 | 2.07 |
| moving | 60 | 1.212 [1.17–1.423] | 1240 | 0.975 | 0.819 [0.708–0.981] | 1.892 | 2.596 | 68.021 | 1 | 16.665 / 17.989 | 3.096 | 1.969 |
| moving | 30 | 0.612 [0.589–0.783] | 640 | 0.929 | 0.409 [0.173–0.409] | 1.735 | 2.632 | 83.838 | 3 | 33.327 / 34.502 | 3.744 | 2.056 |
| moving | 15 | 0.352 [0.342–0.42] | 340 | 0.825 | 0.013 [0.011–0.018] | 1.377 | 2.388 | 84.249 | 1 | 66.582 / 67.713 | 3.543 | 1.934 |
| still | stock | 2.082 [1.809–2.149] | 2400 | 0.765 | 1.45 [1.289–1.745] | 2.739 | 3.58 | 105.787 | 2 | 8.331 / 9.771 | 2.745 | 1.846 |
| still | stock60 | 1.063 [0.892–1.085] | 1200 | 1.172 | 0.736 [0.603–0.906] | 1.372 | 1.754 | 115.726 | 2 | 16.643 / 19.425 | 13.151 | 3.71 |
| still | auto | 1.106 [1.07–1.216] | 1240 | 0.761 | 0.698 [0.652–0.881] | 1.6 | 2.218 | 23.637 | 1 | 16.666 / 17.682 | 2.804 | 1.854 |
| still | 60 | 1.093 [1.067–1.266] | 1240 | 0.847 | 0.693 [0.649–0.889] | 1.612 | 2.449 | 56.305 | 1 | 16.666 / 17.686 | 3.269 | 1.823 |
| still | 30 | 0.569 [0.548–0.698] | 640 | 0.755 | 0.224 [0.06–0.224] | 1.581 | 2.208 | 83.874 | 3 | 33.313 / 34.601 | 3.059 | 2.04 |
| still | 15 | 0.328 [0.314–0.385] | 340 | 0.746 | 0.013 [0.01–0.019] | 1.243 | 2.099 | 11.419 | 0 | 66.54 / 67.979 | 3.613 | 1.894 |
| update | stock | 0.302 [0.272–0.349] | 2400 | 0.06 | 0.196 [0.174–0.241] | 0.37 | 0.555 | 81.383 | 1 | 8.243 / 9.713 | 2.058 | 1.991 |
| update | stock60 | 0.256 [0.223–0.273] | 1200 | 0.242 | 0.175 [0.142–0.229] | 0.308 | 0.487 | 89.495 | 1 | 16.661 / 19.596 | 12.535 | 3.835 |
| update | auto | 0.277 [0.276–0.335] | 1240 | 0.054 | 0.172 [0.154–0.189] | 0.417 | 0.532 | 1.262 | 0 | 16.666 / 17.694 | 1.848 | 2.231 |
| update | 60 | 0.28 [0.271–0.301] | 1240 | 0.163 | 0.173 [0.168–0.179] | 0.365 | 0.483 | 5.364 | 0 | 16.667 / 17.865 | 1.937 | 2.168 |
| update | 30 | 0.263 [0.233–0.307] | 640 | 0.177 | 0.15 [0.134–0.191] | 0.421 | 0.565 | 37.903 | 2 | 33.319 / 34.698 | 2.011 | 2.214 |
| update | 15 | 0.239 [0.221–0.298] | 340 | 0.158 | 0.138 [0.124–0.179] | 0.384 | 0.508 | 57.577 | 1 | 66.547 / 67.919 | 1.99 | 2.245 |

Automatic mode removed 1,160 of 2,400 steady views, retaining 40 extra wakes. Relative to unconditional 120 Hz, median CPU fell 48.1% moving and 46.9% stationary with disjoint ranges. Update-heavy CPU fell 8.3% with overlapping ranges, so no reliable gain there. Against stock60, automatic used 4.5%, 4.0% and 8.2% more median CPU respectively. It handled twice as many callbacks in this harness and drew extra input frames. Native event waits avoid polling at 120 Hz. No CPU improvement is claimed over 60 Hz. Synthetic wake p95 was 1.85–2.82 ms versus 12.54–13.53 ms for stock60.

At 30 Hz, moving and stationary used about half the automatic CPU, but the moving scene displayed only every other simulation position between input wakes. At 15 Hz the interval grew to about 67 ms. Update-heavy ranges overlapped automatic at both caps. Long outliers clustered across concurrent processes, including all six controls around 16 seconds in round one. The table retains them. These shared-host timings cannot establish device power or a safe cap for interactive games.

## Additional platform checks

The bounded native trace above produced 120 callbacks and 120 presentations, with median wait 17.07 ms. The clean Emscripten 4.0.23 build with Wasm exceptions had build fingerprint `c78dc2aed4218e86802c1dbb3931add24c2faf5de848b174b5a57c843d520260` and Wasm SHA-256 `fa7f67997212866d4c1abd5563e64bcdaf4c859661dd5686c62da8ca14064bb4`. Chromium lifecycle, capture including resize and context loss, and swipes passed. Player smoke passed in Chromium, Firefox and WebKit.

```sh
GLYPH_OFFLINE=1 bash tools/build-web.sh
build/web-test-env/bin/python tests/web/lifecycle.py build/web/player
build/web-test-env/bin/python tests/web/capture.py build/web/player
build/web-test-env/bin/python tests/web/swipes.py
build/web-test-env/bin/python tests/web/smoke.py build/web/player chromium firefox webkit
```

Release compilation of the changed SDL translation units passed for the iOS simulator and Android arm64. These were object builds only. Mobile runtime, physical controllers and displays, native accelerated vsync, hardware sound, Linux, Windows and device energy remain unverified.

```bash
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
set -eu
deps="$PWD/build/mobile-deps"
cmake -G Ninja -S . -B build/s25-ios -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator \
  -DGLYPH_IOS_SDL2_ROOT="$deps/SDL2-2.32.10" \
  -DGLYPH_IOS_SDL2_IMAGE_ROOT="$deps/SDL2_image-2.8.8"
cmake --build build/s25-ios --parallel 3 --target CMakeFiles/glyph_ios.dir/src/platform/SDL{DesktopApp,Lifecycle,Presentation}.cpp.o
cmake -G Ninja -S . -B build/s25-android -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$HOME/Library/Android/sdk/ndk/28.2.13676358/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 \
  -DGLYPH_ANDROID_SDL2_ROOT="$deps/SDL2-2.32.10"
cmake --build build/s25-android --parallel 3 --target CMakeFiles/glyph.dir/src/platform/SDL{DesktopApp,Lifecycle,Presentation}.cpp.o
```

## S25.02 follow-up after P06

**Use the queued wait only while hidden, minimized or suspended.** On the Mac dummy backend, SDL_WaitEventTimeout continued to pump events during the 50 ms background wait. The original loop requested only about 20 waits per second, yet the waits themselves consumed significant CPU. An isolated comparison below removes rendering, simulation and the input injector from the measurement.

The native loop now installs a scoped SDL event watch during those lifecycle states. It checks for queued events before sleeping and uses a condition variable to wake on a producer thread's signal. SDL invokes the watch before enqueue, so a signal allows a 1 ms SDL wait to collect the event. The regular frame pump still handles deadlines and OS notifications. Events requiring the main thread to pump the OS can wait until the next background poll, nominally 50 ms plus scheduling jitter. The watch costs one mutex, condition variable, thread ID and flag per native session plus one SDL watch while active. Focus loss alone keeps the existing SDL event path.

The foreground CPU increase in the initial short sample did not reproduce consistently. Rendering can already occupy the entire interval when the swap blocks on vsync. A trial applying the queued wait to visible headless sessions increased CPU in a repeated input workload. Disabling simulated vsync also increased frame interval jitter. Both experiments were dropped. Retain automatic cadence and the existing unfocused policy.

On the same Mac and SDL version as above, three alternating pairs measured process CPU seconds per wall second. Each method performs 24 waits at 50 ms or 100 waits at 12 ms, with a regular SDL poll after each timeout. The short case is diagnostic only. This isolates waiting overhead. It cannot predict whole-game CPU or battery life.

| Requested wait | SDL median [range] | Queued median [range] | Median elapsed per wait, SDL / queued |
|---|---|---|---|
| 50 ms | 0.01876 [0.01731–0.02041] | 0.00108 [0.00097–0.00111] | 50.13 / 53.66 ms |
| 12 ms | 0.01544 [0.01352–0.01971] | 0.00281 [0.00233–0.00287] | 12.17 / 14.50 ms |

Reproduce on clean revision `83ec6377ef551ca2dc6f5b593ced2247d2bd7a1d`. Desktop build fingerprint `187f48f40e9330bc6cac95c143e1019bdc7b6334a5def5399d27a0d18610d183`, player SHA-256 `ca426a12bb32d933e56ebaae200a9f8a1569a588c4cbdfd402fb145a2702cc48`, platform tests SHA-256 `9586fb0c20a8d886f3655c82974643a537d3bbfe335d11bd7cd8ff00b52b0840`.

```sh
cmake -S . -B build/s25-cpu -DCMAKE_BUILD_TYPE=Release -DGLYPH_REQUIRE_MEDIA=ON \
  -DGLYPH_SNAPSHOT_SDL_DIR="$PWD/build/snapshot-runtime/SDL2-2.32.10"
cmake --build build/s25-cpu --parallel 6
build/s25-cpu/glyph_platform_tests --benchmark-idle-wait
ctest --test-dir build/s25-cpu -N
ctest --test-dir build/s25-cpu --output-on-failure
```

Release passed 26/26 including the new idle timeout, prequeued event and producer wake checks in glyph_cadence. The native loop compiled for the iOS simulator and Android arm64 using the builds above. Physical energy, controller hardware and mobile runtime remain unverified.
