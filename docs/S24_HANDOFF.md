# S24 handoff to P05

Use the stock SDL player. No script changes, capabilities, manual cache controls, save migration or consumer dispatch. P05 should run the commands below, then independently compare private scene transitions, sound overlap and gallery browsing with the same renderer and device. Check real memory warnings on target phones. Keep private captures local.

## Decisions and inventory

**S24.01 · 7939c8f** used the [two-tone fixture](../tests/platform/residency.glyph), [contact sheet](../examples/image-previews/game.glyph) and [inventory test](../tests/platform/Inventory.h). The original cache held 750 variants totaling 13,361,616 bytes after playback stopped. The original filter policy retained one upload per touched sprite and every live preview could keep its upload. Reproduce the audio baseline with the first ticket's adapter and `--residency`.

The following are payload bytes from independent fixtures. Texture sizes estimate RGBA storage. Peak overlap includes calculated simultaneous buffers at allocation sites. Driver padding, mixer internals, allocator overhead, stream decoder storage and process footprint are outside these sums. Use the existing [resource inventory](BENCHMARKS.md#find-cpu-and-memory-costs) for additional classes such as masks, labels and color maps. They were absent in the steady benchmark.

| Owner | Steady or held | Peak and recovery |
|---|---:|---|
| Benchmark tile | 24 CPU + 24 base upload | Keep CPU for device loss. Base reuploads on demand. |
| Tile filter | 24 | 72 during replacement including old, shifted CPU and new upload. Reset drops both sprite uploads, leaving 24 CPU. |
| Benchmark target | 230,400 | One 320×180 capture. Renderer reset invalidates it. |
| Benchmark queued source | 48,000 | One float stereo tone. Benchmark drains without playback. A separate queued test holds 96,000 across two sources, plus 192,000 scaled and up to 192,000 queued at quarter speed. |
| Mixer sources | 48,000 | During reactivation 96,000 more bytes belong to one retiring voice. The second tone also overlaps 48,000 temporary float bytes during conversion, giving 192,000 including the retiring sample. |
| Mixer pitch | 0 after halt and drain in the measured 12,000-byte test | Seven distinct slow voices can pin up to 672,000 on this fixture. A miss can temporarily add one 96,000-byte chunk before trimming. Active and retiring owners are counted separately. |
| Two 640×360 sprites | 1,843,200 CPU + 1,843,200 base | Filter uploads fall from 1,843,200 to 921,600 after trim. A shifted buffer overlaps the second admission for another 921,600. Device reset leaves CPU sources only. |
| Five preview snapshots | 392,832 CPU + 392,832 uploaded | Pressure removes uploads. A preview may outlive its original file or capture, so the existing eight-handle limit and 320×180 maximum bound CPU snapshots to 1,843,200 per scene. |
| Gallery image and captures | 921,600 per full image or target | Two capture slots can overlap. PNG preparation owns a separate 921,600 source until cancellation in the test. Pressure preserves live slots and full pixels. Both reset paths discard invalid handles and require recreation from saved IDs or a fresh frame. |

All SDL builds use the same reference working sets until physical traces justify different tuning. These are cache allowances, not estimates of available device RAM. The mixer allowance covers seven reserved-for-effects positions at the reference tone's slowest pitch, the filter allowance covers one gallery-sized RGBA layer and the preview allowance fits the measured five cards. Only adapter tests override `pitchBudget`, `filterBudget` and `previewBudget`. There is no mixer cache on queued builds.

**S24.02 · b040473** tracks exact play order even within one frame. After channel assignment and on subsequent audio processing, the main thread skips playing or paused chunks and evicts idle chunks until within budget or only pins remain. Scene changes transfer surviving samples to the finishing list. Draining releases them after the last channel ends. The sweep covers 0.25–4.00 by hundredths for both sounds. The unchanged-rate source bypasses caching. Tests also cover same-frame reuse, three paused and muted activations with natural completion, and queued copy and mute behavior. The queue retains its existing playback semantics and has no new backlog limit.

**S24.03 · fb3a8b3** trims filters after copying and previews after presentation, using last presentation for recency. A single oversized filter can require rebuilding on the next draw. Up to eight preview uploads may coexist within a presentation. SDL_APP_LOWMEMORY trims all three disposable caches on the event thread while respecting active channels. The software test alternates both reset types over 100 cycles, checks manifest and handle validity, prepares and cancels PNG, compares full readbacks after pressure with one-byte allowances, and checks equivalent inventory counts. No golden changes.

**S24.04 · 221536b** keeps eager sources. Both the tile and the tone had 1,320 accesses in 1,320 frames. Median reported decode times across candidate runs were 0.171 and 0.163 ms respectively. The filter missed twice with 1,318 hits. Three mixer reactivations took 0.380, 0.408 and 0.436 ms. This small sample does not establish a transition percentile. The largest observed payloads were active targets, recovery pixels, export copies and disposable variants. No large cold source was demonstrated, so no lazy prototype or transition speedup claim is warranted.

## Verification

macOS 26.5.2 arm64, AppleClang 21.0.0.21000101 Release, SDL 2.32.74 and SDL_mixer 2.8.1. Main and tracked origin/main matched the S23 handoff at `96974e6f8804c0c08ea84d4c1837dd081da29959`. Reviewed S21 inventory and S23 lifetime results. Clean candidate `221536bc008a2b461925c7c48d281901c9866166` precedes this documentation.

| Player | Build fingerprint | Executable SHA-256 |
|---|---|---|
| Main | b6dee2589807a973810cdf5558b687b6065a8cd18cc9c83214c74d0e114756de | dac3cdbc92a954d880351365f15c03f1ad1b4225384f058e2ee1f2d08f8baf5f |
| Candidate | 7708907993d5feffebe51ac3c8f1acfd4c7246a2aebf76e8da836c04c362cf1b | 750d253ab64113d953a663f2f650d2fc6c5c8feefa6bfcc9ec4964a862680609 |
| Queued | 7708907993d5feffebe51ac3c8f1acfd4c7246a2aebf76e8da836c04c362cf1b | 84926ee647c742b6483fa34e8dcea923237a853d51198b5b2941972009464ff4 |

Release passed 25/25 including visual snapshots with SDL 2.32.10 scoped to that test. Queued Release passed residency, software frames and simulation parity 3/3. Other OSes, browsers, physical mobile notifications, hardware audio and accelerated graphics remain unverified.

Three alternating main/candidate pairs ran the [steady fixture](../tests/benchmarks/scenarios/residency.bench.glyph) with dummy software SDL at 320×180, seed 42, epoch zero and isolated saves. All finished at state 1320, 1,320 presentations, 3,960 commands and 1,320 audio events. Times in ms use median first frame, range of run medians and pooled nearest ranks over 3 × 1,200 samples after 120 warm-ups each. No timing gain claimed. Mixer playback is tested separately.

| Player | Cold | Median range | p50 | p95 | p99 | Worst | Over 16.67 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Main | 0.19904 | 0.03546–0.04313 | 0.03558 | 0.04342 | 0.04358 | 0.06917 | 0 |
| Candidate | 0.16071 | 0.03554–0.03567 | 0.03563 | 0.04308 | 0.04350 | 0.09896 | 0 |

## Reproduce

From the candidate checkout on Mac, provision the pinned snapshot runtime with `python3 tools/desktop.py test` if absent. Use the candidate scenario for both executables.

```sh
git worktree add --detach build/s24-base 96974e6
cmake -S build/s24-base -B build/s24-base/build -DCMAKE_BUILD_TYPE=Release
cmake --build build/s24-base/build --parallel 4 --target glyph
cmake -S . -B build/s24 -DCMAKE_BUILD_TYPE=Release \
  -DGLYPH_SNAPSHOT_SDL_DIR="$PWD/build/snapshot-runtime/SDL2-2.32.10"
cmake --build build/s24 --parallel 4
ctest --test-dir build/s24 -N
ctest --test-dir build/s24 --output-on-failure
build/s24/glyph_platform_tests --residency
cmake -S . -B build/s24-queued -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_mixer=ON
cmake --build build/s24-queued --parallel 4 --target glyph_platform_tests glyph
ctest --test-dir build/s24-queued -R 'residency|simulation_parity|software_frame' --output-on-failure
out=$(mktemp -d)
for run in 1 2 3; do
  for tree in s24-base/build s24; do
    file="$out/$run-${tree%%/*}"
    SDL_VIDEODRIVER=dummy build/$tree/glyph benchmark \
      tests/benchmarks/scenarios/residency.bench.glyph --sdl \
      --csv "$file.csv" --json "$file.json"
  done
done
```
