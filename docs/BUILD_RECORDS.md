# Building from a selected Glyph checkout

## Local development

Point `GLYPH` at a local checkout. Run these commands from a disposable downstream directory. The neutral example uses the stock moving rectangle. No revision file is needed.

```sh
set -eu
GLYPH=/absolute/path/to/glyph
cp -R "$GLYPH/examples/moving-rect" game
cat >needs.json <<'JSON'
{"api":1,"common":["gamePause"],"desktop":["gameplayCapture"],"web":["bundleLoader"],"ios":["simulatorExport"],"android":["verifiedApk"]}
JSON
python3 "$GLYPH/tools/doctor.py" desktop --ensure --requirements needs.json
"$GLYPH/build/glyph" --run game/game.glyph --frames 2
python3 "$GLYPH/tools/doctor.py" web --ensure --requirements needs.json
```

`--ensure` builds and verifies the selected tree. It never updates the engine checkout. The command writes the capability report to stdout and build logs to stderr. Stop on any nonzero exit. The desktop launcher and canvas exporter use the same incremental build guard. A failed build must never fall back to a previous player. Use one writer per target build directory.

- Desktop requires CMake and the SDL2 media development packages. Doctor checks them with pkg-config. Use `--config Release` (default), `Debug` or `RelWithDebInfo`. For an interactive run use `python3 "$GLYPH/tools/desktop.py" --config Release run game/game.glyph`.
- Web uses the pinned Emscripten SDK, Bash, CMake and Ninja. Choose `--config native` (default) or `--config compat`. The two builds share an output directory. Canvas export keeps the last configured mode unless its JSON specifies `"webConfig":"native"` or `"webConfig":"compat"`.
- For offline work add `--offline` before `--package`. Install tools and warm the desired SDK, ports, Gradle and SDL caches first. The web command uses the installed pinned SDK or the checkout's cached SDK. Offline mobile builds disable source downloads and use Gradle offline mode. For direct build scripts set `GLYPH_OFFLINE=1`.
- With no build flag, doctor checks declared features and prerequisites only. Replace `--ensure` with `--built` to verify existing outputs without rebuilding. Supply the same configuration, requirements and packaging arguments. A stale record, wrong target, incompatible API, missing feature or artifact mismatch fails the check. A linked capability describes compiled support. Actual OS services may be unavailable.

## Integration, historical builds and P01

Resolve main once in the integration job, after the caller has selected that checkout. Pass the same full SHA to every job. Each worker supplies its own clean checkout of this selection. Resolve a historical commit instead to reproduce it. The selected engine must include this tooling. An older pin file containing the full SHA still works with `--pin path/to/glyph.rev` instead of `--sha`.

```sh
set -eu
SHA=$(git -C "$GLYPH" rev-parse 'refs/heads/main^{commit}')
ensure_glyph() {
  target=$1
  shift
  python3 "$GLYPH/tools/doctor.py" "$target" --ensure --sha "$SHA" --release --requirements needs.json "$@"
}
ensure_glyph desktop
ensure_glyph web --config native
ensure_glyph ios --package game publish/Rect.app --identifier org.example.rect --title Rect --archive publish/Rect.zip
ensure_glyph android --package game publish/Rect.apk --identifier org.example.rect --title Rect --notices publish/notices
```

`--package` consumes all remaining arguments using the corresponding stock package CLI. The iOS output is an ad-hoc signed arm64 Simulator app and optional ZIP. Android defaults to the optimized debug-signed arm64 APK. These are development packaging targets. `--release` enforces engine provenance only. It does not change signing or create store releases.

For a release require a clean resolved Git source, including no untracked nonignored files. Commit any intended local modifications to a reproducible snapshot in an isolated checkout first. A dirty working tree or a copy without Git metadata can be used locally but cannot pass this gate. A fingerprint alone cannot reconstruct uncommitted changes. Compare the selected revision and source fingerprint across jobs and archive each record with the exact outputs. Recheck before staging. Record any subsequent signing, repacking or site transformation separately.

## Record format

[JSON Schema v1](build-record-v1.schema.json) describes the records. The stock CMake targets with Python 3 available publish on successful link. Mobile packagers publish after their existing output checks. A verified no-change build can reuse a matching record. Missing or invalid player records force a relink on ensure. If a package build fails, an older output and its record may still exist. Only consume results from a successful invocation.

| Target | Receipt | Hashed outputs |
|---|---|---|
| desktop | `build/build-record.json` beside the executable, under the configuration directory for multi-config generators | glyph or glyph.exe |
| web | `build/web/player/build-record.json` | glyph.js, glyph.wasm, capabilities.json, index.html |
| ios | `publish/Rect.app.build-record.json` | signed app tree and optional ZIP |
| android | `publish/Rect.apk.build-record.json` | verified APK |

- `schema` is 1. `target`, `version`, `api` and `revision` match the nested `capabilities` report. Desktop and web use generated linked features. Mobile uses the selected engine's declared features and target-specific package verification. `revision` is the Git HEAD SHA or `unknown`. `dirty` covers the working tree and is true for unversioned copies.
- `sourceFingerprint` hashes a map of checkout-relative file names to SHA-256 digests for CMakeLists.txt, engine.json, src, platform, ios and tools. Git supplies tracked and nonignored untracked paths. Games and test fixtures are separate inputs.
- `configuration` includes the build type. Players include generator, compiler, flags and media or exception mode. Packages include the package settings, default dependency versions, staged bundle hash and optional icon hash. Keep custom dependency inputs alongside a release.
- `buildFingerprint` hashes the record excluding itself and `artifacts`. The artifact map uses basenames and SHA-256 of exact file bytes. A tree hash covers the relative-path-to-file-digest map. Use POSIX separators and Python's `json.dumps(value, sort_keys=True, separators=(",", ":")).encode()` for hashed maps. The records detect accidental mixing and replacement. They are unsigned and assume a trusted checkout, toolchain and record store.
