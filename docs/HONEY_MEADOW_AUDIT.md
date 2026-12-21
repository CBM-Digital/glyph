# Glyph performance and portability for Honey Meadow

Glyph 6816381 · Honey Meadow a63d24b2 · Apple M1 arm64 · AppleClang 21 · Release

**7/10 for this game today.** I would keep Glyph. Its fixed-step tests, save recovery, input handling and sprite pipeline fit a wordless daily puzzle game well. The biggest costs come from re-describing static pixels and keeping assets ready. A new language runtime would leave both problems largely intact. I rate the authoring and testing fit 9/10, runtime efficiency 7/10, diagnostic reliability 6/10 and seven-platform release readiness 5/10. These are engineering judgments, rounded and weighted toward the actual game.

## Where the frame goes

I ran a temporary C++ harness linked against the Release glyph_script library. It used a fresh schema-aware profile, the live local clock, 6,000 fixed steps at 60 Hz and one renderView per step. At steps 1990, 2000 and 4000 it pressed and released at (280,316), (280,316) and (504,180) in game coordinates. The first tap wakes the HUD. I verified :hostGate was :none at sample points and checked :page throughout. Timings exclude loading, draw submission, presentation, audio output, frame teardown and GPU execution. They include instrumentation. Warm windows were [120,1989), [2120,4000) and [4120,6000). These are idle views of one day's boards. They do not predict the worst special puzzle or a full album.

| Screen | Update | View | Compile | Total median | Total p95 | Total p99 | Commands | new calls | Requested bytes/frame |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Meadow | 0.944 | 0.458 | 0.154 | 1.573 | 2.378 | 2.802 | 242 | 3,146 | 467,740 |
| Chooser | 0.219 | 0.320 | 0.420 | 0.987 | 1.309 | 1.535 | 1,288 | 1,429 | 1,598,220 |
| Hard puzzle | 0.297 | 2.839 | 0.660 | 3.818 | 5.195 | 6.236 | 1,505 | 9,711 | 2,754,672 |

Milliseconds, independently calculated medians. At 60 Hz the median stage totals consume roughly 9%, 6% and 23% of a single core's time respectively. None of those warm samples exceeded 16.67 ms. First update plus view and compile took 35.9 ms, excluding bundle load. The whole harness consumed 13.72 s user and 0.28 s system for 100 simulated seconds. The variation across runs warrants measuring on target hardware.

**Cache the ruling first.** Honey Meadow scenes/ui/presentation/book.glyph lines 13–35 emit two rectangles per half-unit of diagonal height, and check shared edges again on each view. In a separate copy I replaced only book-ruling with an empty group. Hard puzzle median fell to 0.500 ms, p95 to 0.727 ms, commands to 79, requests to 2,287 and bytes to 328,468. This removes visible art and sets an upper bound on savings. Keep the final pixels identical by caching one transparent ruling layer per active board at the art resolution, below inspection and flowers. Invalidate on geometry, scale, art reload and renderer reset. Pan the layer with the board. Compare pixel snapshots before shipping. Try caching edge spans in script first if a renderer feature is too expensive. Measure the chooser separately, since this experiment left its 1,288 commands intact.

## Memory and lifetime

- Peak RSS was 95.6 MiB for the instrumented headless game and 262.8 MiB for a separate 600-present SDL run using dummy video and audio. The latter used 5.15 user and 0.48 system seconds in 11.30 seconds elapsed. These are process peaks with different workloads. Neither isolates VM heap or describes GPU memory. The hard board requests about 158 MiB/s at 60 Hz through ordinary C++ new. That is allocation traffic, most of which can be reused. Counts follow tests/benchmarks/Allocations.cpp and omit direct malloc, aligned allocation and SDL internals.
- macOS leaks --atExit reported zero leaked bytes for a separate 6,000-step gameplay run and 300 SDL presentations. The tool warned about restricted process inspection. Exit scans cannot rule out reachable caches, device resources, repeated reloads or long-session growth.
- **Confirmed headless retention.** src/audio/AudioSystem.cpp appends commands until flush. src/app/Main.cpp lines 100–112 and 136–141 never drain them. One music/stop per frame for 500,000 frames raised --profile peak RSS from 13.6 to 33.2 MiB. At one million updates --run retained exactly one million commands and peaked at 52.6 versus 13.4 MiB. SDL drains in advanceSimulation. Flush after each profiled update. Preserve the documented --run transcript via an explicit history option or streaming summary. Add a bounded-queue regression.
- **Profiling trap.** The default shell's generic profile sent this game to :hostGate :recovery in the initial probe. --profile does not open a schema-aware save or identify the page. Add disposable profile, seed, clock, scripted input and expected-page checks. Never point a benchmark at a player's garden.
- **Web teardown risk.** src/platform/WebApp.cpp registers a once-only context-loss callback outside platform/web/lifecycle.js's abort controller. A normal stop leaves it attached to a reused canvas until context loss or canvas collection. Tie it to teardown and test repeated start/stop on one canvas. A retained listener is plausible here. Whole-module growth was not measured.
- **Asset pressure.** SDLResources.cpp keeps decoded CPU pixels for device recovery in addition to textures. Switching non-tint filters can transform and upload an entire atlas again. SDLAudio.cpp lines 252–284 retains resampled PCM by asset and rounded pitch until asset clear. Honey Meadow already limits musical pitches. Instrument resident bytes per atlas, pitch and album preview, then set budgets from low-memory devices. Keep the recovery path.
- **Frame pacing.** SDLDesktopApp.cpp requests vsync on the accelerated path. The software fallback has no explicit cap when focused, and SDLLifecycle.cpp limits only selected unfocused presentations. A fast backend can rebuild unchanged views faster than the 60 Hz simulation. Measure actual presentation rate, cap the unpaced path and test 60/90/120 Hz with audio and pointer latency.

