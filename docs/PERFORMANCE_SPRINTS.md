# Glyph performance and mobile sprints · S17–S27

Continuation of [S01–S16](ENGINE_SPRINTS.md). Run the selected sprint in dependency order. The first milestone is a trustworthy player and repeatable measurements. The second is cheap pixel drawing. The third is lower steady memory and energy on physical phones.

## Execution

Run one numbered sprint per request. Check current main and prerequisite results first. Follow the [existing sprint workflow](ENGINE_SPRINTS.md#how-to-run-a-sprint). Keep each ticket independently reviewable. Report ticket IDs, changes, exact source and build identities, reproduction commands, evidence, untested targets and downstream contract. Leave other sprints and consumer repositories alone. A consumer validates each handoff independently against stock Glyph. Use redistributable synthetic scenes here. No private fixtures, game-specific branches or dependencies in Glyph CI.

> Implement only S17 from docs/PERFORMANCE_SPRINTS.md, including its acceptance tests and handoff. Preserve unrelated work. Stop after the sprint.

Substitute the desired number. Suggested order below. An arrow in the handoff column identifies a separate consumer check, never an automatic dispatch.

| Sprint | Requires | Outcome | Consumer handoff |
|---|---|---|---|
| S17 | Current main | Bounded headless audio and clean browser teardown | Smoke tests |
| S18 | S17 | Accurate Linux export support and responsive portals | Linux QA |
| S19 | S17 | Mainline build identity and stale-player prevention | → P01 |
| S20 | S19 | Scenario runner with isolated saves and deterministic inputs | → P02 begins |
| S21 | S20 | Allocation, resource and function profiling | → P02 baseline |
| S22 | S21 | Deterministic pixel lines | → P03 |
| S23 | S21, S22 | Reusable buffers and safe immutable command reuse | → P04 |
| S24 | S21, S23 | Bounded audio and texture memory | → P05 |
| S25 | S21, S23 | Efficient presentation and responsive input | → P06 |
| S25B | S25, P06 | Scene-local foreground presentation limits | → P06B |
| S26 | S22–S25B, P06B and remaining workload evidence | Decide whether explicit caching earns its cost | → P07 only if justified |
| S27 | S18–S26 including documented deferrals | Platform and energy qualification | → P08 |

**API budget.** S22 and S25B are approved gameplay API extensions. S25 and S26 have explicit decision gates. No manual release, collection, cache-flush or asset-loading calls. Tool commands below are proposed interfaces. Maintain old invocations, defaults, save formats and ordinary rendering semantics. Add a capability only for an observable optional contract, report it from actual builds and teach the requirements checker about missing support.

## Acceptance rules for every sprint

- Reproduce the defect or record the baseline before implementing. Add a regression test with the fix. Run affected suites and full configured Release CTest, checking the test inventory. On Mac use `python3 tools/desktop.py test` or scope the pinned SDL library to visual snapshots only. Keep existing goldens. Record unavailable runners as unverified.
- For performance comparisons use the same scene, inputs, compiler flags, renderer, viewport, seed, clock and save. Alternate baseline and candidate at least three times. Separate cold cost, transitions and steady samples. Default to 120 warm-up frames and 1,200 measured frames. Report median, p95, p99, worst frame, misses over 16.67 ms and run spread. Pair visual and final-state checks with speed results.
- Keep fixed workloads and deterministic resource ceilings in CI. Treat timing on shared hosts as diagnostic. A proposed optimization ships only with a repeatable gain above observed noise and no unexplained regression elsewhere. Report memory traded for speed. For conditional tickets, a documented no-go with evidence completes the decision. Missing evidence leaves the decision open.
- Profile isolated disposable data. Keep raw captures local and version small fixtures, schemas, tests and summaries. Deliver a runnable neutral example, supported targets and exact adoption instructions for each interface change.

## S17 · Command lifetime and browser teardown

**Goal** — Long runs have bounded diagnostic storage and a stopped browser session leaves no callbacks behind.

| Ticket | Work | Acceptance |
|---|---|---|
| S17.01 | Reproduce one music/stop per tick in src/app/Main.cpp. Drain headless profiler audio after each fixed update and account for startup and scene transitions. Keep SDL and test-runner delivery unchanged. | Compare silent and noisy fixtures over 500,000 ticks. Queue high-water stays bounded by one tick plus startup, independent of duration. CSV columns, state and command counts match expectations. |
| S17.02 | Preserve the existing --run transcript, including ordering, without retaining its entire history in RAM. Stream through a bounded spool if needed. Clean up after errors. | Compare existing output byte for byte on a small fixture. One million commands report the correct total with bounded memory. Exercise interrupted output and spool failure. No silent truncation. |
| S17.03 | Give the context-loss handler in WebApp.cpp a session lifetime, including embedders that omit installLifecycle. Dispose on stop, failed start and replacement. Reset stale context flags on a fresh context. | Start and stop 100 times on one canvas. Listener counts return to baseline. A simulated loss reaches only the active module once. Verify focus, PNG and audio handlers still work after restart and errors still surface. |

**Handoff** — Publish the queue high-water regression and a browser lifecycle test. Keep context restoration as separate work.

## S18 · Linux export correctness

| Ticket | Work | Acceptance |
|---|---|---|
| S18.01 | Resolve Linux GIO and optional Wayland support before generating BuildInfo. Distinguish compiled export support from runtime route availability. | Configure with SDL and GIO, SDL without GIO, and without SDL. Compare --capabilities with linked backends. A requirement for PNG export fails on the latter two. Missing Wayland parent support is covered separately. |
| S18.02 | Replace synchronous portal discovery and activation rechecks in LinuxExport.cpp with asynchronous work. Track pending, unavailable and ready separately. Invalidate on bus closure or service-owner change. | A fake portal that delays replies for 1.5 s cannot stop frame or input progress. No synchronous bus discovery on the frame path. Late replies after cancel, reset or scene change cannot activate a stale transfer. |
| S18.03 | Exercise cancellation, unavailable mail handling, missing desktop services, timeout and successful file save in a temporary directory. | X11 and Wayland coverage is reported separately. An absent mail route leaves valid file saving intact. Disconnect cleans subscriptions, staged files and descriptors. Do not send anything externally. |

**Handoff** — Document build dependencies and runtime fallback. Add Linux matrix coverage and a repeatable SteamOS smoke procedure.

## S19 · Follow mainline without stale binaries

| Ticket | Work | Acceptance |
|---|---|---|
| S19.01 | Extend tools/doctor.py and desktop/web build entry points to ensure the selected checkout is built incrementally before launch or staging. Keep optional explicit revision verification for historical reproduction. | Switching commits, editing an uncommitted source/header or changing configuration triggers the correct rebuild. A no-change run skips compilation. A failed rebuild never launches an older player. No automatic pull or checkout. |
| S19.02 | Refresh CMake revision metadata when HEAD moves. Emit a versioned machine-readable build record with target, API, capabilities, source SHA, dirty status, source/build fingerprint, configuration and artifact hashes. Publish on successful link or verified reuse only. | Detect a replaced binary, stale JS/Wasm pair, stale capability sidecar and mixed-target artifacts. A dirty local build is identifiable. Release provenance requires a clean resolved source or an explicitly recorded reproducible source snapshot. |
| S19.03 | Provide one documented ensure-and-check path for consumers, including mobile packaging outputs. Keep developer builds offline-capable with installed dependencies. | A neutral downstream project tracks the selected checkout without editing a revision file. A missing required feature fails clearly. A historical SHA still rebuilds and verifies. Multi-target packaging can consume one immutable source selection. |

**Handoff** — P01 receives exact commands and schema. Local uses the selected checkout. Integration resolves main once. Releases record what shipped.

## S20 · Reproducible scenario benchmarks

| Ticket | Work | Acceptance |
|---|---|---|
| S20.01 | Add a benchmark mode built on TestRunner and RuntimeShell. Reuse fixed clock, epoch, seed, test/play, assertions and schema-aware temporary profiles. Support clean start and copied fixtures. Finish setup and verify expected state before timing. | A known recovery screen fails a normal scenario. Two runs agree on state, ticks, input edges and command counts. Failure and cancellation leave personal profiles and source fixtures untouched. |
| S20.02 | Define setup, warm-up, sample, transition and teardown windows. Advance the clock by simulated time. Provide headless and SDL presentation modes with explicit backend labels. Drain normal outputs. | Exercise zero, one and several updates per presentation, a transition, reload and a save. Verify sample counts and time boundaries. Headless results never claim measured GPU or presentation time. |
| S20.03 | Add a documented CLI such as glyph benchmark PATH --json summary.json --csv frames.csv, schema version, build metadata, scenario ID, percentile method, raw stage timings and comparison exit codes. Preserve --profile output. | CI runs neutral idle, dense geometry and audio fixtures. Malformed input, empty selection, failed assertions and exceeded deterministic ceilings exit nonzero. A clean checkout can reproduce a comparison from one documented command. |

**Handoff** — P02 can author scenarios. Supply one small sample and a machine-readable result fixture.

## S21 · Explain CPU and memory cost

| Ticket | Work | Acceptance |
|---|---|---|
| S21.01 | Add opt-in allocation and lifetime counters for VM values, environments, program storage, temporary buffers and command capacity. Distinguish requested bytes, live bytes, peak and logical slots. | Compare the allocation mode with tests/benchmarks/Allocations.cpp on Dots. Document allocator coverage and discrepancies. A retained fixture raises live bytes and releases them on unload. Shared objects count once. |
| S21.02 | Track decoded pixels, estimated texture bytes, filtered variants, render targets, previews, PCM and pitch variants. Include asset ID, dimensions, last use, upload/decode time, hits, misses and evictions. Separate process RSS, physical footprint and Wasm heap capacity where available. | Load known-size synthetic assets, switch filter, capture, reset renderer, reload and unload. Inventory reconciles with owners. Missing metrics are unavailable, never zero by implication. |
| S21.03 | Add optional function attribution in VM evaluation with calls, source location, inclusive/self time and allocations. Handle nested calls, recursion, native calls and exceptions. | A synthetic call tree gives exact counts and nonduplicated self costs. Exceptions unwind correctly. Separately report instrumentation overhead with profiling off, counters on and tracing on. |
| S21.04 | Extend F3, console-only diagnostics and S20 output. Include pacing, actual ticks, presentations and cache statistics. Keep detailed traces bounded and off by default. | Machine output and overlay describe the same completed frames. No debug overlay in console-only captures. Run 30 minutes without profiler-history growth. Publish before/after Dots and dense-scene baselines. |

**Handoff** — P02 freezes private baselines. Do not select eviction budgets or claim energy savings from allocation volume alone.

## S22 · Deterministic grid-aligned lines

**Proposed contract** — Extend existing `line` with optional `:grid` in local coordinate units. Keep old lines unchanged. One command per stroke. Colour, highlights and artistic composition stay in game code.

```clojure
(line :x1 10 :y1 8 :x2 37 :y2 24 :width 1 :grid 0.5 :color "#b0976d")
```

| Ticket | Work | Acceptance |
|---|---|---|
| S22.01 | Write neutral pixel fixtures for inclusive longest-axis sampling and half-open row-stepped strokes with offset highlights. Specify origin, ties, reversal, zero length, width, joins, clipping, zoom and rotation. Prototype before freezing syntax. | Cover all octants, shallow slopes, negative coordinates, half units and shared vertices. Demonstrate which references one rule can match. If incompatible, document the gap and keep the affected consumer path unchanged pending a generic solution. No silent golden changes. |
| S22.02 | Compile optional grid metadata into Line. Implement bounded CPU rasterization and reusable span submission in SDL. Avoid per-pixel VM values and individually allocated draw commands. | Reject invalid or nonfinite grids. Bound work for tiny spacing and extreme offscreen endpoints. Existing angle/length and endpoint forms retain defaults. One compiled line per stroke, no per-sample heap allocations after warm-up. |
| S22.03 | Compare native software, accelerated and Chromium pixels at logical resolution. Exercise transform, filter, resize, capture and renderer reset. Add API documentation, example and feature detection. | Exact approved pixels on tested supported paths. Report backend calls separately from compiler commands. On a paired dense reference fixture reduce commands and allocation traffic by at least 70% versus scripted rectangles with lower median CPU. Report phone coverage separately. |

**Handoff** — P03 receives a stable contract and pixel proofs. Stop expansion if ordinary lines plus a small game helper suffice.

## S23 · Less allocation and automatic reuse

| Ticket | Work | Acceptance |
|---|---|---|
| S23.01 | Reuse RenderCompiler and renderer scratch capacity. Preserve ownership for callers retaining prior frame output. Apply temporary arenas only to proven frame-local data. | After warm-up a fixed workload stops reallocating backing buffers. Holding frame N through N+1, reload or failure cannot mutate it. A large transient frame does not permanently inflate idle storage beyond a documented bound. |
| S23.02 | Profile map copies, callbacks and short-lived render values. Optimize the largest measured contributor. Keep general map inspection, closures and escaped render values valid. | Compare Dots, dynamic views and retained groups. Report allocation count and requested bytes independently. Existing cycle, image-handle lifetime and snapshot tests pass. No frame-local pointer survives reset. |
| S23.03 | Prototype bounded compiled blocks for repeated immutable groups, using verified weak ownership, relevant generations and local coordinates. Avoid copying cached commands into another large vector. Bypass transient image/capture nodes and unsafe context. | A retained group compiles once across 1,200 unchanged presentations. A rebuilt equal group cannot false-hit through address reuse. Transform, filter, asset replacement, reload, scene pop, target reset and eviction match uncached output. Release dead groups and cap live bytes. |
| S23.04 | Compare off/on under retained, one-shot and changing groups. Keep the optimization only if the repeatable benefit exceeds maintenance cost. | Record hit rates, compile time, bytes copied, resident cost and dynamic-path overhead. If no gain, retain proven buffer improvements and document the rejected prototype. |

**Handoff** — P04 measures automatic benefits without game API changes. No structural hashing of the full tree every frame.

## S24 · Resource residency under pressure

| Ticket | Work | Acceptance |
|---|---|---|
| S24.01 | Inventory steady and peak bytes per asset class. Separate source data required for recovery from disposable derivatives. Establish configurable test budgets and platform defaults from traces. | Report peak overlap during activation, filtering and reset. Verify single ownership and count pinned over-budget resources separately. No guessed universal device budget. |
| S24.02 | Bound SDLAudio pitch variants by bytes and recent use. Protect active mixer channels, handle queued audio separately and retire finished chunks safely. | Sweep supported pitches across multiple sounds under an artificially small budget. No active sample is freed or cut short. After playback stops evictable bytes return within budget. Repeat scene changes, mute, suspend and resume. |
| S24.03 | Bound disposable filtered textures and reconstructible previews. Handle low-memory notification where available. Keep active captures and durable images intact. | Alternate filters, browse previews, cancel export and force eviction/reset over 100 cycles. Compare pixels after recreation. No missing files, stale handles or rising live-resource counts after equivalent cycles. |
| S24.04 | Decide on lazy source residency from the inventory. Prototype only for proven large cold assets. Measure decode, first use, repeat visits and transition stalls. | Ship only if peak/steady memory falls without missing frames, recurring decode churn or a material p95 transition regression. Otherwise keep eager source loading and report the limiting resources. |

**Handoff** — P05 exercises the stock policy. No script unload or prefetch API. Expose budget overrides to test tooling only.

## S25 · Idle power and presentation cadence

| Ticket | Work | Acceptance |
|---|---|---|
| S25.01 | Trace input, simulation, view, presentation and sleep separately. Pace unthrottled software fallback. Avoid redundant views between ticks when no redraw is required. Respect browser scheduling. | Fake-clock tests at 30/60/90/120 Hz preserve fixed ticks and avoid spin. Resize, redraw requests, focus, pending capture and device reset still present. No duplicate or lost input edges. |
| S25.02 | Preserve existing unfocused policy, audio and lifecycle behaviour. Wake for input, pending platform work and scheduled presentations. | Check drag, controller wake, hidden then focused, minimized, background, restoration and long stalls. No background catch-up bursts or stuck gestures. Measure wake-to-present at p95 against stock 60 Hz. |
| S25.03 | Compare automatic behaviour with experimental foreground caps of 15, 30 and 60. Evaluate moving, stationary and update-heavy scenes at equal wall time. | Record CPU seconds, energy where available, view calls, frame intervals, audio timing and missed input. Fewer presentations must actually reduce view work. A slower render rate must preserve fixed simulation and clock semantics. |
| S25.04 | Conditional. Only if the engine cannot infer acceptable cadence and P06 shows useful savings, specify a scene-local maximum such as (window/fps 30) with :auto reset. Reuse existing policy machinery. | Document valid values, precedence, default, scene transition and reload behaviour. Interactive wake bypasses the idle delay. If the experiment fails, close with measurements and no new API. |

**Handoff** — P06 first validates automatic behaviour. Exchange experimental results before accepting any new control.

## S25B · Scene-local presentation limits

P06 kept automatic pacing because stock players lacked a foreground control. Authorize the optional API so P06B can measure idle animation on a stock player. See the [handoff](S25B_HANDOFF.md).

| Ticket | Work | Acceptance |
|---|---|---|
| S25B.01 | Add `(window/fps 15)`, `30`, `60` and `:auto` using the scene VM and presentation scheduler. | Default automatic. Validate calls, report support on SDL players and reject missing requirements. |
| S25B.02 | Preserve simulation, audio, input and lifecycle. | Test fixed clocks, first input and its consuming tick, redraw and capture, focus precedence, scene changes and reload. |
| S25B.03 | Exercise the actual player at equal wall time with moving, stationary and update-heavy scenes. | Compare CPU, calls, intervals and state. Check browser scheduling and available mobile builds. Record unverified device results. |
| S25B.04 | Publish the contract and a neutral example. | P06B can compare automatic, 60, 30 and 15 on stock builds and return energy, animation quality and wake measurements before S26. |

## S26 · Decide whether a cached view is worth exposing

**First deliverable is a decision.** Use the retained-group results from S23 and the energy evidence from S25B and P06B. Skip implementation if existing techniques meet budgets or no significant repeated view work remains.

| Ticket | Work | Acceptance |
|---|---|---|
| S26.01 | Compare no cache, retained immutable data, compiled blocks and a bounded texture prototype on two distinct neutral workloads. Include sparse, rapidly changing and transformed controls. | Publish CPU, submission, resident bytes, hit rates, rebuild spikes and pixel comparisons. Proceed only for repeatable gains on at least two workloads with an identified consumer need that automatic reuse cannot address. |
| S26.02 | Conditional. Specify lazy (cache-view :background key body) semantics, identity per scene and call site, repeated instances, immutable keys and a pure drawing subset. Keep storage strategy engine-owned. | A hit skips body evaluation. A changed key rebuilds immediately. Define rejection or bypass for effects, random/time/input reads, captures and unstable handles. No cache hit may suppress game side effects. If purity cannot be enforced safely, defer the API. |
| S26.03 | Conditional. Bound cache memory, invalidate on relevant generation changes, handle unsupported targets and provide a development bypass/comparison mode. | Forced eviction every frame, disabled cache, reload, nested transforms, lighting, transparency and device loss match uncached reference pixels and state. No retained closures or abandoned scenes. A deliberate incomplete key is caught by comparison mode. |

**Handoff** — Record adopt, defer or reject and why. P07 is skipped if no interface ships. No separate invalidation or garbage-collection API.

## S27 · Platform qualification and release decision

| Ticket | Work | Acceptance |
|---|---|---|
| S27.01 | Build an immutable candidate with required media and verify manifests. Run Mac pinned snapshots, Windows full-media platform and export tests, Linux GIO variants and current Chromium player. | Per-target evidence includes actual linked features, installer or package, source identity and smoke result. Verify non-ASCII paths, file cancellation, offline restart, context loss and portal failure. |
| S27.02 | Produce a device-capable iOS build path alongside simulator export and an optimized Android install. Check signing prerequisites, native library compatibility including a 16 KiB Android target, and lifecycle. | Report physical iPhone and lower-memory Android results separately from simulator/emulator. Exercise interruptions, touch cancellation, audio, haptics, save and recovery. No credentials in source. Missing signing or hardware remains an explicit gap. |
| S27.03 | Exercise Steam Deck separately from desktop Linux. Run controller, touch, fullscreen, focus, suspension across date rollover and missing portal flows. | Verify letterbox mapping at 1280×800 with a 640×360 scene, edge input, wake and controller-only completion. Identify native Linux versus compatibility-layer results. |
| S27.04 | Run paired 30-minute idle and interaction loops on physical phones. Fix brightness, refresh policy, audio, connectivity, starting thermal state and build mode. Record method, OS, energy or power, CPU, frame tails, live memory and thermal changes. | Compare equivalent repeated cycles after warm-up. Investigate rising retained bytes, thermal throttling or frame regressions. Publish per-platform pass, failed or unverified with blockers and retest steps. No battery claim based solely on desktop CPU or simulator results. |

**Exit** — P08 owns the private title decision. An unverified target cannot be described as ready. No publishing or external distribution is part of these sprints.
