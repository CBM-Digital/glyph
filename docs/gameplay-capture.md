# Gameplay capture

Run `python3 tools/desktop.py run examples/capture/game.glyph`. Press anywhere to freeze the moving square and light. The pink bar disappears. Press again to release the image and return to the moving scene. The simulation keeps advancing behind the frozen view.

## Integration

Use the `gameplayCapture` boolean in desktop `--capabilities` or web `capabilities.json` to select a compatible player. Within a running game, `(capture-supported?)` reports renderer target support. It is false during script loading and in headless mode. Allocation can still fail.

Place exactly one `(capture-boundary)` after a clear and all world drawing, outside lighting, transforms and cameras. Omit it on frames that should be ineligible. A group can contain the following sequence.

```clojure
(group
  (lighting :ambient "#556691"
    (clear "#497197")
    (camera :x 0 :y 0 :zoom 1
      (rect :x 134 :y 80 :w 20 :h 20 :color "#ffdc75")
      (point-light :x 160 :y 90 :radius 72)))
  (capture-boundary)
  (camera :x 0 :y 0 :zoom 1
    (rect :x 12 :y 12 :w 32 :h 8 :color "#ff2080")))
```

- Call `(capture-frame)` in update on the press edge. It returns an opaque immutable image of the most recent completed SDL presentation or `nil`. Several updates can share that presentation. Skipped presentations do not advance it. A presented view with no boundary clears eligibility. SDL2 supplies no physical scanout acknowledgement.
- Keep the handle in scene state. Use `(image-valid? h)` before drawing. Use `(draw-image h)` alone or first in a group, followed by ordinary controls, including camera groups and sprites. For example, `(group (draw-image h) (rect :x 12 :y 12 :w 32 :h 8 :color "#ff2080"))`. Playback cannot contain a capture boundary. A stale image draws black behind any controls.
- `(image-release! h)` invalidates every alias and returns true once. Invalid arguments return false. Release before retaking. Dropping the last script reference leaves the slot busy. Scene replacement discards handles and hot reload maps them to nil. Handles cannot be serialized to a profile.
- `(capture-error)` returns nil after successful capture. Failures are `:no-frame` (no eligible presentation), `:busy` (one handle already live), `:unavailable` (target or copy failed), `:invalid-image` (invalid playback), or `:context-lost` (SDL reset). Query immediately after failure. A failed world target falls back to direct presentation with capture unavailable.

Opting in renders the world at logical size, including accelerated lighting, then copies it with nearest sampling before UI, pause, diagnostics and margins. Subpixel detail can differ from direct rendering. The handle pins the source texture without a CPU readback. A second target is allocated only if another world is presented while pinned. Release permits reuse. At 320×180 each cached 32-bit target uses 225 KiB plus driver overhead. The usual renderer-specific lighting differences still apply.

## Support and verification

| Host | Verified behavior | Loss behavior |
| --- | --- | --- |
| macOS SDL Metal | Logical capture, UI playback, resize, release, suspension | Injected SDL target reset invalidates handles. Present a fresh world to retake. |
| macOS SDL software (dummy video) | Same checks using software lighting | Same SDL reset behavior |
| Chromium WebGL (Playwright, SwiftShader enabled) | Decoded PNG screenshots, UI sprite, resize, release, blur and resume | Forced WebGL loss stops the session and reports an error. Reload starts fresh. |
| Headless | API exists, no presented pixels | Capture returns nil |
| Mobile, other browsers and drivers | Untested | No guarantee |

The tests compare each backend against its own immediately preceding moving presentation. Desktop reads the window buffer just before SDL present. Chromium gates animation frames around input and decodes screenshots. The only expected change is replacement of the solid pink control with the underlying flat background and any explicitly added playback control. Sizes include 320×180, 773×491 and 640×360.

```sh
python3 tools/desktop.py test
build/glyph_platform_tests --frames metal
tools/build-web.sh
# With Pillow, Playwright and its Chromium installed
python3 tests/web/capture.py build/web/player
```

## Proposed later API only

These operations are not implemented. Keep durable identifiers separate from live image handles. Each operation would return a request token. Poll with `(image-result request)` for a map with `:status` of `:pending`, `:ok`, `:cancelled` or `:error`, and `:value` or `:error` as applicable.

- `(image-save! h)` stores lossless logical pixels privately for this app and returns an opaque serializable ID on success. `(image-list)` returns IDs with dimensions, `(image-load id)` returns a live handle using the same draw, validity and release contract, and `(image-delete! id)` deletes the durable object. IDs never expose paths. Loading into a busy slot fails. Deletion leaves an already loaded image valid. Failures include `:quota`, `:missing`, `:busy`, `:unavailable` and `:io`. Failed writes leave existing objects intact.
- `(image-export! h scale)` and `(image-share! h scale)` request PNG output only from an explicit user gesture. Enlarge by a positive integer with exact pixel replication. Browser hosts must invoke the picker or share sheet during native activation, using a prepared payload or a fresh confirmation gesture if needed. No automatic download or share on capture. Report `:gesture-required`, `:invalid-scale`, `:too-large` or `:unsupported` when appropriate. Dismissing a picker yields `:cancelled`. Keep the original unchanged and pin accepted input until completion.
