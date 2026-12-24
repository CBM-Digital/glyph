# Packaging a staged game

Use Python 3.12+ and run the scripts by absolute path from any working directory.
The CLI is the stable integration boundary. Run it as a subprocess to keep engine
modules separate from game tools. The game owns source generation and supplies
a finished bundle directory containing the entry script and its runtime assets.

```sh
python tools/release.py setup windows
python tools/release.py export windows BUNDLE OUTPUT --config game.json --smoke
python tools/release.py verify OUTPUT [OTHER_OUTPUT ...] --game-revision FULL_SHA
python tools/release.py smoke OUTPUT --frames 15
python tools/release.py assets SOURCE FRESH_DIRECTORY MANIFEST.json --quality 5 --pcm '{"sampleRate":44100,"channels":2,"sampleWidth":2}'
```

Targets are windows, mac, web, ios and android. Give each its own output directory.
Example JSON (replace the two pins with full lowercase Git commit IDs)

```json
{
  "id": "Rect", "title": "Moving Rect", "identifier": "org.example.rect",
  "entry": "game.glyph", "version": "1.0.0", "build": 1,
  "gameRevision": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "engineRevision": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
  "requires": {"api": 1, "common": ["gamePause"], "desktop": ["exclusiveProfile"]},
  "profileDirectory": "Moving Rect", "profileFile": "save.glyphdata",
  "blackLetterbox": true, "lowLatencyAudio": true,
  "windows": {"icon": "icon.png"}, "mac": {"icon": "icon.icns"},
  "web": {"size": [640, 480]}, "android": {"abi": "arm64-v8a"},
  "ios": {"orientation": "auto"}
}
```

Target icon paths and web host JSON file paths are relative to the config.
Windows takes a square RGBA PNG up to 256 px or ICO. For web pass the existing
host config as the web object or its JSON filename. Desktop smoke launches
twice with a shared temporary GLYPH_PROFILE_PATH. Without this override the
save lives under LOCALAPPDATA or ~/Library/Application Support in profileDirectory.

Asset JSON may be a list or a name-to-entry mapping. Entries are relative path
strings or objects containing path. Import stage_assets from tools/glyph_assets.py
and call stage_assets(source, output, manifest, quality=None, pcm=None) to get
(runtime_manifest, report). The CLI prints {"manifest": ..., "report": ...}
on stdout. Omit quality to keep WAV. An integer 0–10 converts WAV to Ogg Vorbis.
The build-only release-vorbis field is stripped in both modes. Other metadata
is preserved. PCM constraints use sampleRate, channels, sampleWidth (bytes)
and frames, all optional. Generate scripts using the returned paths.

## Consumer contract

- Pass quality as an integer, a mapping from manifest key to integer (unlisted WAVs stay PCM), or "marked" to use integer release-vorbis fields. CLI --quality accepts JSON or marked. Report is an array of unique asset records in manifest order. Example
  `{"source":{"path":"x.wav","bytes":244,"sha256":"..."},"output":{"path":"x.ogg","bytes":3500,"sha256":"..."},"format":"vorbis","frames":100,"sampleRate":44100,"channels":1,"sampleWidth":2,"quality":4}`.
  Copied files have lowercase extension as format and null quality. Only WAV inputs have frame and PCM fields. sampleWidth describes decoded PCM.
- Top-level `notices` is an optional directory of game notice files merged with stock notices. `executable` defaults to id and is independent of title. `mac.previewTitle` sets GlyphPreviewTitle. `android.assetRoot`, `android.backPauses`, `android.orientation`, `android.debug`, and `android.abi` map to stock options. `android.media` and `ios.media` take an optional existing media cache directory as in the mobile exporters. All input paths resolve relative to the config.
- OUTPUT contains receipt.json, build-record.json, ID.zip and one payload. For windows the payload is ID/ with EXECUTABLE.exe and game/. For mac and ios it is ID.app, for web site/ (index.html at ZIP root), for android ID.apk. Android also exports Notices/. Desktop and iOS archives include the payload directory. Set the top-level `profileDirectory` and `profileFile` to preserve existing saves.
- `python tools/release.py verify-receipts A/receipt.json B/receipt.json --game-revision SHA` checks JSON alone against this clean engine checkout and each other. `verify A B` also checks local files. Both take optional --game-revision.
- `python tools/release.py publish OUTPUT --payload PATH --archive PATH` verifies OUTPUT then installs copies with rollback. Either option can be omitted. Use this for a named .app, site or versioned ZIP in a shared directory. Keep the adjacent .glyph-owner.json sidecars for replacement. Explicit --adopt permits a legacy web site with matching game/game.json id, index.html and offline-version.json or Mac app with matching bundle ID and GlyphEntry. Unowned archives are never overwritten.
- Configure a consumer test with `python tools/desktop.py driver SOURCE.cpp`. The source includes "platform/SDLDesktopApp.cpp". The command builds target glyph_driver and prints its absolute path on the last line.

