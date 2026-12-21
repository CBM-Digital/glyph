# S23 handoff to P04

**Keep the one-entry cache.** P04 can use the stock player unchanged. Run the [retained scene](../tests/benchmarks/scenarios/retained.bench.glyph) and [changing control](../tests/benchmarks/scenarios/changing.bench.glyph) below before measuring private workloads independently. No game API, capability, save, golden or consumer changes. The view function still runs every frame. Benchmark CSV appends `command_reuse` (1 on direct replay, 0 on compilation). Read by header. No manual invalidation is needed.

## Decision and limits

- **S23.01** (`1b305b9`). The original compiler constructed a fresh vector per call and SDL allocated a transform stack even for a flat scene. The presenter now publishes by swap after successful validation. A fixed workload reuses the same pair of buffers after warm-up. The original owning calls still return independent vectors. A failed compile destroys only the partial spare. Once small frames resume, oversized backing stores rotate out within two successful small compiles. The idle bound is two times 4,096 slots (2,949,120 bytes here), excluding payloads of the frame required for redraw. Discard releases both. Transform and point scratch belong to one SDL state, bounded by the compiler's 128 depth and 16,384 node limits (at most 256 transform and 16,384 light slots with this STL's doubling). No arena or borrowed script storage.
- **S23.02** (`8163f2e`). Baseline self costs per frame from trace, in requests and requested bytes, were 240 / 55,680 for Dots rects, 3 / 10,184 for filter, 3 / 6,824 for map, 11 / 600 for update, zero for invoke, visible and dot. Dense rects dominated at 1,024 / 237,568. Retained draw cost zero. A separate 320×180 control replacing the dense loop with 120 persistent edits of a six-field rectangle via `(assoc proto :x i)` cost 840 / 74,880 for assoc alone. These edits are absent from the three target views. Coallocating small render fields with their owner lowered rect costs to 120 / 52,800 and 512 / 225,280. Ordered maps materialize on demand. Duplicates and closures retain the general map path. The standalone warmed Dots test measured 151 / 88,112 and gates Release at 220 / 122,880.
- **S23.03** (`bd6cf5f`). Reuse is limited to an already shared immutable root group in the same VM generation. Both weak owners must lock. Local coordinates, transforms and filters remain in the validated block. Dynamic parents, sprites, text, draw-image, capture boundaries, color capacity over 64 and blocks above 4,096 slots bypass reuse. Asset replacement always resolves again. The only block is the current redraw vector, bounded for admission at 1,474,560 slot bytes plus up to 4,096 color allocations of 65 bytes each, excluding allocator overhead. No second cache vector, structural hash or command bulk copy on hits. Misses compile into the spare with no cache-to-output copy. Growth during cold compilation can move commands.
- **S23.04**. Retained hits were 1,319/1,320 including warm-up and 1,200/1,200 steady in each run. All three other scenes had zero hits. The median compile cost fell from 0.11163 to 0.00008 ms. Each retained run beat its paired control and their median ranges were disjoint. Pooled median frame time dropped 26.8%. Cache-on minus off was -0.00042 ms for Dots, -0.07384 for rebuilt equal groups and -0.00792 for changing groups. These differences fall within run variation. No reliable dynamic speed claim. Allocation reductions were deterministic. Cache metadata increased runner live bytes by 64 on dynamic paths. Retained replay avoided warming the second 368,640-byte vector. Compared with the original benchmark, two warm buffers cost about 90 KiB for Dots and 720 KiB for dense dynamic views.

## Measurements

macOS 26.5.2 arm64, AppleClang 21.0.0.21000101, Unix Makefiles Release, `-O3 -DNDEBUG`, SDL dummy software, fresh disposable profiles, seed 42, epoch 0, no input or transitions. Dots uses 360×640 with one setup tick and ends at x=241. The 320×180 group scenes end at state 1320. All runs agreed on complete measured state, commands, end tick and 1,320 presentations. The pixel test checks every pixel against independent rectangle formulas at frames 1, 2, 120 and 1,320. The reset test compares transformed, filtered replay with uncached pixels. Tests also exercise eviction, dead owners, rebuilt equal groups, reload, failed compilation, scene pop, atlas replacement, transient nodes and large spikes.

