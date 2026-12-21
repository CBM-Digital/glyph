# S18 · Linux export correctness

Local branch `codex/s18` continues the S17 handoff at `7f653ab6597fdd6e38543bb29fe0eb71127a4777`. Local main was `68163812fc0f1e63d8d98d29095bd64ef52062ea`. No consumer checkout was changed.

## Contract and reproduction

Follow [desktop dependencies, matrix commands and SteamOS smoke steps](desktop-png.md#checks-with-synthetic-data). The runnable fixture is [Light Crossing PNG](../examples/png-export/game.glyph). No script API change is required. Check `build/glyph --capabilities` for compiled support, then use `png-status` and check each `png-capable?` route every update. Keep the token while preparing. The file button can become usable before the mail check finishes. Reprepare after a bus disconnect.

For the full Release inventory run the following after building the matrix.

```sh
cmake --build build/linux-full --parallel 4
ctest --test-dir build/linux-full -N
ctest --test-dir build/linux-full --output-on-failure
# On macOS
python3 tools/desktop.py test
```

## Ticket results

- **S18.01** (`122d613`). The original player with SDL but no GIO advertised PNG export. All four corrected variants passed the ELF dependency check and the consumer requirement check. Full and no-parent advertised PNG export. No-GIO and no-SDL omitted the flag and failed the requirement as expected.
- **S18.02** (`9761902`). The original synchronous portal left the preview gray after a release click during a 1.5 s delay. With the new player the same click returned to gameplay. The busy indicator appeared during delayed activation. Focus loss, F5 reset and navigation each retired a pending gesture without a portal request. Session bus acquisition, route discovery, activation rechecks and request creation are asynchronous. Local filesystem writes, verification and optional Wayland parent setup still run on the window thread.
- **S18.03** (`b1b8edf`). X11 under Xvfb verified XID parenting, service absence and recovery, cancellation, duplicate presses, a verified 960×540 save, byte-identical fake mail attachment, version gating and independent file access without a mail handler. A reply delayed four seconds exceeded the three-second request timeout and wrote no file. Retry succeeded. Owner loss removed the response rule. Owner loss and bus termination removed pending staging and left no attachment descriptor in the player. A confirmed handoff stayed cached as intended. No external mail or sharing service was used.
- **Wayland** under Sway 1.9 nested on Xvfb verified a nonempty exported handle with the full player and an empty parent without the helper. Both passed absence, recovery, cancellation and save. The fixture enables unfocused updates for initial mapping. In the nested Weston experiment the default focus policy left the window black before the first buffer. Native SteamOS startup and focus remain unverified.

## Build and suite evidence

Ubuntu 24.04 ARM64 container, GCC 13.3.0, CMake 3.28.3, Ninja Release `-O3 -DNDEBUG`, SDL 2.30.0, GIO 2.80.0 and Wayland client 1.22.0. All four Linux candidates reported `9761902c0166e6712edc573dd906d25518493989`. The later S18.03 commit changed tests, CI and documentation. macOS arm64 used Apple clang 21.0.0, Release with media enabled and the snapshot-only SDL 2.32.10 runtime, reporting `b1b8edfdc9b9db6c1b615da401eb14f54b74047d`.

- macOS passed all 19 configured CTests. Linux passed 16 of 18, including export and simulation parity. The two Linux failures reproduced on the S17 source archive. `glyph_platform_tests` missed a letterbox pixel at (0, 893). `glyph_visual_snapshot_tests` differed at (24, 21) in demo_initial. Baseline and candidate failure PNGs were byte-identical (SHA-256 `53bf8acb21dae0b666d08b8cb1f2e710d84c73db8a030ffad1684879c3d3dd1d`). No goldens changed.
- The private bus logged rejected replies to best-effort Close calls after simulated owner loss. Nested Sway logged X11 property errors on startup. The assertions and process exits passed. Physical SteamOS, real desktop dialogs, sandbox portals, the five-minute post-dialog deadline, Windows and hosted CI were not exercised.

Player SHA-256 values follow.

```text
b818b69d63ddae09182fd8164fb32e204889aae61204b511e3a522d46db9390c  Linux full
84f22dca83caec74016323cfbf16eeb8639dba90b0587d7ed8a604b00c29b650  Linux no-parent
e69721d8aad0fb16ec230607be9c0ef4864c1821f2ed8fa03a46a5f90ebea726  Linux no-gio
8f78c9825c4473ffc73c3a06a3f0147a35ae1f4c1f7a3288541bc6af2f5f0f3e  Linux no-sdl
1f06ea7f8748c0f0329138e6367700bdc7b2b027674f9a812b8ea247a56401f8  macOS
40daf3475d366f4b182285e07027674d02934bb96a15e0fe873157c6eda629b6  S17 source archive no-gio
3937202ffce208e49f1ef09e991499d9bdd05ebbb3b89909c509b12236c8c0aa  S18.01 configuration with synchronous S17 portal
```
