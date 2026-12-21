# Glyph engine sprint plan

Continue with [S17–S27 · Performance and mobile](PERFORMANCE_SPRINTS.md) for profiling, pixel rendering, memory, frame pacing and platform qualification.

Baseline commit `d690eca` fixes the five reproduced defects. Keep its regression tests. This plan covers the six remaining design problems and eight cross-subsystem invariants from the review.

**One sprint is one agent chat.** Start a fresh chat for each numbered sprint. The numbered steps within a sprint are its intended small commits, in order. Each commit should build and pass the affected tests. Reproduce failures locally first, then commit the failing case together with its fix. Keep mechanical moves separate from behavior changes. Stop after the sprint and report commit hashes, tests run, untested targets and any changed interface the next sprint needs.

## Scheduling

Each row is a safe parallel batch. Read the dependency column for the minimum prerequisites. A sprint can start early once those commits land and its files are free. Use a separate worktree, `codex/sNN-short-name` branch and build directory per simultaneous chat. Merge prerequisites into each dependent branch first. Only one chat at a time should edit the SDL coordinator, shared CMake targets or a given test file. If two branches need the same file, serialize the integration edits. Keep this plan read-only during parallel work.

| Batch | Chats that can run together | Required predecessors | Milestone |
|---|---|---|---|
| 1 | S01, S02, S03, S04 | None | Persistence, lifetime, dispatch compatibility and controller coverage |
| 1b | S02b | S02 | Release local collection closures before Batch 2 |
| 2 | S05, S06, S07, S09 | S05 after S01, S06 after S02b and S03, S07 after S04, S09 independent | Reload API, explicit dispatch and SDL test boundary |
| 3 | S08 | S05, S07 and S09 | One pause policy and a standalone batching harness |
| 4 | S10, S11 | S10 after S06, S08 and S09, S11 after S05 and S08 | Fixed-step transitions and reload controls |
| 5 | S12 | S10 and S11 | SDL and runner parity |
| 6 | S13 | S12 | Input and lifecycle separated |
| 7 | S14 | S13 | Audio and haptics separated |
| 8 | S15 | S14 | Capture and export separated |
| 9 | S16 | S15 | Rendering and resource ownership separated |

The long path runs through the SDL adapter. S13–S16 share the coordinator, platform test setup and build lists. Keep them sequential even if individual helpers look independent. S10 owns the shell and runner, S11 owns the SDL reload command. S11 must use the S05 API without changing it. S12 joins those branches. S09 can run as early as batch 1 if another chat is available. It uses the existing runtime test executable. S09 lands before S08 because both touch RuntimeShellTests.cpp. No concurrent SDL edits are needed.

## How to run a sprint

Give the agent this prompt with the sprint number substituted.

> Read docs/ENGINE_SPRINTS.md and implement only sprint SNN. Check the prerequisite commits and current source first. Follow its numbered commit sequence, making small local commits on your sprint branch. Preserve unrelated work. Run the focused tests after each commit and the full configured suite before handoff. Report commit hashes, observed results, gaps and downstream interface changes. Do not push or start another sprint.

