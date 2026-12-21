# S19 handoff to P01

Use [the consumer commands](BUILD_RECORDS.md) and [build record schema v1](build-record-v1.schema.json). Local development follows the selected checkout. Integration selects main once and passes its full SHA to every worker. Release jobs require a clean Git selection and retain each verified record with the exact shipped bytes. Verification assumes trusted records. No consumer repository changes are required in Glyph.

## Changes and baseline

The local main ref was `68163812fc0f1e63d8d98d29095bd64ef52062ea`. This branch includes S17 `7f653ab6597fdd6e38543bb29fe0eb71127a4777` and starts from S18 `4aa882272369225433d56d8dc14a49fca6b75dd1`. Before S19 a direct desktop build at S18 still reported `b1b8edfdc9b9db6c1b615da401eb14f54b74047d`. The first incremental regression run also exposed a Make build reusing an object after a same-second edit.

| Ticket | Commit | Result |
|---|---|---|
| S19.01 | `4653ce9` | Desktop launch and canvas export build first. Content checks supplement timestamps. An isolated Git fixture exercises source and header edits, a historical pin, mismatched requirements, Debug after Release, unchanged object and executable timestamps, and a deliberate compiler error. |
| S19.02 | `6beecbd` | CMake refreshes Git identity at build time. Post-link records bind capabilities, configuration and artifact hashes. Verification rejects a substituted executable before running it. Dirty local builds are marked and fail the release gate. |
| S19.03 | `973491f` | Doctor ensures or verifies the mobile outputs using stock package arguments. Offline mode uses installed dependencies. Apple and Android workflows exercise the new paths. |

## Verified selection

A disposable downstream directory contained a copy of `examples/moving-rect`, the documented needs.json and a clean local clone. All four commands used `--offline --release --sha` with the same resolved SHA and then ran again with `--built`. Each verification report matched its build report. All four records validated against the draft 2020-12 schema and had matching independently recomputed build fingerprints.

- Git selection `973491fa048318848010462a7f5a40a33d6bfb94`, dirty false, API 1, Glyph 1.0.0-dev
- Source fingerprint `75bae45ec7270f6f956abef875d86b11b65c7a4aaf07efafde59c9fa4e60a5d2`
- macOS 26.5.2 arm64, CMake 4.0.2, desktop Release AppleClang 21.0.0.21000101 with media, web Release Emscripten 4.0.23 with native exceptions
- iOS Simulator arm64 Release and Android arm64-v8a optimized debug-signed APK with Gradle 8.10.2. The stock SDL versions and package settings are in each record.

Build fingerprints and artifact SHA-256 values below identify this run. Repackaging or signing can change the bytes.

- desktop build `9360fc3571517f37d79ce40635b6bd140542e2e9961ee667f5a59f4102320e2d`
  - glyph `c0273a24a92c636c6b8c1f77a89d066d4c7eb86f81ea9337d9fd8e1634a19144`
- web build `b9a4dbefe3d1217bc52c51f95fe1c7f9f214b3a46f3b210f3ab0409904776b69`
  - capabilities.json `692f89bdc9e3b5a17f31f103a515bd53e2979310f846a20db6ce7da03e945cb4`
  - glyph.js `823218a63f0bcee954db042e0722219af44996c1cf3a56dac2cf04685c757041`
  - glyph.wasm `c5367ca91643e6c7cf85d0c12f47b9e2b837d699d9548bc1ba2100de113e196a`
  - index.html `7ee9a15d4a409335fb4e305d3c7a8e31ba7b8cdf10c2fc441f4750af4e75a74f`
- android build `078c75507effe47f51fbd1e8bd9c820b5df9b5d1d2b70b950565a3b680973f9d`
  - Rect.apk `ede1e8ae1c4814c7b05681a7cfa0dad9b1691b0de458cad5c8a84f77d5d06b3a`
- ios build `936ba62949486c2c5c9a194b45537484f6aaf6c8e316c26e8c4c8040f6ae11e4`
  - Rect.app `fde6618b36de97680f86e016a92055a2d570ffee5994eb4cd5443cb42bfc82e3`
  - Rect.zip `d8ad5b13711e942254bb2390036dcecaa911daed7865875109ca6e13827bbdef`

## Reproduction

Use an isolated checkout of the selection above with the documented prerequisites and populated dependency caches. From the downstream directory created in [local development](BUILD_RECORDS.md#local-development), run the following with GLYPH set to the absolute engine path.

```sh
set -eu
SHA=973491fa048318848010462a7f5a40a33d6bfb94
mkdir -p publish
check_glyph() {
  target=$1
  shift
  for mode in --ensure --built
  do
    python3 "$GLYPH/tools/doctor.py" "$target" "$mode" --offline --release --sha "$SHA" --requirements needs.json "$@"
  done
}
check_glyph desktop
"$GLYPH/build/glyph" --run game/game.glyph --frames 2
check_glyph web
check_glyph ios --package game publish/Rect.app --identifier org.example.s19 --title Rect --archive publish/Rect.zip
check_glyph android --package game publish/Rect.apk --identifier org.example.s19 --title Rect --notices publish/notices
```

Run the following separately from the Glyph root on a Mac with the platform SDKs and browser test environment installed.

```sh
python3 tests/platform/test_doctor.py
python3 tests/platform/test_android_export.py
python3 tests/platform/test_mobile_deps.py
python3 tests/platform/ensure_player.py
python3 tools/desktop.py test
ctest --test-dir build -N
python3 tests/mac_bundle.py
GLYPH_OFFLINE=1 python3 tests/ios_bundle.py
GLYPH_OFFLINE=1 build/web-test-env/bin/python tests/web/canvas.py
build/web-test-env/bin/python tests/web/smoke.py build/web/player chromium
build/web-test-env/bin/python tests/web/offline.py
build/web-test-env/bin/python tests/web/lifecycle.py build/web/player
python3 tools/doctor.py web --ensure --config compat --offline
python3 tools/doctor.py web --built --config compat
! python3 tools/doctor.py web --built --config native
python3 tools/doctor.py web --ensure --config native --offline
```

## Evidence and limits

The neutral CLI ran two frames and reached `{:x 3.33333}`. Direct CMake builds refreshed desktop and web revisions after HEAD moved. A second web ensure preserved all 36 checked object and player file timestamps. Changing either glyph.js or glyph.wasm individually, substituting a desktop capability file, and substituting a desktop record each failed verification. Restoring the original files passed. Mobile fixture tests rejected altered app, ZIP and APK bytes, mixed records and changed selections.

The Mac Release inventory listed 19 tests. All 19 passed, including visual snapshots with the pinned SDL runtime. Goldens were unchanged. The nine doctor, Android export and dependency tests passed, as did the isolated incremental fixture, packaged Mac app, Chromium smoke, canvas rollback and offline restart tests. Changing from native to compat rebuilt the web player. Verification accepted compat and rejected native for that output.

Separate checks on the real packages changed the APK, the app executable and the ZIP individually. Each failed verification until restored. Android signature verification warned that the two META-INF entries for app metadata and version control were outside signature coverage. The record hashes the entire APK.

Chromium lifecycle checks passed. The iOS 26.5 Simulator passed install, socket denial, portrait capture, reinstall, profile persistence and backup checks. Android runtime, physical phones, store signing, Linux, Windows, other browsers and hosted CI remain unverified for this sprint. The evidence covers build correctness and reuse. No runtime speed claim is made.
