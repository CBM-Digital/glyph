# S20 handoff to P02

P02 can author a single-case scenario against stock desktop Glyph. Follow [the adoption guide](BENCHMARKS.md), starting with [idle](../tests/benchmarks/scenarios/idle.bench.glyph). Keep private saves and captures local. Consume [summary v1](benchmark-v1.schema.json) using [the example result](benchmark-v1.example.json). No gameplay API or save format changed. Consumer validation remains independent.

## Source and verification

Local main was `28315da2b07830ea93dd17c6f8adafeb6a2aee38`, including S19 handoff `dbd32d4`. Before implementation the installed desktop player treated `benchmark` as a filename and aborted with `unable to open benchmark`. The existing profiler measured a single fixed update per frame.

| Ticket | Commit | Evidence |
|---|---|---|
| S20.01 | `dedc73d` | Replayed a seeded case twice with identical serialized state, one press edge, 1,322 ticks and 1,320 draw and audio commands each. Clean and copied profiles worked. A damaged primary with valid backup entered recovery and failed the normal assertion. A future schema also failed. Source, backup and personal sentinel survived errors and SIGINT. |
| S20.02 | `1eff8b9` | Headless and SDL navigation passed. The clock case saved progress, advanced two setup ticks and 57 warm-ups, sampled 0 and 3 updates, reloaded at tick 62, and sampled one update. Measurement ended at tick 63. A further 60 teardown ticks left measured state unchanged. Push and pop occupied two separate transition rows. |
| S20.03 | `da8a5a4` | CI exercises idle, geometry and audio with draw, audio, step and slot ceilings. Malformed, empty and assertion failures returned 1. A zero draw ceiling returned 2. Percentiles matched raw samples. Headless draw and present fields were empty. SDL software provided both timings. The example, both backend captures and six comparison summaries validated against JSON Schema draft 2020-12. |

Both clean Release builds used `da8a5a480250164ad9e58837265b8ca3af30c05d`, source fingerprint `2ffe68c83cc8d75c0a190885bcaf165b22f930b8c98f54639edcddf903d6aa7d`, macOS 26.5.2 arm64, CMake 4.0.2, Unix Makefiles, AppleClang 21.0.0.21000101 and `-O3 -DNDEBUG`.

| Desktop build | Build fingerprint | Executable SHA-256 |
|---|---|---|
| SDL | `ef91a4743e7c4cfb147f345908fa20f060323c9b9f678b8edb5f3c5da07d82c4` | `e27cff340e603c80522a6771bb3fdcc9f1c69868f77c5a4a0865d8ec708f2b08` |
| Without SDL | `c46c72544fc79e37ab635d232eefa15629169b143843e13888c6d9f8bcfef31e` | `adfd9cc4681b82e86e16c50518aba43f8002b6b47c231d304bb112a532aa64e0` |

The configured SDL inventory contained 21 tests. All six focused tests and all 21 Release tests passed, including platform, parity, headless audio, profile CLI and unchanged visual goldens. Only the snapshot test loaded pinned SDL 2.32.10. The secondary build passed the benchmark suite and rejected SDL at tick zero. Linux and Windows remain unverified. Browser and mobile players have no benchmark CLI. No GPU execution time or physical-device performance was evaluated.

## Reproduction

```sh
python3 tools/compare_benchmark.py
python3 tests/benchmark.py build/s20-compare/glyph --sdl
python3 tools/desktop.py test
ctest --test-dir build -N

cmake -S . -B build/s20-nosdl -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL2=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_image=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_mixer=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_ttf=ON
cmake --build build/s20-nosdl --target glyph --parallel 4
ctest --test-dir build/s20-nosdl -R glyph_benchmark --output-on-failure
```

For the recorded full suite the pinned library already existed, so the equivalent commands were

```sh
cmake -S . -B build/s20-compare -DCMAKE_BUILD_TYPE=Release \
  -DGLYPH_SNAPSHOT_SDL_DIR="$PWD/build/snapshot-runtime/SDL2-2.32.10"
cmake --build build/s20-compare --parallel 5
ctest --test-dir build/s20-compare -N
ctest --test-dir build/s20-compare -R 'glyph_(benchmark|profile|test_runner|simulation_parity)' --output-on-failure
ctest --test-dir build/s20-compare --output-on-failure
```

## Repeatability

A single binary filled both positions. Each headless 320 × 180 geometry run used seed 42, epoch 0, a clean profile, 120 warm-ups and 1,200 samples. All six ended at state 1320, matched their initial view tree and produced 677,160 commands. The range of run medians was 0.129124 ms for baseline and 0.087708 ms for candidate. These measurements illustrate host variability. S20 makes no optimization claim.

| Pair | Position | Median ms | p95 ms | p99 ms | Worst ms | Over 16.67 ms |
|---|---|---:|---:|---:|---:|---:|
| 1 | baseline | 0.485375 | 0.654458 | 0.714042 | 0.851750 | 0 |
| 1 | candidate | 0.571625 | 0.795875 | 0.844041 | 0.917208 | 0 |
| 2 | baseline | 0.558416 | 0.650833 | 0.727084 | 1.541792 | 0 |
| 2 | candidate | 0.483917 | 0.488667 | 0.590709 | 0.672583 | 0 |
| 3 | baseline | 0.429292 | 0.489375 | 0.539334 | 0.821375 | 0 |
| 3 | candidate | 0.507625 | 0.749041 | 0.817625 | 30.231500 | 1 |
