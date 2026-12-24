# Glyph Usage

The desktop target uses C++20, SDL2, SDL_image, SDL_ttf, and SDL_mixer. The arcade slice has been validated locally on macOS. Windows, Linux, mobile, and Steam Deck still need native build and device validation; CMake configuration support alone is not release certification.

## Desktop workflow

With Python 3 and the prerequisites below, each command configures its own build from a fresh checkout.

```bash
python3 tools/desktop.py build
python3 tools/desktop.py run examples/moving-rect/game.glyph --frames 120
python3 tools/desktop.py test
```

Omit `--frames` for interactive play. On macOS the first test run downloads and builds checksum-verified SDL 2.32.10 with curl and Ninja for pixel comparisons. Windowed games continue to use the installed SDL.

## Prerequisites

macOS with Homebrew:

```bash
brew install cmake ninja pkg-config sdl2 sdl2_image sdl2_ttf sdl2_mixer
```

Debian/Ubuntu:

```bash
sudo apt update
sudo apt install cmake build-essential pkg-config libsdl2-dev libsdl2-image-dev libsdl2-ttf-dev libsdl2-mixer-dev
```

Fedora:

```bash
sudo dnf install cmake gcc-c++ pkgconf-pkg-config SDL2-devel SDL2_image-devel SDL2_ttf-devel SDL2_mixer-devel
```

## Build

From the repository root:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DGLYPH_REQUIRE_MEDIA=ON
cmake --build build
```

Standalone single-configuration builds default to Release. Pass `-DCMAKE_BUILD_TYPE=Debug` to configure a debug build. With Xcode or Visual Studio, select `--config Release` or `--config Debug` when building.

The main executable is:

```bash
build/glyph
```

## Run Tests

```bash
ctest --test-dir build --output-on-failure
```

## Run A Game In A Window

```bash
build/glyph --desktop examples/arcade/index.glyph
```

An optional `:window-scale 4` beside `:size [320 180]` starts a desktop window at up to 1280 × 720, reducing the integer scale to fit the usable display. Values range from 1 (default) to 16. Scaled resizable windows keep the logical size as their minimum. Fullscreen, mobile and browser surfaces use their host dimensions. The setting applies at launch, preserving manual resizing through scene changes.

For pixel art, add `:logical-software-frame true` beside `:size` to draw the complete scene and overlays at logical resolution on SDL software renderers. Glyph enlarges the frame once using nearest-neighbour sampling. For example, these fields request a 1280 × 720 window with a 640 × 360 drawing grid.

```clojure
(game fireflies
  :title "Fireflies"
  :size [640 360]
  :window-scale 2
  :logical-software-frame true
  :initial initial
  :update update
  :view view)
```

Include a `(clear "#101018")` in the view each frame. The setting defaults to false. Accelerated renderers, 1× or smaller viewports, frames without a clear, and software renderers without a usable target keep direct drawing. The setting does not select a renderer. Fractional motion, rotated sprites, text and high-resolution textures are rasterized on the logical grid. Leave it off when those need finer detail. See the [software frame benchmark](docs/software-frames.md) for measurements and reproduction steps.

For the two-game playtest, run `build/glyph --demo`. The full index also exposes three selected prototypes and the prototype archive. Close the window to quit, or open the pause menu and choose Quit.

Useful controls:

```text
confirm: Space, Enter, controller A
tap: confirm, mouse click, touch
move-x: A/D or Left/Right
move-y: W/S or Up/Down
controller axes: left stick / D-pad
secondary: X / controller X
cancel / back: Backspace / controller B
pause: Escape / controller Start / Android Back
pointer: mouse position and button
```

Add `:pause :game` to a game declaration to draw your own pause screen. Escape, controller Start and Android Back send `(pressed? :pause)`. On return from the background or controller disconnect, `(pressed? :suspend)` requests a pause even if already paused. Handle it idempotently. The game owns updates, audio and resume while its pause screen is visible.

Default pause menu: Enter/A resumes, Backspace/B returns to the arcade, Q/Y quits. By default, losing focus pauses the game. Resume deliberately after returning. Alpine supports two touch contacts: drag on the left to steer/tuck/brake and tap on the right to jump. Touch behavior has automated adapter coverage, but still requires device testing.

### Updating a map inside the game callback

When your game defines `(defn update [dt state] ...)`, use `core/update` for the map operation. For example, change `(update state :x + 1)` to `(core/update state :x + 1)`. Keep `:update update` in the game declaration.

```clojure
(defn update [dt state]
  (core/update state :x + (* 100 dt)))
