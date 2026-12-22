# S25B handoff to P06B

**Try 30 FPS first while watching the garden.** P06 left a question open because its stock player lacked a foreground rate control. S25B supersedes the [S25 decision](S25_HANDOFF.md) for this experiment. Automatic pacing remains the default. The moving fixture used about 31% less process CPU at 30 and 56% less at 15. The update-heavy fixture saved only 3% at 30, within run variation. Device power and perceived motion remain open questions for P06B.

## Run P06B before S26

1. Pin a stock Glyph checkout containing S25B.03 or its integrated successor. Add `windowFps` to the consumer’s existing common requirements. Rebuild and verify each target. Keep the existing requirements and use the minimal file below only for an isolated check.
2. In the garden update, use `(window/fps (if watching? 30 :auto))` with the **new** watching state. Enter the trial rate only during passive viewing with the HUD hidden. Restore automatic on the first action, drag, menu, transition or exit. Keep active play automatic across variants. Preserve the existing blur and pause policies. See the [API contract](../USAGE.md#foreground-presentation-rate) and [example](../examples/window-fps/game.glyph).
3. Compare automatic, 60, 30 and 15 on the same save copy, seed, camera, animation, time range and scripted interactions. Alternate order, repeat at least three times and separate startup from steady viewing. Hold screen brightness, refresh setting, audio, thermal state and power conditions consistent. Include a quiet interval and a busy animated garden. Log device, OS, build identity, durations and actual presentation counts. Noise from pointer or controller events can cause extra views.
4. Measure energy per minute on physical target devices with profiling and tracing off for the power runs. Record tool, units, idle baseline and run spread. In separate diagnostic runs record CPU, GPU time where available, view cost and interval p50/p95/p99/max. Measure input to **first visibly changed frame** across repeated taps, controller actions and drags at different phases of the frame interval. Report p95 and worst latency, missed or duplicate actions and visible judder.
5. Check simulation and save parity, growth across midnight, music and sound timing, focus loss and return, suspend and resume, screenshots and scene re-entry. Review slow movement at 30 before considering 15. Keep automatic wherever savings do not exceed measurement noise or motion or wake quality suffers. Return per-target results, remaining expensive views and the adoption decision before S26 evaluates caching.

```sh
needs=$(mktemp)
echo '{"api":1,"common":["windowFps"]}' > "$needs"
python3 tools/doctor.py desktop --ensure --requirements "$needs"
python3 tools/doctor.py web --ensure --requirements "$needs"
build/glyph --desktop examples/window-fps/game.glyph
```

## S25B.01–03 evidence

Base main and origin/main were `cfafcdd788e2acf77bbb1141b061d217128e9926`. The timed Release player at `1e632c03ec543f1b7ed20c08983e1b857f3688f8` had build fingerprint `9760dbe4d23554eac7ea6d3c8bc26dfa623fae9bd38632be66fccd0daa68f1db` and SHA-256 `65368b9af07ad0c3d613fc2a98ad776bc1798fdc7cfd547227fd0ca2ea2e33b2`. S25B.02 (`b005a8e`) added coverage. S25B.03 (`66024be6f77e2232d3ce4c43870495170e3ce737`) added the example and drivers. Its desktop and native-exception web build fingerprints were respectively `517d5d85701ae642b81af0fa53fa48893d94a0d90569534f860af0bb66da38ce` and `03d6b3c2b051b34b3a289353ac7ff1c3c35d3cf42a8adbeb005ff956f4217837`. All three share engine source fingerprint `a7e78d40913abe4b80290b4990a39c1482b84f1745bea38a4fc51a8b78aee776`.

On macOS 26.5.2 arm64, AppleClang 21 Release, SDL 2.32.74 dummy video and audio, all 36 visits saved the expected tick 120 and 1320 checkpoints. Three scenes ran concurrently for each mode, three rounds in fixed order. CPU seconds are process time deltas between checkpoints (20 s of play). Views use the 2–22 s trace window. First presentation is measured from loop start. Intervals use estimated presentation completion from callback spacing and phase times, pooled over three visits. Gaps over 16.67 ms include deliberate skips. Tracing, concurrent jobs and other host load affect timings. These figures cannot establish battery savings.

| Scene | FPS | CPU s median [range] | Views median [range] | First ms median | Interval ms p50 / p95 / p99 / max | >16.67 ms |
|---|---|---|---|---|---|---|
| still | :auto | 2.02 [1.66–2.16] | 1200 [1198–1200] | 0.867 | 16.669 / 17.774 / 19.377 / 43.718 | 1792 |
| still | 60 | 2.08 [1.77–2.17] | 1190 [1176–1191] | 0.971 | 16.664 / 19.047 / 24.871 / 167.303 | 1763 |
| still | 30 | 1.39 [1.28–1.44] | 600 [600–600] | 1.039 | 33.261 / 34.495 / 35.92 / 62.347 | 1795 |
| still | 15 | 0.92 [0.91–1.09] | 300 [299–300] | 0.908 | 66.681 / 67.882 / 70.192 / 134.841 | 896 |
| moving | :auto | 2.18 [1.77–2.34] | 1199 [1196–1200] | 0.907 | 16.684 / 17.864 / 19.236 / 56.433 | 1871 |
| moving | 60 | 2.24 [1.9–2.33] | 1192 [1181–1192] | 1.001 | 16.656 / 18.993 / 23.548 / 119.61 | 1760 |
| moving | 30 | 1.5 [1.36–1.52] | 600 [600–600] | 0.976 | 33.302 / 34.442 / 35.646 / 61.489 | 1796 |
| moving | 15 | 0.97 [0.94–1.14] | 300 [300–300] | 0.97 | 66.705 / 67.97 / 71.61 / 108.739 | 897 |
| update | :auto | 0.98 [0.81–1.05] | 1199 [1198–1200] | 0.197 | 16.677 / 17.491 / 18.942 / 56.27 | 1865 |
| update | 60 | 0.99 [0.91–1.04] | 1190 [1176–1192] | 0.211 | 16.701 / 18.859 / 24.983 / 115.057 | 1951 |
| update | 30 | 0.95 [0.91–0.99] | 600 [600–600] | 0.236 | 33.315 / 34.291 / 35.594 / 40.794 | 1797 |
| update | 15 | 0.85 [0.84–1.0] | 300 [300–300] | 0.223 | 66.676 / 67.592 / 72.367 / 106.668 | 896 |

The separate 120 Hz moving-scene driver delivered 1,320 updates, 44 edges, 22 sounds and final pixel hash `2730917888` at each setting. With forced input redraws, steady views were 1,240 / 1,240 / 640 / 360 for auto / 60 / 30 / 15. The Release suite passed 26/26 including clock, pixel, audio, input, capture, focus, scene and reload checks. A build without SDL omitted the capability.

Chromium passed lifecycle, capture and orbit checks. The orbit run recorded 93 / 98 / 61 / 31 / 105 views over 120 / 120 / 121 / 121 / 121 ticks cycling auto → 60 → 30 → 15 → auto. S25B.04 added an assertion for recovery to automatic. The changed SDL and script translation units compiled for iOS Simulator and Android arm64-v8a. No mobile link, packaging, physical displays, device power, real input latency, other browsers, Linux or Windows validation in this sprint.

## Reproduce from the Glyph root

Use the installed snapshot SDL for the Mac snapshot tests. The desktop timing driver needs a fresh output directory and macOS ps. The web checks use the repository’s Playwright environment.

```sh
cmake -S . -B build/s25b -DCMAKE_BUILD_TYPE=Release -DGLYPH_REQUIRE_MEDIA=ON \
  -DGLYPH_SNAPSHOT_SDL_DIR="$PWD/build/snapshot-runtime/SDL2-2.32.10"
cmake --build build/s25b --parallel 5
ctest --test-dir build/s25b -N
ctest --test-dir build/s25b --output-on-failure
python3 tests/platform/test_doctor.py
out=$(mktemp -d)
python3 tests/benchmarks/window_fps.py build/s25b/glyph "$out"
for mode in auto 60 30 15; do
  build/s25b/glyph_platform_tests --benchmark-cadence moving "$mode" > "$out/$mode.csv"
done
bash tools/build-web.sh
for test in window_fps lifecycle capture; do
  build/web-test-env/bin/python "tests/web/$test.py" build/web/player
done
```
