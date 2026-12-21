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

## Find CPU and memory costs

For S21, use the same static desktop Release build and the same scenario for all three modes. Run the default mode for timings, `--allocations` to count memory requests, and `--trace` to add per-function costs. Both options are off by default. These examples use fresh output paths and disposable saves.

```sh
python3 tools/desktop.py build
out=$(mktemp -d)
scene=tests/benchmarks/scenarios/dots.bench.glyph
build/glyph benchmark "$scene" --csv "$out/off.csv" --json "$out/off.json"
build/glyph benchmark "$scene" --allocations --csv "$out/counts.csv" --json "$out/counts.json"
build/glyph benchmark "$scene" --trace --csv "$out/trace.csv" --json "$out/trace.json"
SDL_VIDEODRIVER=dummy build/glyph benchmark tests/benchmarks/scenarios/resources.bench.glyph \
  --sdl --trace --json "$out/resources.json" --csv "$out/resources.csv"
GLYPH_PROFILE_PATH="$out/preview" GLYPH_PROFILER=console build/glyph --desktop \
  tests/benchmarks/scenarios/dense.glyph --frames 120 2>"$out/frames.log"
```

[Dots](../tests/benchmarks/scenarios/dots.bench.glyph) checks a moving view after a whole number of cycles. The [resource scenario](../tests/benchmarks/scenarios/resources.bench.glyph) exercises zero and multiple updates, a filtered sprite, a capture target and a tone. The SDL benchmark decodes queued audio as 48 kHz stereo float PCM and drains commands without playing sound. Use the live SDL player with SDL_mixer for cached pitch variants. The dummy driver measures software rendering only.

`python3 tools/compare_benchmark.py --profile-modes "$scene"` builds under `build/s21-compare`. Add `--baseline /path/to/glyph` to use a matched S20 player with its adjacent build record. Each of three rounds runs baseline, candidate, candidate with counters and candidate with tracing. The helper checks workload and state across all runs. The first recorded frame is labeled separately. An explicit warm-up is required to interpret that frame as a warm-up. Keep private captures local.

### Read the result

The new fields are additive in [schema v1](benchmark-v1.schema.json). See the [three-frame SDL trace summary](benchmark-v1.profile.example.json). Consumers of older summaries should check field presence. Unavailable measurements use JSON `null`, an empty CSV field or `NA` on screen.

- **Frame CSV** appends command vector capacity in bytes, cumulative presentations, the interval between completed presentations, text cache hits, misses, evictions and current bytes, allocation requests, requested bytes, end-of-frame live bytes and `command_reuse`. This last field is 1 when a retained root group replays its validated commands directly and 0 when the view is compiled. Command capacity covers the published vector only. See the [S23 comparison](S23_HANDOFF.md) for spare capacity and eligibility. Frame time and presentation interval are different measurements. Headless frames have zero presentations. The first presentation has no interval. Per-row ticks count actual fixed updates. Summary `text_cache` totals the events and gives final residency. A build without SDL_ttf reports no text cache measurements.
- **Allocation summary** covers scenario evaluation and game setup through the end of the last recorded frame. It includes warm-up, reloads and the runner itself. CSV allocation deltas cover each frame only. The lifetime table follows successful ordinary C++ `operator new` requests on the calling thread until their corresponding delete, including a delete on another thread. Aliases share a single allocation. Requested bytes accumulate, live bytes track unreleased requests, and peak bytes give the maximum simultaneous live count. Individual category peaks can occur at different times. Slots measure logical collection work and have no byte conversion.
- **Categories** describe request sites. `values` covers evaluation and boxed values, `environments` covers scope and binding storage, `program` covers source parsing and program cache construction, `commands` covers draw compilation, and `temporary` includes argument scratch buffers, runner and otherwise unclassified requests. Moved buffers keep their original category. Command capacity counts reserved draw slots times the command size, excluding allocations owned by individual commands. The lifetime table excludes its own bookkeeping, trace keys and benchmark row storage. Direct C allocation, independent allocators, over-aligned allocation, driver memory and other threads' requests are outside coverage. Array and nothrow forms count only when routed through ordinary new. Use a static player for reliable coverage across modules.
- **Function costs** cover all recorded windows, including warm-up. Aggregate by name, file, line and column. Anonymous functions use `<fn>` and native calls use `<native>` with location 0,0. A call begins at dispatch after argument evaluation. Inclusive time, requests and bytes include nested calls. Self costs subtract direct child intervals, including recursive calls and calls that throw. Sort by `self.ns` for CPU attribution or `self.requested_bytes` for allocation volume. The clock measures elapsed nanoseconds and includes instrumentation overhead. Up to 512 sites are retained. Extra sites, names over 256 bytes or paths over 1,024 bytes share an overflow row. No individual call history is retained.
- **Residency** is sampled at measurement end before teardown. `resources` lists SDL owners and `vm_resources` lists color sampler maps and in-progress PNG source pixels across the scene stack. Sprite and audio IDs are scene-local interned IDs. A pitch suffix is the rounded rate in hundredths. A color map ID includes its zero-based scene index. The player groups other assets by their current scene. Preview and loaded-image IDs pair CPU and upload rows within a snapshot. Labels identify the font and omit private text. RGBA uploads are estimated at four bytes per pixel. Decoded and PCM bytes describe payload size. A filter row with zero texture bytes after invalidation retains the slot's statistics. Streams have unknown PCM residency. Avoid adding overlapping totals such as text cache bytes and text textures.
- **Usage** reports events since owner creation, most recent decode or transformation and upload times in milliseconds, and the most recent presentation that used the resource. Color maps count local VM frames starting at zero during initialization. Evictions count cache replacements or invalidations while the owner survives. Owner destruction removes the row. A reload starts new owners. Last use is unavailable before the first access. Audio has no pixel dimensions. The preview decode interval includes reduction and, for a live capture, readback.
- **Process memory** reports independent byte measurements. RSS is available on Apple systems, Linux including Android via procfs, and Windows. Physical footprint uses Apple's task VM information. Wasm heap capacity is available in Emscripten. These figures can include profiler overhead and must not be added together. The benchmark CLI is desktop only. SDL players on desktop, mobile and web share the panel and console diagnostics described in [Usage](../USAGE.md#profiling-frames).
