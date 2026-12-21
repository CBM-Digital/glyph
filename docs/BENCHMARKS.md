# Reproducible desktop scenarios

From the checkout root, with CMake, Python 3 and a C++20 compiler installed, run

```sh
python3 tools/compare_benchmark.py
```

This builds the selected source in Release under `build/s20-compare`. It alternates three pairs of headless geometry runs using that player on both sides to check repeatability. For two versions, add `--baseline /path/to/other/glyph` with an S20-compatible player and its adjacent S19 build record. Pass an optional scenario file as a positional argument. The helper checks artifact hashes, matching configurations, capabilities against each receipt and deterministic workload fields across runs. It prints each result, the median of each side's three medians and their range. Keep the same host, flags, renderer, viewport, script, seed, clock and save. Treat timing on shared hosts as diagnostic.

## Author a scenario

Start with [idle](../tests/benchmarks/scenarios/idle.bench.glyph), [dense geometry](../tests/benchmarks/scenarios/geometry.bench.glyph) or [audio](../tests/benchmarks/scenarios/audio.bench.glyph). A file contains one named TestRunner case. The name becomes the scenario ID. Includes and entry paths resolve relative to the scenario file. Use [TestRunner inputs and assertions](../USAGE.md) and plain data for the game state.

```glyph
(test "idle"
  (fn []
    (test/start "../audio/silent.glyph" {:seed 42 :epoch 0})
    (test/eq (test/state) 0)
    (bench/run)
    (test/eq (test/state) 1320)))
```

- **Setup** runs untimed before `bench/run`. Omit save options for a clean start, use `:profile {:score 9}` for initial entries or `:fixture "save.glyphdata"` for a file relative to the game entry. The runner probes game identity in memory, copies the fixture and any sibling `.bak` into a fresh temporary directory and initializes the regular profile store with the game's schema before evaluating initial state. It ignores `GLYPH_PROFILE_PATH`. Writes and recovery affect only disposable data. SIGINT cancels at a frame or tick boundary. A hard kill can leave a temporary directory.
- Use `test/play` to navigate. Assert the expected scene or state after the last setup input, including a normal screen when a save might trigger recovery. The runner requires an assertion before measurement. Authors choose what it verifies. Check the final state and view after measurement. The examples compare the static view tree before and after each run.
- **Warm-up** defaults to 120 frames and **sample** to 1,200 frames with one update each. An explicit vector replaces both defaults. Each window is `[:warmup|:sample|:transition frame-count updates-per-frame event ...]`. Updates default to one. Each event is a single input such as `[:press :add]` or `[:release :add]`, applied at the start of every frame in that window. Use separate windows for individual edges. Zero updates still render. The simulation clock advances by 1/60 second per actual tick, including setup and catch-up ticks. Default epoch is 946684800 UTC and seed is 1.
- **Transition** rows isolate navigation and other scripted work such as saves. Scene changes during sample or warm-up fail. `[:reload]` records one preserve-state reload and view with zero updates. At least one sample is required. The runner retains up to 1,000,000 rows and allows up to 10,000 updates per frame.
- **Teardown** starts when `bench/run` returns. Assertions and any further `test/play` are untimed. The runner publishes after the case passes and removes its temporary profile on exit.

For example, replace the default call with a plan like this in a game that handles `:add`.

```glyph
(bench/run [[:warmup 120] [:sample 1 0 [:press :add]]
            [:sample 1 3] [:transition 1 1 [:release :add]]
            [:reload] [:sample 1200]])
```

## Capture and compare

Use new output filenames for each run. Exclusive creation protects existing inputs. Keep raw captures local.

```sh
build/s20-compare/glyph benchmark tests/benchmarks/scenarios/idle.bench.glyph \
  --json build/idle.json --csv build/idle.csv --max-commands 1 --max-audio 0
```

The desktop CLI defaults to `headless`. Add `--sdl` on an SDL build for a real SDL presentation per row with renderer label `sdl/<driver>`. Both drain audio and haptics without playback. SDL uses scripted inputs and suppresses the profiler overlay. This interface is desktop only. Existing `--profile` commands and columns are unchanged.

[JSON schema v1](benchmark-v1.schema.json) and [example result](benchmark-v1.example.json) describe the summary. Without `--json`, the summary goes to stdout. Archive the matching [build record](BUILD_RECORDS.md) for dirty status, source fingerprint, flags and artifact hashes. The summary includes the compiled capability record, compiler and configuration. The viewport is the initial logical size at measurement. `setup_ticks`, `end_tick` and `ticks` mark the end of setup, measurement and teardown respectively. `state` is the canonical Glyph data string at measurement end. Draw commands total all recorded rows. Audio counts all drained commands including setup and teardown.

CSV frames are one-based. Tick boundaries give completed ticks before and after the frame. The raw stages are elapsed CPU milliseconds. Update accumulates all fixed updates, view evaluates the tree, and compile builds draw commands. SDL draw covers submission and present covers the call to SDL_RenderPresent. Both columns are empty headless. GPU execution time is unavailable. Frame time includes event injection, simulation, transitions, output draining, rendering and any presentation. CSV serialization is outside timing.

Only sample rows contribute to nearest-rank percentiles (sorted position ceil(p × N)), worst time and misses strictly over 16.67 ms. Peaks cover every recorded frame, including warm-up and transitions. Use `--max-commands`, `--max-audio`, `--max-steps` and `--max-slots` for inclusive per-frame ceilings. Exit 0 means success, 1 means invalid input, execution, assertion or output failure, and 2 means a ceiling was exceeded (summary retained). The comparison helper also returns 2 for a changed workload or final state and 1 for build or execution errors.