```

You can also pass `core/update` as a value or bind it locally with `(let [change core/update] (change state :x + 1))`. The operation calls the supplied function with the current field value and any extra arguments, then returns a new map.

### Checking function dispatch

**Strict mode** calls the function a name resolves to. Direct calls, local aliases and functions passed as arguments follow the same arity rules. Calling a two-argument game callback with four arguments raises an error. An unshadowed `update` still calls the map operation.

Set `GLYPH_STRICT_DISPATCH=1` before starting the process to opt in. Try both your tests and the game itself, since a test may leave some code paths unvisited.

```sh
GLYPH_STRICT_DISPATCH=1 build/glyph test examples/moving-rect
GLYPH_STRICT_DISPATCH=1 build/glyph --run examples/moving-rect/game.glyph --frames 60
```

Embedding applications can call `vm.setDispatchMode(glyph::script::DispatchMode::Strict)` before evaluation. Use the host’s VM initializer to apply the choice to every new scene and reload.

**Legacy mode** remains the default until a separately announced breaking release. When a named script function receives the wrong number of arguments, Glyph can retry the native registered under that name. A differently named alias of the game callback does not inherit that fallback. Glyph warns on stderr once per retried name per VM, with the first call’s file and line. Reloading a game creates a fresh VM.

If you see the warning for `update`, change the map call to `core/update`. For another shadowed native, rename the script binding or save the native under a fresh name before defining the script function. See the [migration inventory](docs/native-dispatch.md) for examples.

### Haptics

Call `haptic/play` in an update when an action happens. Use an edge such as `pressed?` so a held button doesn't restart the pulse every tick.

```clojure
(if (pressed? :tap) (haptic/play :light) nil)
(haptic/play :heavy)
(haptic/play 0.7 :duration 0.15)
(haptic/stop)
```

Each line is a separate example. The last request in a frame wins, and a new pulse replaces the current one. Both functions return `nil`.

| Preset | Strength | Duration |
| --- | ---: | ---: |
| `:light` | 0.3 | 25 ms |
| `:medium` (default) | 0.6 | 50 ms |
| `:heavy` | 1 | 100 ms |

`(haptic/play)` uses the medium preset. A numeric strength from 0 to 1 uses 50 ms by default. Zero stops playback. With either a preset or a strength, `:duration` overrides the length in seconds from 0.001 to 5.

Glyph tries controller rumble first, then the Android vibrator, iPhone Core Haptics or browser vibration where available. Devices without amplitude control use the requested timing. Hardware, OS settings and browser permissions can limit feedback, so keep essential cues visible or audible. Headless runs and unsupported devices silently skip playback. Losing focus, pausing through the engine or changing scenes stops feedback.

Run `python3 tools/desktop.py run examples/haptics/game.glyph` with a controller or package the [haptics example](examples/haptics/game.glyph) for a phone. Tap, press Space or press controller A to cycle through the presets, a two-second pulse and stop. The common `haptics` capability indicates API availability regardless of attached hardware.

### Foreground presentation rate

Use `window/fps` to draw a quietly animated scene less often. Decide in the update using the new state so the first interaction can restore normal pacing immediately.

```clojure
(window/fps (if watching? 30 :auto))
```

Pass exactly one of `15`, `30`, `60` or `:auto` (the default). The call returns nil. Repeating the same setting each update keeps the schedule. A new scene starts on automatic, popping restores the previous scene’s setting, and successful reload starts fresh even when game state is preserved. Failed reload leaves the setting intact.

The SDL player skips entire views between deadlines. Simulation still runs at 60 fixed steps per second during play. Keep timers, randomness, saves and audio triggers in updates. Input and its consuming update, window events and pending captures can draw early. A busy device or slow display can present less often. Use `:auto` for normal interaction. Explicit 60 does not increase simulation speed.

Visible unfocused desktop windows use their own policy below. The foreground setting resumes on focus and never prevents suspension. Require the common `windowFps` capability for games that use this call.

Run `build/glyph --desktop examples/window-fps/game.glyph`. Tap or press Space to cycle through automatic, 60, 30 and 15. The dot takes two seconds per orbit at every rate.

### Visible desktop windows without focus

Run `build/glyph --desktop examples/window-focus/game.glyph`. Press X to switch modes. Click or press Space to increment the counter. In Continue mode, switch to another window while leaving Glyph visible. The marker and seconds keep moving silently. Click back into Glyph and check that the counter stays unchanged and the once-per-second tone returns.

Call either form from an update. Each call replaces the active scene’s policy.

```clojure
(window/unfocused :continue :mute true :fps 30)
(window/unfocused :suspend)
```

The SDL desktop capability is `visibleUnfocused`. The default is `:suspend`. With `:continue`, both options are optional. Omit `:mute` to retain normal audio and omit `:fps` for normal presentation. The cap accepts integers from 1 to 240 and leaves simulation at 60 fixed steps per second. SDL_mixer keeps playback advancing silently while muted. The queued fallback discards muted sounds.

The desktop capability `windowFocusSignals` provides two reads in an update.

- `(window/focused?)` reports keyboard focus. The demo’s Focused counter advances only while this is true.
- `(window/activation-click?)` is true for one simulation step after a consumed focus click. Multiple reads in that step agree. Render-only frames leave the event pending. Switching back by keyboard restarts the counter and leaves the indicator sleeping. Switch away and click back into the window to wake it without incrementing Actions.

Blur clears held controls and blocks gameplay input. Motion alone never activates.

- On macOS, Glyph checks the AppKit event that gave the window focus. A press in the game area wakes the indicator immediately, even if held. AppKit consumes the click. After Cmd-Tab, an immediate click counts as an action and leaves the indicator asleep.
- Other SDL desktop backends use a 100 ms guard after focus gain. This can consume a quick click after keyboard refocus.
- On web, mobile and headless hosts the reads return true and false respectively.

Manual pause, controller disconnect, hiding, minimizing and OS suspension retain their normal pause behavior, including `:suspend` delivery for games with `:pause :game`. Browser, Android and iOS accept the calls but keep their normal lifecycle behavior.


For smoke tests, `--frames` closes the SDL window after a fixed number of rendered frames:

```bash
build/glyph --desktop examples/arcade/index.glyph --frames 180
```

## Multi-file source

Use a top-level `include` to load definitions into the same game or script.

```clojure
;; game.glyph
(game demo :title "Demo" :size [320 180] :initial initial :update step :view view)
(def initial 0)
(include "scenes/counter.glyph")
(defn view [s] (clear "#213340"))
```

```clojure
;; scenes/counter.glyph
(defn step [dt s] (+ s 1))
```

Run `build/glyph --desktop game.glyph` or `build/glyph --run game.glyph --frames 2`. Plain script files also support includes. Each literal `.glyph` path resolves relative to the file containing it. Use forward slashes and stay inside the bundle root, normally the entry file’s directory. Asset paths remain relative to the scene entry.

Glyph loads each normalized path once, in order at its first include. Nested includes work, cycles are errors, and all files share globals. Ship the included files with the entry, preserving their paths.

## Simulation and scene changes

The player and `glyph test` both run 60 updates per simulated second. SDL accepts up to 250 ms of elapsed time per frame and carries fractional ticks forward. Suspended frames skip simulation. A slow frame can run several updates, then draw only the final scene.

Each update can request one `navigation/push` or `navigation/pop`. The change takes effect immediately after that update. For example, if the first of three ticks pushes a child, the child receives the remaining two ticks. The player clears held controls, lets outgoing sound effects finish and prepares the incoming scene before its first update. Menu navigation can also take effect while paused or before a full tick has elapsed.

If a tick requests multiple changes, only the first is considered. If a target cannot load, the current scene stays active. Both cases produce a diagnostic in the player and fail the test case at the offending tick. If SDL cannot upload a texture after a scene change, it pauses updates and retries activation on subsequent frames.

## Live Reload

Each simulation tick consumes at most one queued pointer edge. On a release, `(pointer-pos)` gives the release location and `(swipe? :left)`, `:right`, `:up` or `:down` reports the direction for that contact only. A swipe requires more than 32 logical units of travel on either axis. The larger displacement determines direction, with ties going to the vertical axis.

Set `:touch-bounds :cancel` to reject touches starting in the margins and cancel contacts leaving the scene. The normalized endpoints 0 and 1 count as margins because SDL can clamp letterbox touches there. A cancelled pointer stops being held without emitting a release or swipe.

Games that draw their own interface can declare `:diagnostics :console` to keep reload, navigation and profile diagnostics off the canvas. Check stderr for failures. Pause ownership is configured separately with `:pause :game`.

Start a development session with `build/glyph --desktop examples/arcade/index.glyph`. The desktop player watches the top scene on the navigation stack and its included files.

- **Save an edit** to replace the code and reload the asset manifest. The scene keeps its current state, held controls, queued input and random sequence. Changing `:initial` alone does not add fields to existing state.
- **Press F5** in the focused window to reload the active scene from disk and start from its new `:initial`, even without a file change. This skips migration, clears held controls and pending gameplay effects, and preserves the scene stack and pause state. F5 is enabled only in desktop sessions with live reload. Holding it does not repeat the reset.
- **Fix a compile or migration error** and save again. The old scene stays active on failure. Check the overlay or stderr for details. Restoring a missing include also triggers a retry.

Reset leaves saved progress intact and discards profile writes from recompilation. Ordinary reload commits staged profile changes only after the new code and migration succeed. Reset starts a fresh random sequence using the new program's initialization. Use `(random/seed 17)` at the top level or set `GLYPH_RANDOM_SEED` before launch for repeatable resets. Ordinary reload restores the previous random sequence before calling the migration hook, so any random draws inside that hook advance it.

### Migrating live state

Suppose the previous game stored only `{:score 12}`. Add a two-argument `:migrate` function to carry the score forward and supply the new combo default.

```clojure
(game counter
  :title "Counter" :size [320 180]
  :initial {:score 0 :combo 1}
  :migrate migrate
  :update advance :view draw)