Use the project's normal build options for the target under test. For a fresh desktop worktree run the following from the repository root.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 4
ctest --test-dir build -N
ctest --test-dir build --output-on-failure
```

Use `ctest --test-dir build -R 'glyph_(game|runtime)_tests' --output-on-failure` for a focused run, adjusting the expression per sprint. Confirm the targets exist. A missing SDL suite is a coverage gap. Run suites that share fixed temporary paths, including the arcade profile tests, one worktree at a time or give each a separate temporary directory. Rebuild and run all configured tests on the merged batch. For SDL changes, also run the affected platform build or CI job where available. Record skipped targets explicitly. Do not regenerate snapshots to hide behavioral changes.

## Sprint briefs

### S01 · Save and recovery invariants

Own `tests/game/ArcadePlayTests.cpp` and profile fixtures. Focus on `glyph_arcade_tests`.

1. Add a deterministic plain-data generator with a fixed seed and bounded cases. Round-trip scalars, escapes, nested vectors and maps through a fresh interner. Compare by meaning across different symbol orders.
2. Exercise disk reopen for accepted values, independent primary and backup reads, and both sides of the depth and encoded-size limits. Preserve the existing schema, damage and future-version cases.
3. Inject a failed primary replacement and a failed backup publication. Check returned status, notifications, previous bytes and restart behavior against the documented commit point. Isolate temporary files per run.

Done when a successful primary commit always reopens, a rejected write preserves the last good record, and a secondary failure never reports an already committed debit as failed. Keep large boundary cases out of the random loop.

### S02 · Closure lifetime under repeated updates

Own `tests/script/ScriptCoreTests.cpp`. Focus on `glyph_script_tests`.

1. Exercise aliased, recursive and returned closures for thousands of calls in one live VM. Check frame release after warm-up using weak references or stable owner counts. Keep a live escaped reader as a positive control.
2. Add scope reuse, shadowing and exception-unwind cases. Verify one reader survives later calls and is reclaimed when its last external reference is dropped.

Done when temporary scopes do not accumulate and captured values stay correct. Avoid RSS thresholds in CI. If a distinct cycle through collections is found, record the minimal case and scope a separate fix before expanding into a general collector.

### S02b · Collection closure ownership

Own `src/script/Env.cpp`, the value representation and `tests/script/ScriptCoreTests.cpp`. Complete before Batch 2.

1. Reproduce the retained frame in `(let [f (fn [] 1) v [f]] 0)`. Extend the local self-binding rule to functions nested in vectors and maps, preserving immutable sharing and unrelated captures.
2. Exercise repeated calls, aliases, nested and escaped collections, recursion and exceptions. Verify a returned reader remains callable after scope exit and its last reference releases the frame. Avoid walking plain collection trees on every lookup.

Done when the live VM returns to its baseline owner count and escaped readers still work. Run the script suite and full desktop suite.

### S03 · Explicit native names and compatibility inventory

Own native registrations in `src/script/Native.cpp`, a new dispatch fixture under `tests/runner`, and the language usage notes. Coordinate with S02 by leaving its C++ test file untouched.

1. Inventory scripts, examples and test fixtures that rely on shadowed native names. Include the two-argument game `update` and the collection operation `(update state :x + 1)`. Record actual collisions and which callers depend on fallback.
2. Add explicit names for the affected natives, starting with `core/update`. Preserve current calls during this sprint. Test the explicit name directly and through a local alias with a game function of the same short name.
3. Document the compatibility window and migration examples. Confirm the fixture runs in the registered runner or CLI suite.

Done when every observed fallback dependency has an explicit spelling and the existing games still load unchanged.

### S04 · Controller selection and failover

Own the controller paths in `src/platform/SDLDesktopApp.cpp` and `tests/platform/SDLInputTests.cpp`. Focus on `glyph_platform_tests`.

1. Centralize selection of the first usable SDL controller and record its instance ID. Distinguish device indices on addition from instance IDs on removal and input.
2. Filter axis, button and pause events by the active ID. Route rumble to the same controller. Use two virtual devices to prove inactive input and disconnects do not affect gameplay.
3. On active disconnect, cancel rumble, clear stale controls, preserve the current disconnect pause policy and scan for an already-connected replacement. Test replacement, reconnect, failed open and no-device cases.

Done when gameplay and feedback follow one device. Use synthetic events for builds lacking virtual rumble support. Keep the existing browser device fallback intact and run `node tests/web/haptics.mjs`.

### S05 · Transactional state migration and reset API

Own `GameHost`, `RuntimeShell`, game metadata and `tests/game/GameHostTests.cpp`. Focus on game and runtime tests. This is the contract S11 will consume.

1. Add explicit preserve and reset reload modes to the host and shell. Preserve is the default. Reset recompiles the current scene even without a timestamp change, uses its initial state and clears stale gameplay edges. Keep persistent progress, scene depth, focus and pause ownership intact.
2. Add an optional game metadata hook, proposed as `:migrate`, taking remapped old state and candidate initial state and returning replacement state. Run it in the candidate before publication, skip it on reset, and retain the existing schema and game-ID restart checks. Test adding a field, removing a field, no hook and invalid arity.
3. Test missing includes, invalid manifests, migration exceptions and failed profile commits. Compare the old state, next random draw, save bytes, notifications, queued audio, navigation, haptics and input against a control host. Verify successful reload retains held controls, queued press/release order, pointer contacts and axes across different symbol IDs.

Done when rejection leaves the live game playable and accepted migrations publish once. Keep the candidate isolated through the hook, including profile access. Document the chosen reset behavior for random state and pending effects.

### S06 · Predictable function dispatch

Own `src/script/VM.*`, affected scripts, language tests and usage notes. Focus on script, game, arcade, runner and CLI tests.

1. Migrate repository callers identified in S03 to explicit native names. Keep short native names usable when unshadowed. Check generated examples and inline test sources as well as game files.
2. Make lexical resolution consistent for direct calls, aliases and higher-order arguments. Remove implicit wrong-arity fallback in strict mode. Test local and global shadowing, recursion, variadic natives and ordinary arity diagnostics.
3. Preserve a documented compatibility path for existing external games that rely on fallback. Emit a bounded diagnostic with the replacement spelling. Keep legacy behavior as the default until a separately announced breaking release. Document how to select strict mode and test both modes.

Done when strict dispatch depends on the resolved callable, repository games run in strict mode, and old projects have a tested migration path. No default language break in this sprint.

### S07 · SDL module and test boundary

Own shared SDL build wiring, internal declarations and platform test includes. Behavior stays unchanged.

1. Inventory the state and functions used by `SDLInputTests.cpp` and its included software-frame, preview and image helpers. Introduce a private platform header for the smallest testable interface and shared types.
2. Replace the test's direct inclusion of `SDLDesktopApp.cpp` with compiled code and explicit declarations. Preserve the real event adapter, feature flags, platform stubs and native linkage.
3. Centralize the shared SDL source list in CMake. Check desktop, web, Android, iOS and platform tests consume the appropriate sources without duplicate symbols. Check packaging scripts for separately enumerated sources.

Done when the platform, software-frame and pixel-lighting suites exercise the compiled implementation and later extractions can add one source to the shared list. Keep the public SDL session API stable.

### S08 · One pause policy across the scene stack

Own `RuntimeShell`, `GameHost`, lifecycle calls and runtime pause tests. Focus on runtime, game and platform suites.

1. Add a scene-stack matrix covering push and pop while paused, resume in a child then pop, repeated pause/resume, and returning to a previously paused parent. Assert actual tick counts and audio state.
2. Make the shell own pause intent and reconcile the active host on every activation, including the unpaused case. Make the host the only layer updating its logical audio and gameplay input on a pause transition. Remove duplicate audio calls.
3. Verify background, user pause and focus changes remain independent. Exercise game-owned suspend, reset while paused and exactly-once native mute/resume transitions with a test double.

Done when inactive scenes do not advance and every activated scene agrees with the shell. Preserve the existing ability to process explicit queued navigation while paused.

### S09 · Fixed-step comparison harness

Own a new helper under `tests/runtime` and its registration in `RuntimeShellTests.cpp`. No platform or production edits.

1. Build a deterministic fixture with fixed seed, simple scenes, tick-indexed inputs and observable state, tick count, audio and profile effects. Normalize names across VMs.
2. Compare one 50 ms frame with three 1/60 s frames, plus fractional carry and zero-tick frames. Cover held actions, queued taps and no-input runs. Keep these baseline cases free of navigation.
3. Add a reusable trace comparison that reports the first divergent tick. Include a subsequent tick to reveal lost or duplicated remainder. Document which events must be queued before the batch.

Done when equivalent elapsed time and input schedules agree independently of presentation frequency. Compare simulation effects separately from intentionally coalesced presentation effects.

### S10 · Navigation at fixed-step boundaries

Own `GameInstance`, `GameHost`, `NavigationSystem`, `RuntimeShell`, `TestRunner.cpp` and runtime tests. Leave SDL integration to S12.

1. Extract one fixed update. Give the shell a single elapsed-time accumulator across scene changes. Keep the standalone host tick API for existing callers and test that each path accumulates exactly once.
2. Define one transition request per tick. The first request wins, additional requests produce an actionable diagnostic, and invalid targets or a root pop consume their request without changing scenes. Test push/push, push/pop, invalid-first and root cases. Preserve explicit paused navigation.
3. Expose one shell stepping path with hooks for outgoing effects and scene activation. Run navigation between updates and advance the new scene with remaining time. Move the runner to this path and use S09 to prove a transition on tick one of three yields one old-scene update and two new-scene updates.

Done when elapsed time, input edges, random draws, profile writes and transition order agree for batched and split frames. Keep the existing SDL entry point operational until S12. Do not retain references to popped hosts.

### S11 · Reload-with-reset controls

Own the SDL reload handler, its platform tests and usage notes. Consume S05's public API. Leave shell implementation to S10.

1. Choose an unused desktop shortcut after checking current bindings. Gate it behind development reload support, ignore repeats and route it through the same reload handler as file watching.
2. Reuse successful activation work for title, logical size, assets and feedback cancellation. Test a reset without a file change, a paused reset, and a failed compile followed by recovery.
3. Document migration, ordinary reload, reset, the shortcut, and what happens to saves and random state. Include a small compatible state evolution example.

Done when developers can recover from incompatible live state without editing the file again or losing progress.

### S12 · SDL and headless simulation parity

Own the SDL frame coordinator, runner integration tests and shared fixture adapters. Join S10 and S11.

1. Drive SDL through S10's fixed-step path. Drain outgoing effects while the old host is alive, activate resources and clear stale controls before the next tick, and render only the final scene. Preserve the frame-time cap and suspended-frame behavior.
2. Run the same scripted scenario through the real runner and the display-free SDL adapter with an injected clock. Compare tick traces for push, pop, failed navigation, multiple requests, pause and catch-up. Include a save and an audible command on the transition tick.
3. Remove obsolete frame-end navigation and duplicate accumulator paths. Verify no-tick frames, a manual pop from the pause UI, and recovery after an activation failure. Update timing documentation.

Done when a slow frame cannot give the departing game an extra update, duplicate a save or lose an outgoing effect. Run runner, CLI, runtime, platform and software-frame tests.

### S13 · Extract input routing and lifecycle

Own SDL input and lifecycle modules and their private state.

1. Move keyboard, mouse, touch and controller routing into an input module. Preserve S04 selection and pointer coordinate mapping.
2. Move focus, visibility, suspension, pause reasons and presentation pacing into a lifecycle module. Keep S08 policy in the shell and host.
3. Narrow the coordinator calls and rerun synthetic event, focus, pause and parity cases. Verify input cancellation and first-foreground-tick suspend delivery.

Done when the frame loop delegates event translation and lifecycle decisions without changed game behavior.

### S14 · Extract audio and haptics

1. Move audio device, mixer, queued fallback and mute state into an SDL audio module. Test pause/resume, focus mute and cleanup.
2. Move pulse routing and cancellation into a feedback module using the active controller supplied by S13. Cover controller and device fallback, replacement and cancellation on blur, navigation, reload and shutdown.
3. Verify outgoing effect order against S12 and run virtual controller and browser haptics tests. Keep native platform bridges intact.

Done when the coordinator schedules output and the output modules own device operations and cleanup.

### S15 · Extract capture and export

1. Move PNG requests, pointer arming and result delivery into a capture module. Preserve user-gesture timing and cancellation.
2. Separate asynchronous export handoff and private image binding from frame orchestration. Test a scene change or reload with a pending handoff and a pinned image.
3. Verify cleanup on success, failure and shutdown. Run export, private image, software-frame and supported platform handoff tests.

Done when a late result cannot mutate the wrong scene and pinned frames survive until their final consumer releases them.

### S16 · Extract presentation and resource lifetime

1. Move draw-command rendering, text, diagnostics and viewport transforms into a presentation module. Preserve draw order and coordinate mapping.
2. Move texture, font and render-target ownership behind explicit load, activation and release operations. Exercise repeated reload, resize, push/pop and shutdown.
3. Remove obsolete shared fields and includes. Run all configured tests, compare visual snapshots and software frames, and check the available desktop, web and mobile builds. Record outstanding platform checks.

Done when the SDL coordinator visibly sequences events, simulation, transitions, output and presentation, while each module owns its resources. No visual baseline changes are expected.

## Coverage checklist

| Original concern | Responsible sprints | Proof |
|---|---|---|
| 2.1 Navigation discards commands and timing differs | S09, S10, S12 | Conflicts diagnosed and tick traces match |
| 2.2 Native fallback on wrong arity | S03, S06 | Direct, aliased and higher-order calls covered |
| 2.3 SDL responsibilities | S07, S13–S16 | Compiled adapter tests and separate owners |
| 2.4 Controller selection | S04, S14 | Two-device input and rumble tests |
| 2.5 Reload compatibility | S05, S11 | Preserve, migrate, reset and rollback cases |
| 2.6 Duplicate pause ownership | S08, S13, S14 | Transition counts and restored scene state |
| C1 Rejected reload | S05, S11 | Live effects, disk and input unchanged |
| C2 Successful reload | S05 | Existing controls retain their meaning |
| C3 Profile round trip | S01 | Reopen both copies independently |
| C4 Protected profile write | S01 | Invalid writes preserve valid bytes |
| C5 Closure lifetime | S02, S02b | Stable ownership while the VM runs |
| C6 Frame batching | S09, S10 | 50 ms equals three ticks with remainder preserved |
| C7 Navigation timing | S10, S12 | Runner and real SDL adapter agree |
| C8 Scene stack pause | S08, S12 | Returning scene resumes or stays paused correctly |