Three alternating rounds per build. Cold is median first frame. Range columns are the minimum and maximum run medians. Remaining timings pool 3 × 1,200 samples after 120 warm-ups per run, nearest rank, milliseconds. Misses exceed 16.67 ms. Shared-host stalls are included. The final three columns are median per-frame ordinary requests, requested bytes and end-of-frame live bytes from separate allocation runs. Live bytes include the runner and exclude driver memory.

| Scene and build | Cold | Low | High | Compile p50 | Frame p50 | p95 | p99 | Worst | Misses | Requests | Requested | Live |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| dots base | 0.45542 | 0.29233 | 0.37333 | 0.02854 | 0.37158 | 0.43529 | 0.43962 | 0.93633 | 0 | 281 | 182848 | 339838 |
| dots buffers | 0.44333 | 0.28217 | 0.36958 | 0.02525 | 0.36717 | 0.43488 | 0.48017 | 0.80983 | 0 | 272 | 91024 | 432142 |
| dots off | 0.44262 | 0.27954 | 0.42933 | 0.02625 | 0.36792 | 0.51787 | 0.58396 | 47.85612 | 2 | 152 | 88144 | 432142 |
| dots on | 0.48029 | 0.27875 | 0.44062 | 0.02558 | 0.36750 | 0.50096 | 0.54179 | 0.66946 | 0 | 152 | 88144 | 432206 |
| geometry base | 0.88871 | 0.66992 | 0.76104 | 0.13267 | 0.75979 | 1.07883 | 1.22050 | 70.04613 | 2 | 1051 | 1032792 | 554342 |
| geometry buffers | 0.87379 | 0.55942 | 0.75871 | 0.10729 | 0.73262 | 0.87817 | 1.03887 | 46.58812 | 3 | 1039 | 295848 | 1291766 |
| geometry off | 0.89504 | 0.54754 | 0.87683 | 0.12906 | 0.82846 | 1.08679 | 1.36292 | 4.50754 | 0 | 527 | 283560 | 1291766 |
| geometry on | 1.15013 | 0.62504 | 0.83979 | 0.11079 | 0.75462 | 1.01800 | 1.28883 | 53.45433 | 1 | 527 | 283560 | 1291830 |
| changing base | 0.97629 | 0.63813 | 0.96813 | 0.13271 | 0.83404 | 1.04983 | 1.18850 | 28.03342 | 2 | 1051 | 1032792 | 555606 |
| changing buffers | 1.13375 | 0.61708 | 0.94246 | 0.10742 | 0.80783 | 1.01525 | 1.15475 | 1.61013 | 0 | 1039 | 295848 | 1293030 |
| changing off | 0.92317 | 0.60567 | 0.97375 | 0.11171 | 0.79650 | 1.05525 | 1.13163 | 49.62700 | 2 | 527 | 283560 | 1293030 |
| changing on | 1.24858 | 0.60700 | 0.92233 | 0.10771 | 0.78858 | 0.98300 | 1.11204 | 23.53321 | 2 | 527 | 283560 | 1293094 |
| retained base | 0.37854 | 0.24821 | 0.32596 | 0.11792 | 0.28900 | 0.38242 | 0.40983 | 0.58967 | 0 | 15 | 737144 | 1116098 |
| retained buffers | 0.47758 | 0.22946 | 0.30288 | 0.10808 | 0.29954 | 0.35708 | 0.43296 | 0.56633 | 0 | 3 | 200 | 1853522 |
| retained off | 0.43342 | 0.23217 | 0.36096 | 0.11163 | 0.30512 | 0.42371 | 0.46187 | 0.61508 | 0 | 3 | 200 | 1853522 |
| retained on | 0.62642 | 0.19242 | 0.22779 | 0.00008 | 0.22342 | 0.29237 | 0.34642 | 0.73429 | 0 | 3 | 200 | 1484946 |

## Player identities