(defn migrate [old initial]
  (assoc initial :score (:score old) :combo (:combo old (:combo initial))))

(defn advance [dt state] state)
(defn draw [state] empty)
```

Saving the edit produces `{:score 12 :combo 1}`. Later edits keep the current combo. F5 starts at `{:score 0 :combo 1}`. This hook migrates live scene state only. Changing a protected game ID or profile schema still requires a restart.

## Arcade Scene Bundle

The expedition launcher contains two revised games and three development prototypes:

```bash
build/glyph --desktop examples/arcade/index.glyph
```

The two-game demo includes:

```text
Comet Courier: six contracts in two three-delivery routes, bonus rings, fragile cargo, one brake burst
Alpine Rush: one 60–90 second course, twelve authored sections, clean gate chains and risky medal lines
```

Each game has a top-left Back button. Circuit Keep, Volt Grid, and Fishing Cove remain prototypes. See [scope and remaining work](docs/ARCADE_IMPLEMENTATION.md). Earlier Comet and Alpine scripts are preserved as `prototype.glyph` beside their replacements.

The arcade bundles Noto Sans and its OFL license, selected original Kenney sprites and licenses, and synthesized WAV cues. It requires no system font installation. Regenerate assets with Python and Pillow, using the original Downloads packs:

```bash
python3 tools/import_arcade_assets.py --source "$HOME/Downloads"
python3 tools/generate_demo.py
```

Records, mute settings, and Comet checkpoints use SDL's portable user-data directory (`SDL_GetPrefPath("Glyph", "Arcade")`), with atomic replacement and a recoverable `.bak` copy. To isolate a playtest profile:

```bash
GLYPH_PROFILE_PATH=/tmp/glyph-playtest.glyphdata build/glyph --demo
```

`cmake --install build --prefix build/demo-package` stages the two-game scripts, assets, and executable. This is a development staging directory: it does **not** yet bundle SDL's shared dependencies or provide a signed distributable.

## Other Examples

Moving rectangle:

```bash
build/glyph --desktop examples/moving-rect/game.glyph
```

Sprite and audio:

```bash
build/glyph --desktop examples/sprite-audio/game.glyph
```

Perfect Shot headless sample in a window:

```bash
build/glyph --desktop examples/perfect-shot-headless/game.glyph
```

## Game tests

Put `*.test.glyph` files in your game's `tests/` directory and run `glyph test` from the game root. The desktop executable runs the suite in one process, without a window or browser. Try the [Moving Rect suite](examples/moving-rect/tests/motion.test.glyph) from this checkout.

```bash
build/glyph test examples/moving-rect
build/glyph test examples/moving-rect/tests/motion.test.glyph
```

By default, Glyph runs independent files in parallel with up to one worker per logical CPU. Each file has its own VM and runs its cases in declaration order. Glyph prints each result as the case finishes. The final summary includes elapsed wall-clock time in seconds (real). Use `glyph test --jobs 2` to limit concurrency or `glyph test --jobs 1` for a serial run.

A test takes a unique name and a zero-argument function. Use ordinary Glyph definitions, includes, and functions to share setup or generate inputs. For example, a game with a jump action could use this file.

```clojure
(def jump [[:press :jump] [:wait 5] [:release :jump]])