## Language and engine comparison

The Dots workload filters 180 values through a callback, maps 120 and constructs 120 rectangle records. I measured Glyph's existing benchmark and similar dynamic implementations locally. The peers build plain dictionaries or objects and verify count and first x. They skip Glyph's group, clear, validation and draw compiler. The numbers describe this particular program and runtime configuration. They cannot establish an engine-wide speed ranking.

| Implementation | Approximate ms/iteration | Peak process RSS MiB |
|---|---:|---:|
| Node 26.13 JavaScript | 0.020 | 54.7 |
| CPython 3.15.2 | 0.102 | 13.6 |
| Glyph update and view | 0.281 | 14.1 including compiler |
| Glyph including compiler | 0.315 | same process |
| Godot 4.2.1 headless GDScript | 0.342 | 363.3 |

Median of three run medians for Glyph, JS and Python, dropping the first 120 Glyph frames or first peer batch. Godot used one installed editor binary, median of five warm batches. Peak RSS includes runtime startup and libraries and was sampled separately for the first three runtimes. Godot includes editor overhead and is not an exported release build. Glyph's actual Dots allocation count was 279 requests and 180,688 bytes per frame. The repository's earlier [paired measurements](../tests/benchmarks/README.md) recorded 0.207 ms native, 0.241 ms Chromium native Wasm exceptions and 1.407 ms compatibility exceptions. Keep the native exception path where supported. Machine load and measurement method matter.

## Platform review

The four setup checks passed against Honey Meadow's pin and requirements. They verify prerequisites and declared features. Only macOS was freshly compiled. Local build/glyph reported ed86632 and build/web reported b1aacad, both rejected by doctor --built against 6816381. The game launcher uses that stale desktop binary. The existing playtest manifest also pins b1aacad. Keep historical releases pinned and rebuild development players before comparing.

| Target | Evidence and priority |
|---|---|
| iPhone | Both package_ios.py paths target the arm64 simulator. A signed device archive and physical testing remain outstanding. Check background during a save, memory pressure with album open, safe areas, haptics, and return from Share. |
| Android | The game wrapper builds a local arm64 APK. Glyph also accepts x86_64. Verify release signing, native library packaging and installation on physical devices, including a 16 KiB page-size device. Test Back during drag, activity recreation and audio resume. No APK was installed in this audit. |
| Chrome | Existing 0.2.65 site passed check_web_garden.py in disposable headless Chromium at 844×390 and 390×844 with touch. This is an older player. Repeat on the current pin, including offline restart, two-tab contention, album quota and context loss. WebApp currently terminates on context loss. |
| Mac | Fresh Release with required media passed 18/18 CTests. Default host SDL differed at demo_initial (212,109). Use GLYPH_SNAPSHOT_SDL_DIR for that test only. Forcing the pinned library on the entire suite broke two other tests. AppleExport.mm:81 also uses deprecated allowedFileTypes. |
| Windows | CMake enables WinRT Share only under MSVC. File Save As is separate. The full-media CI stage builds platform tests but selects only glyph_export_tests with ctest, plus a conditional dialog test. Run the full player suite and test a packaged installation under a non-ASCII user path. |
| Linux | CMake generates pngExport capability from SDL presence before checking optional GIO, so a no-GIO build can advertise export without a bridge. LinuxExport.cpp uses synchronous 1.5 s portal calls on preparation and rechecks on activation. Move capability checks off the frame path and test missing or stalled portals under X11 and Wayland. |
| Steam Deck | Linux code is a starting point. No dedicated game packaging or hardware verification found. At integer 2× scale 640×360 becomes 1280×720 with 40 pixels above and below on a 1280×800 target. Verify touch mapping at those borders, controller-only play through photo handoff, suspend across midnight and recovery with no portal. |

## Next release priorities

1. Rebuild pinned players, enforce revision checks in the review launcher and add the real gameplay benchmark with explicit page assertions.
2. Cache board ruling and measure the chooser. Track p95 frame time, commands and allocation bytes on the largest daily and special boards. Prefer this over a VM rewrite.
3. Fix headless queue retention, web teardown and Linux capability reporting. Exercise repeated album open, photograph, discard, share, cancel, reload and background cycles for 30 minutes. Track post-cycle live heap, textures, PCM and browser memory separately.
4. Turn the wordless game's existing deterministic tests into visual release checks for a returning garden, a dense board, a full album and recovery screens. Prioritize a real iPhone and a lower-memory Android phone before adding storefronts. Keep native save paths isolated per title when packaging Windows and Linux. The generic SDL launcher defaults to Glyph/Arcade/profile.glyphdata.