Local and remote main were `8d426d30b68affa084324b73d71d0b438f4508af`. Only the [S22 handoff](S22_HANDOFF.md) followed the verified S22 binary. The [S21 profiler](S21_HANDOFF.md) supplied the traces. Buffers was captured immediately before committing `1b305b9` with that source and a dirty main stamp. Off adds the field optimization. On includes the cache.

| Build | Embedded revision | Build fingerprint | Player SHA-256 |
|---|---|---|---|
| base | `0a97b319e1bf07ec02c8e17a5c0f14faf0ac2aac` | `2f0a571be9ef2ac0ce77922cc3762f99d76ab9ec8157aca7543139c8e1fe78ae` | `138df3c9357ae5b25e77c904d19f45d1eb7cdee62265b5019d58bc5f032d2d4f` |
| buffers | `8d426d30b68affa084324b73d71d0b438f4508af` | `f740b3c32b08485251934acfbd70553722851d86f76beae0c55fcbfb84616b1c` | `b64f1066eb85ea7d341bfa9c1f2716336ccdc3de0d71bb40afc11af16e784f91` |
| off | `8163f2eaa80cce9734634c37abc4e1640a9509e8` | `793858a7d289b7ab834e792a4204d8eb2a4823751d876ce86df183ee3d04b949` | `290bf632f6b1c4852ba35b98191b7a659b3e75af3774ae7b54d51142e2e10025` |
| on | `bd6cf5f25e25f4ab7e82a96e59b7670bf65067b2` | `a42aeba961058c439b1cec8e73f0e967d7f06ecd75680c62766d2d11d2460691` | `3798ea48c2f6a747aefdfe5727a59cd8958437c0ecc5ada786d09460513124f0` |
| no SDL (tests only) | `bd6cf5f25e25f4ab7e82a96e59b7670bf65067b2` | `5458643a216b795d343e7a78e4c42a6148ae150794d9c4a166eb25d86e4c195f` | `c7f6ccf4a9482e18cf04118a22c814909ea9dbc004dcf187c9cb3420df825756` |

No-SDL was stamped dirty during test-only edits. Both final configurations report source fingerprint `9a2ac6b60c855ecfab23d4bf0232ad3c276151247f72954abe9860b8e9f88457`. Both Release inventories passed in full, 24/24 with media and 17/17 without SDL, including script cycle tests, image lifetime coverage in the media configuration and unchanged snapshot goldens. Visual snapshots alone use pinned SDL 2.32.10. Other OSes, browsers, physical mobile hardware and accelerated performance remain unverified.

## Reproduction

Run from the sprint checkout. For comparison, build the media target separately at `0a97b31`, `1b305b9`, `8163f2e` and `bd6cf5f` in clean worktrees with the same options and point BASE, BUFFERS, OFF and ON at their respective glyph executables. Use the sprint checkout for all scenarios. Rebuilding the buffers commit gives a clean revision stamp. For P04 alone use the stock candidate and a single build in the loop. Compare final JSON state and presentation count before timing.

```sh
cmake -S . -B build/s23 -DCMAKE_BUILD_TYPE=Release -DGLYPH_REQUIRE_MEDIA=ON \
  -DGLYPH_SNAPSHOT_SDL_DIR="$PWD/build/snapshot-runtime/SDL2-2.32.10"
cmake -S . -B build/s23-nosdl -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL2=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_image=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_mixer=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_ttf=ON
for dir in build/s23 build/s23-nosdl; do
  cmake --build "$dir" --parallel 8
  ctest --test-dir "$dir" -N
  ctest --test-dir "$dir" -C Release --output-on-failure
done

out=$(mktemp -d)
for run in 1 2 3 alloc trace; do
  set --
  if [ "$run" = alloc ]; then set -- --allocations; fi
  if [ "$run" = trace ]; then set -- --trace; fi
  index=0
  for player in "$BASE" "$BUFFERS" "$OFF" "$ON"; do
    index=$((index+1))
    for scene in dots geometry retained changing; do
      file="$out/$run-$index-$scene"
      SDL_VIDEODRIVER=dummy "$player" benchmark \
        "tests/benchmarks/scenarios/$scene.bench.glyph" --sdl "$@" \
        --csv "$file.csv" --json "$file.json"
    done
  done
done
```