(test "jump and land"
  (fn []
    (test/expect (:grounded (test/state)) "starts on the ground")
    (test/play jump)
    (test/eq (:grounded (test/state)) false)
    (test/snapshot "airborne" {:state (test/state) :view (test/view)})
    (test/play [[:wait 90]])
    (test/eq (:grounded (test/state)) true)))
```

### Assertions and fixtures

- `(test/eq actual expected)` compares maps, vectors and scalars using Glyph equality, including its absolute numeric tolerance of 0.0000001. Failures report the case, tick and first differing key or index.
- `(test/expect condition "message")` checks truthiness. The message is optional.
- `(test/snapshot "name" value)` compares plain data to a checked-in fixture. Snapshot a whole state, a view, or selected fields such as `[(:score s) (:lives s)]`. Names must be unique within the file and use lowercase ASCII letters, digits, hyphens or underscores.
- `(test/view)` evaluates and validates the current scene's view tree on demand. This checks nodes, assets referenced by the commands, ordering and coordinates at the script level. Pixel output, platform presentation, and audio playback require separate integration tests. Keep view functions pure because each call executes the game's view.
- `(test/state)` reads the current scene's state. `(test/scene)` returns its bundle-relative filename. Values crossing from the game must be plain data, which excludes functions and live image handles.

For `tests/jump.test.glyph`, the example fixture is `tests/jump.test.snapshots/airborne.glyphdata`. Run the following in the game directory to create or intentionally replace fixtures, then review the changes and commit them with the tests.

```bash
glyph test tests/jump.test.glyph --update-snapshots
glyph test
```

A normal run fails on missing, invalid or mismatched fixtures. Update mode writes the encountered snapshots only after all selected tests pass. Each file contains one data literal, with the same 4 MiB and 64-level nesting limits as the profile decoder. The runner discovers suites recursively in sorted order or accepts a single `.glyph` file. Failures, empty selections, files without tests and cases without assertions return a nonzero exit code.

### Starting a game

Each case gets a fresh session. The first game operation loads `game.glyph` at tick zero. To choose another entry or provide initial conditions, call `test/start` once before other game operations.

```clojure
(test/start "index.glyph" {:seed 42 :epoch 1704067200 :profile {:level 3}})
```

The options map and each field are optional. Each scene starts with RNG seed 1 by default. The clock starts at 2000-01-01 00:00:00 UTC and advances one second every 60 ticks. Both seed and Unix epoch accept unsigned 32-bit integers. The in-memory profile begins empty and is shared across scenes within a case. Options apply before the game evaluates its initial state. The test file runs in a separate VM, so you can also include game logic and test pure functions without loading a scene.

An entry path is relative to the project root. Starting at the suite's directory, the runner uses the parent of the nearest `tests/` directory or the first directory containing `game.glyph`, whichever it encounters first. Otherwise it uses the suite's directory. Includes resolve relative to their containing file within that root.

### Input replay

`test/play` accepts a vector of steps. Each event applies before one fixed 1/60-second update. The runner processes scene navigation after each update. Simulation runs without sleeping.

| Step | Effect |
| --- | --- |
| `[:wait 60]` | Advance 60 ticks with current controls. |
| `[:press :jump]`, `[:release :jump]` | Hold or release a logical action. |
| `[:key :jump]` | Press then release over two ticks. |
| `[:axis :move-x -0.5]` | Set an axis until changed. Use zero to center it. |
| `[:down 10 20]`, `[:move 15 25]`, `[:up 20 30]` | Drag in logical game coordinates. |
| `[:tap 10 20]` | Pointer down then up over two ticks. |
| `[:cancel]` | Cancel a pointer contact. |
| `[:frame [:press :jump] [:axis :move-x 1]]` | Apply several single-tick events before the same update. |

## Profiling frames

For deterministic desktop scenarios with isolated saves, warm-up, sample windows and JSON or CSV output, see [Reproducible desktop scenarios](docs/BENCHMARKS.md).

Press **F3** in the SDL player to toggle the profiler, or launch with `GLYPH_PROFILER=1`. Embedded hosts can call `SDLSession::setProfilerEnabled(true)`. After starting a browser player, call `mod.ccall("glyph_profiler", null, ["number"], [1])` on its Emscripten module. Pass zero to disable it.

For console-only profiling, set `GLYPH_PROFILER=console` in the desktop environment. Games declaring `:diagnostics :console` also route F3 and embedded profiler output to the console. Each completed frame produces one JSON object on stderr alongside any diagnostics. Filter lines beginning with `{` and keep captures local. In a browser embedder, supply the Emscripten module's `printErr` callback to collect those lines. The profiler leaves the game canvas and capture targets clear of debug graphics in console mode. The game pause menu follows its separate pause policy.

The panel shows the previous completed frame. The graph tracks up to 120 intervals between presentations, newest on the right, with a 16.67 ms reference line. P95 is the 95th percentile of those intervals. Intervals include time spent waiting and drawing the panel. Stage timings are elapsed milliseconds on the CPU. Draw covers SDL submission and game overlays. Present can include vsync waits. Neither measures GPU execution directly.

Update sums fixed ticks. View measures script construction of the render tree. Compile converts that tree into draw commands. Steps and slots show VM evaluation and collection budget consumption across update and view. Slots count logical work and cannot be converted directly to heap bytes.

Frame counts actual SDL presentations since session start. The command buffer shows reserved draw-command storage in KiB. RSS, Apple physical footprint and Wasm heap capacity are separate measurements in MiB. Unavailable fields read `NA`. See [CPU and memory costs](docs/BENCHMARKS.md#find-cpu-and-memory-costs) for allocation counters, resource inventory and bounded function attribution.

Text shows per-frame SDL_ttf cache hits, misses and evictions plus estimated resident KiB. Moving a label reuses its texture. A different string, font, pixel size or filtered color requires a matching entry. Each renderer keeps up to 128 labels within a 4 MiB budget for RGBA pixels and text keys. Actual driver memory may differ. Resource release and texture resets empty the cache.

For CSV output without a window, run

```bash
build/glyph --profile tests/benchmarks/dots/game.glyph --frames 600 > dots.csv
```

This runs one fixed step per frame without sleeping or polling input. It includes the first frame and defaults to 600 frames. CSV rows include update, view and compile times, ticks, VM work, command count and scene depth. Use the live panel for rendering and presentation costs. See the [benchmark guide](tests/benchmarks/README.md) for allocation and browser comparisons.

## Headless Mode

Use `--run` when you want a deterministic command-line summary instead of a window. `--frames` controls how many fixed `1/60` update steps execute.

```bash
build/glyph --run examples/moving-rect/game.glyph --frames 60
```

Expected output includes:

```text
state: {:x 100}
draw-commands: 2
```

Asset/audio example:

```bash
build/glyph --run examples/arcade/index.glyph --frames 2
```

The summary reports asset, draw-command, and queued-audio counts for the current scripts.

## Evaluate A Glyph Expression

```bash
printf '%s\n' '(+ 1 2 3)' | build/glyph
```

## Asset Support

The current SDL desktop runtime supports:

```text
sprites: PNG/JPEG via SDL_image, with PPM (P3) and BMP fallbacks
text: TTF via SDL_ttf, with a built-in bitmap fallback
audio: WAV/OGG/etc. via SDL_mixer, plus queued WAV and procedural .tone/.music fallback
```

The example `.tone` files are plain text:

```text
frequency seconds volume
```

Example:

```text
720 0.16 0.35
```

## Troubleshooting

If CMake cannot find SDL2 on macOS, confirm `pkg-config` sees Homebrew SDL2:

```bash
pkg-config --modversion sdl2 SDL2_image SDL2_ttf SDL2_mixer
```

If that fails:

```bash
brew reinstall pkg-config sdl2 sdl2_image sdl2_ttf sdl2_mixer
```

For CI or SSH sessions without a display, use SDL dummy drivers and a frame limit:

```bash
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  build/glyph --desktop examples/arcade/index.glyph --frames 3
```

## Profile transactions

`(profile/set :key data)` returns false on a failed primary write. The prior value stays visible to `profile/get` and an identical retry attempts the write again. Once the primary is atomically replaced, a backup failure leaves the transaction committed and sets a diagnostic on the store. A later write refreshes `.bak`. This contract covers the local filesystem. Browser hosts still need to persist their virtual files to IndexedDB.

Native hosts can pass `profile::History::KeepPrevious` as the third `ProfileStore` argument to keep the prior verified bytes in `.previous` and receive false on serialization errors. A profile holds up to 4 MiB, with up to 1 MiB per encoded value.

Native games can declare `:profile-schema 2` to validate the record stored under their game ID. Use a map with a positive integer `:schema` field. Older records without the field are accepted. Read `(profile/status)` in the first update. With `:ready` or `:recovered`, load your record normally. With `:damaged`, `:future` or `:unavailable`, the store refuses writes and the game owns its recovery screen. Both primary and backup are inspected before restoration, and original files are preserved as numbered `.recovery` copies. Restart to change the protected game ID or schema.

## Browser player

With Bash, Git, Python 3, CMake and Ninja installed, run the following from the Glyph checkout. The first build downloads a pinned emsdk into the ignored build directory if Emscripten 4.0.23 is not active. Activation stays local to the script. The first build also needs network access for Emscripten ports.

```sh
tools/build-web.sh
```

The Release build uses native WebAssembly exception handling by default. For older browsers or embedded WebViews without support, run `tools/build-web.sh --no-wasm-exceptions` to use Emscripten's JavaScript-assisted exception handling. Run `tools/build-web.sh` again to restore the default. Both commands replace the same player files. Direct CMake builds can set `-DGLYPH_WEB_WASM_EXCEPTIONS=OFF` or `ON`.

The player files are `build/web/player/index.html`, `glyph.js`, and `glyph.wasm`. To add a game, use Python 3 with the bundle root, entry relative to that root, stable game ID, and destination. The packager copies the game files and lists them in `game.json`.

```sh
python3 tools/package_web.py examples/arcade index.glyph arcade build/web/player/games/arcade
python3 tools/package_web.py examples/sprite-audio game.glyph sprite-audio build/web/player/games/sprite
python3 -m http.server 8000 --directory build/web/player
```

Open the [arcade](http://localhost:8000/) or [sprite-audio](http://localhost:8000/index.html?game=games/sprite/game.json). Deploy the player directory to a static HTTP host that serves `.wasm` as `application/wasm`. Manifest paths are relative to the page, and the listed files are relative to the manifest.

To swap in a nested entry, keep the arcade bundle root so the scene can still load its shared `../assets` directory.

```sh
python3 tools/package_web.py examples/arcade comet-courier/game.glyph comet build/web/player/games/featured
# Later, replace the game at the same URL.
python3 tools/package_web.py examples/sprite-audio game.glyph sprite-audio build/web/player/games/featured
```

Reload [the featured game](http://localhost:8000/index.html?game=games/featured/game.json) after each command. Only files in the current manifest are loaded. Reuse the game ID across releases to keep progress on the same origin. Choose a different ID for independent records. When browser storage is unavailable, the player displays a notice and keeps progress for the current session.

Click, tap, or press a key to enable audio. Switching away pauses the game. On return, use Resume in the pause menu. Quit ends the session and displays Replay.

Run the browser checks against an existing player build with the following commands in a Python virtual environment.

```sh
python -m pip install playwright==1.58.0 Pillow
python -m playwright install chromium firefox webkit
python tests/web/smoke.py build/web/player chromium firefox webkit
```

With Google Chrome installed, run the mobile emulation checks. They use iPhone 13 and Pixel 7 screen sizes, pixel ratios, and touch input. Each check starts with suspended audio, taps to unlock it, measures synthesized audio output, rotates the viewport, and taps an arcade cabinet.

```sh
python tests/web/smoke.py build/web/player chrome-mobile
```

## Platform Notes

The engine code stays on the SDL path for desktop and mobile. macOS, Windows, Linux, iOS, and Android should use the same game/runtime primitives; platform packaging is still a separate build-system task.

Windows developers can install SDL dependencies through vcpkg or prebuilt SDL development packages, then expose the matching `pkg-config` files or CMake package paths before configuring Glyph.

iOS and Android should build SDL2, SDL_image, SDL_ttf, and SDL_mixer for the target platform and link the same Glyph runtime sources into the app shell.

## Current Limits

The SDL target now supports windowed rendering, input, PNG, TTF, WAV/mixer-backed sound, live reload, and scene-stack navigation. The browser target loads static game bundles and saves per-game progress in IndexedDB.

## Gameplay capture

Place `(capture-boundary)` after the lit world and before controls. On a press, keep `(capture-frame)` in state, draw it with `(draw-image h)`, then release with `(image-release! h)`. See the [API, errors and support matrix](docs/gameplay-capture.md) and [moving example](examples/capture/game.glyph).

For durable images, use the [private image store and ordered manifest](docs/private-images.md). The [album example](examples/private-images/game.glyph) restores the latest saved image and compares it with a new capture.

Prepare a metadata-free PNG and register visible share or save controls using the [PNG export API](docs/png-export.md). Run the [Light Crossing PNG example](examples/png-export/game.glyph) to try the routes available on this host.

## Grid lines

Run `build/glyph --desktop examples/grid-lines/game.glyph` for a [dense example](examples/grid-lines/game.glyph).
Require `{"api":1,"common":["gridLines"]}` in the [player requirements](docs/BUILD_RECORDS.md).
Check for literal `true` in desktop `--capabilities` or web `capabilities.json` before using this option.
Older players may silently ignore unknown fields. Omitting `:grid` keeps the ordinary line renderer.

```clojure
(line :x1 10 :y1 8 :x2 37 :y2 24 :width 1 :grid 0.5 :color "#b0976d")
(line :from [10 8] :angle 0 :length 27 :grid 1 :color "#fff")
```

- The lattice starts at local (0, 0). Resolve angle and length first. Snap both endpoints to the nearest multiple of the spacing on each axis. All half ties go toward positive infinity.
- Step one cell along the longest axis, rounding the interpolated other coordinate to the nearest cell. Include both ends. Reversal visits the same cells in reverse order. A collapsed stroke stamps once. Separate strokes each stamp their shared vertex.
- Transform each sample through the current camera and transforms, then round to a logical pixel. This pixel is the top left of an axis-aligned square. Rotation moves the anchors. Zoom and uniform scale multiply the local width (default 1), rounded to at least one pixel. Zero scale draws nothing. Clip each square to the viewport without changing sampling phase. Overlapping stamps draw in order. Set colors and offset highlights in the view.
- Spacing and width must be positive finite numbers. Each endpoint coordinate divided by spacing must have magnitude at most 2³⁰. The snapped stroke may contain up to 65,536 samples including offscreen cells. Compilation rejects larger requests.
- Keep scripted rectangles for half-open row strokes. From (0, 0) to (4, 2), that rule stamps (0, 0) and (2, 1). The inclusive rule adds (1, 1), (3, 2) and (4, 2). Shortening the endpoint alone cannot recover the row spacing.

## Local time and scene lighting

`(time/now)` reads the device clock once and returns a map with local `:year`, `:month` (1–12), `:day` (1–31), `:day-of-year` (1–366), `:hour` (0–23), `:minute`, and `:second`. The same map contains `:epoch`, whole seconds since the Unix epoch. Use the update function's `dt` for elapsed game time.

Declare a PNG or BMP in the scene's asset manifest. `(color/sample :daylight x y)` returns a `"#rrggbb"` string from that bitmap. Coordinates are pixels from the top left. Fractional coordinates round down and out-of-range coordinates clamp to the nearest edge. Sampling uses RGB and ignores alpha. The first call decodes the bitmap, and later calls reuse it until the scene reloads.

```clojure
;; The map has 24 columns (hours) and 12 rows (months).
(let [now (time/now)
      light (color/sample :daylight (:hour now) (- (:month now) 1))]
  (group
    (color-filter :tint light (world state))
    (menu state)))
```

`color-filter` accepts one or more children, including a single sprite, a camera or a whole view. It rotates hue (`:hue`, degrees), scales contrast around mid-gray (`:contrast`, 1 by default, 0 for flat gray), adds brightness (`:brightness`, −1 to 1, default 0), then multiplies RGB by `:tint` (`"#rgb"` or `"#rrggbb"`, default white). Filters compose from the innermost child outward and preserve sprite transparency. Siblings outside the filter keep their own colors.

Run `glyph --desktop examples/seasonal-light/game.glyph` to see a 96-column daylight map sampled by quarter-hour and month. The sky, ground and five trees share the sampled tint while the menu label stays white.

### Lamps and glow

For pixel art, use `(lighting :pixel-aligned true :ambient "#505050" ...)`.
Light samples follow the logical pixel grid as the camera moves. At integer
presentation scales each logical lighting sample expands to a uniform block.
A glow inside the group inherits the setting. Use `:pixel-aligned true` on a
standalone `glow` to match it. The default continues to use smooth lighting.
Accelerated pixel lighting caches a logical-resolution lightmap. Software
rendering uses bounded, reusable halo textures with nearest-neighbour scaling.
The stock capability name is `pixelAlignedLighting`.

Put the world and its clear inside a single lighting group. Draw the HUD afterwards.
Use a sampled daylight colour as ambient to combine lamps with the seasonal clock.

```clojure
(defn view [state]
  (let [power (if (:lamp-on state) 1 0)]
    (group
      (lighting :ambient "#384467"
        (clear "#aec288")
        (rect :x 0 :y 104 :w 320 :h 12 :color "#dec399")
        (rect :x 158 :y 80 :w 4 :h 30 :color "#735034")
        (point-light :x 160 :y 80 :radius 56 :color "#ffcb81" :intensity power))
      (glow :x 160 :y 80 :radius 12 :color "#ffda8c" :intensity power))))
```

- `lighting` defaults to ambient `"#555"`. Groups cannot nest. A point light affects the whole group regardless of its position in draw order.
- `point-light` and `glow` take a centre (`:x`, `:y`), a positive `:radius` in logical units, optional `:color` (white by default) and `:intensity` from 0 to 1 (default 1). Both follow cameras and transforms. Glow draws a soft halo in place and works on its own.
- In smooth mode the accelerated renderer caches a half-resolution lightmap until the lights, ambient colour or logical viewport change. Software renderers, devices without compatible render targets and groups drawn over earlier artwork use ambient tint and soft halos automatically. Light crosses scenery without casting shadows.

## Local macOS app export

On Apple Silicon with Homebrew SDL2 compatibility libraries, Xcode command line tools and Python 3.12+, stage a fresh App.app/Contents with Resources and Info.plist. Set CFBundleExecutable, CFBundleIdentifier, CFBundlePackageType (APPL), GlyphEntry (a scene filename in Resources), GlyphProfileDirectory and GlyphProfileFile. Keep MacOS and Frameworks absent. Run `python3 tools/package_mac.py App.app` to build the player, collect notices, relocate libraries and ad hoc sign the app for local testing. This preset supports PNG, WAV and Vorbis. It downloads verified sources on first use. Run `python3 tests/mac_bundle.py` for a complete example and isolated launch.

## Offline web startup

After staging the player and games in a dedicated public directory, run `python3 tools/offline_web.py build/web/player`. Deploy the complete directory together over HTTPS or localhost. This adds a versioned service worker and registers it from index.html. All public files except the Notices directory and the worker itself are cached for play. Rerun after changing any staged file. Use `--namespace` to retain an existing cache prefix. Each URL scope has its own cache. A failed integrity check keeps the last installed release available.

Browser hosts can call `player.inspectProfile(bytes, ":game-key", maxSchema)` before replacing a stored backup. Pass a Uint8Array and the profile keyword, including its colon. The result is `valid`, `future` or `damaged`. Inspection uses the native data parser and makes no writes. Preserve both originals if either requires a newer reader.

The stock web player imports a game's IDBFS profile once and then stores revision-checked primary and backup bytes in IndexedDB. An older tab cannot replace migrated progress. Embedders can create one session with `player.createProfile(id, {database, lockPrefix, key, schema, onConflict})`. Pass the same database and lock names when upgrading an existing deployment. Call `await session.restore()` before starting the game. An empty path with status `locked` or `recovery` means persistent writes are disabled. Keep temporary play separate. Call `session.save()` from saveProgress and await `session.pending` before an intentional reload. A failed transaction disables further writes and invokes onConflict.

## Canvas-only web export

The exporter ensures the current web build before staging. Run `python3 tools/export_web.py examples/moving-rect build/rect-site --config rect.json` with a fresh site directory. A minimal rect.json contains

```json
{"title":"Moving Rect","size":[360,640],"id":"rect","entry":"game.glyph","background":"#0b1219"}
```

This export fixes the game identity and entry, includes offline support and displays only a canvas. It ignores query-string game selection. Supply `profile` with the createProfile options and `namespace` and `gateKey` to retain existing storage names. Optional `sessions.locked` and `sessions.recovery` are serialized Glyph profiles for isolated play. Optional `retry` maps flat filenames including retry.glyph to base64 file contents. The fallback runs from memory when fetching or starting the game fails. In a locked session, setting `:host-retry` to true reloads the page. Errors before the WebAssembly runtime loads require a browser reload.

## Version and setup checks

Run `python3 tools/doctor.py desktop --ensure` to build the selected checkout incrementally and verify the resulting player. Substitute `web` for the browser build. Use `--built` for verification alone or omit both flags to check declared features and prerequisites. `build/glyph --capabilities` reports the linked desktop features.

See [building from a selected checkout](docs/BUILD_RECORDS.md) for a neutral consumer example, mobile package outputs, offline mode, feature requirements, optional historical pins and release provenance. The [v1 build record](docs/build-record-v1.schema.json) identifies dirty trees and binds the configuration to artifact hashes.

For packaged Mac regression tests, `tools/mac_visit.py` drives a local debug app through SDL. Supply an isolated profile, a fresh results directory and a mapping from presentation numbers to SDL key names or `capture`. It reads BMP frames from the renderer before presentation. The default dummy driver filters synthetic focus-loss events. Set `visible=True` to exercise a real window with normal focus events. The test library is built outside the app and never packaged. This checks SDL handling, not OS keyboard delivery. See `tests/mac_bundle.py`.

## Runtime limits

Each top-level script expression, game update and view starts a new work budget.
Calls from native collection functions share it. The defaults in
`script::VM::limits` are 1,000,000 evaluation steps, 512 active evaluation
frames and 128 nested script calls. An evaluation step counts a visited AST
expression or an entry through VM::call. Fast-path argument reads are included
in the enclosing expression. Embedders can lower these limits before evaluation.

The default maximum for a generated range or dynamic collection is 65,536
entries. The VM also budgets 262,144 collection slots across dynamic literals,
for, range, vector builders, map updates and higher-order collection operations.
Filtering charges the input length. These are conservative work estimates.
They do not measure bytes or bound every native operation. Source forms are
limited to 65,536 children or map entries and 128 levels of nesting. Map paths
also allow 128 levels. Keep games from trusted sources.

A view can visit 16,384 render nodes, including vectors and nil, with at most
128 levels. Text sizes must be positive and at most 512. The SDL host retains
up to 32 sizes per font. Scene navigation permits 32 stacked scenes including
the root. An excessive push reports a diagnostic and leaves the current scene
active. Pop completed scenes before starting another run.

For staged game exports, native SDK setup, release receipts and test drivers, see [Packaging a staged game](docs/release.md).