Use `appName` (no extension, spaces allowed) for the mac/ios payload basename instead of id. The archive remains ID.zip. Use `--targets windows mac web ios android` after receipt paths to require an exact set. Repeated targets always fail. Driver accepts repeated `-D NAME=VALUE` and `--output FILE`. Use `runtime_manifest(manifest)` to strip markers without staging. A marked object reduced to just path becomes a string, a plain path object retains its shape. Encoded entries also carry `encoder` (first version line). Optional stage_assets keywords `ffmpeg=path` and `incremental=True` select a checked executable and reuse a development directory respectively. Incremental mode stores .glyph-assets.json in that directory, leave it out of shipped bundles.

## Build and CI checks

Install Python, Git and CMake. Use an ignored output folder or a directory outside
both checkouts. The example below runs a real game built from the neutral
moving rectangle fixture, supplies a generated 192 px PNG on Windows, installs
the package locally twice and checks profile persistence. Run from the engine root.

```sh
python tools/release.py setup windows
python tests/platform/test_release.py
python tests/platform/release_smoke.py windows
python tools/release.py verify build/release-test/windows --targets windows
```

- Windows needs Visual Studio with MSVC x64, the Windows SDK and curl. Setup verifies the upstream VC ZIPs by SHA-256 even on cache hits. The GUI target uses the static MSVC runtime and the four bundled SDL DLLs. The SDK's optional codec packs are outside the PNG/WAV/Vorbis preset. The executable takes no arguments. GLYPH_SMOKE_FRAMES bounds an isolated test run.
- On macOS and Apple Silicon iOS Simulator runners use setup mac or setup ios with Homebrew and Xcode installed. Setup writes the readline pkg-config path to GITHUB_ENV. Outside Actions export `PKG_CONFIG_PATH="$(brew --prefix readline)/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"` in your shell if needed. The apps use ad hoc signatures for local use. Smoke extracts the ZIP, verifies codesign, inspects linkage, checks actual dyld loads, denies network and writes to the app, and hides the engine, Homebrew and any repeated `--deny PATH` roots. Export with --smoke automatically hides the bundle and --game-root on Mac.
- Android needs the SDK command-line tools under ANDROID_HOME and JDK 17+. Setup android installs the stock sdkmanager packages and Gradle inputs, using JAVA_HOME_17_X64 when available. The default optimized APK uses a debug signature. These mobile builds are local test artifacts.
- Setup web builds the pinned player. The web object may include the existing host fields including requires (a list), namespace, retry, webConfig and background. Top-level requires instead uses the doctor.py requirements object. GLYPH_OFFLINE=1 selects cached downloads for the SDK and encoder tools.
- For clean CI use `--game-root PATH --game-revision SHA` with export and verify. The exporter checks HEAD and Git status before and after packaging. Without --game-root it validates the supplied revision format and any expected SHA but leaves gameCheckoutVerified false. Development asset staging does not require a commit. Release exports always require the exact clean engine revision. Receipt comparison checks the local engine source fingerprint, embedded build identity, game identity and version. Bundle hashes may differ across targets. Receipts are integrity records, not authenticated signatures. Compare only records from trusted builds. Use verify on each runner before collecting receipt.json alone.
- ZIPs use ordered entries, fixed timestamps and explicit Unix modes. Repacking identical files with the same Python/zlib gives identical ZIPs. Native compiler output, signatures and APKs can vary. Keep build-record.json and receipt.json outside the shipped payload.
- Use one build at a time per target and engine checkout. Shared native build directories and SDK caches live in build/. Use separate checkouts for concurrent builds of the same target.

The CLI accepts --incremental and --ffmpeg PATH on assets. The encoder must pass the pinned version and libvorbis checks. Short streams that lose frames on standard decode are encoded again with separate packet pages and rechecked. Keep the manifest outside the output directory. Incremental mode checks file contents, preserves unrelated files and refuses to replace edited outputs.
