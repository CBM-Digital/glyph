# Gameplay capture

Run `python3 tools/desktop.py run examples/capture/game.glyph`. Press anywhere to freeze the moving square and light. The pink bar disappears. Press again to release the image and return to the moving scene. The simulation keeps advancing behind the frozen view.

Press Space to freeze with a green marker above the square. The example uses its captured coordinates even as simulation continues to advance.

## Presentation tags

Check `captureTag: true` alongside `gameplayCapture`. In the view, pass the coordinates used to draw the world.

```clojure
(group (clear "#17334a")
       (rect :x x :y y :w 20 :h 20 :color "#ffdc75")
       (capture-boundary :tag [x y]))
```

In update, obtain `h` from `(capture-frame)`. Read `(capture-tag h)` in update or view. The tag and pixels belong to the same completed presentation. Extra simulation ticks and skipped presentations leave both unchanged. Resize replay uses the original commands. A new presentation without a boundary removes eligibility for a new capture. A busy request or later presentation leaves a pinned handle intact.

The tag accepts plain data including finite numbers, booleans, keywords, strings up to 4096 bytes each, vectors and maps. The limit is 1024 values including containers, with nesting up to 16 levels below the root. Functions and image handles are rejected. An omitted or nil tag returns nil, as do invalid, released, reset or preview handles. Check `image-valid?` to distinguish a stale handle. To carry a numeric tuple into a private image, see [durable tags](private-images.md#durable-tags). PNG output is always pixel-only.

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
- Keep the handle in scene state. Use `(image-valid? h)` before drawing. Use `(draw-image h)` anywhere in the ordinary 2D layer order. For example, `(group (clear "#88aacc") (capture-boundary) (draw-image h :x 20 :y 30))` excludes the image from the next capture. A stale image is skipped and sets `:invalid-image`. A view starting with an image and no boundary has a black background. See [image previews](private-images.md#image-previews) for deterministic reduction.
- `(image-release! h)` invalidates every alias and returns true once. Invalid arguments return false. Release before retaking. Dropping the last script reference leaves the slot busy. Pushing a child scene keeps the parent’s pinned texture available on return. Each stacked scene can retain one such texture. Popping or replacing a scene discards its handles, and hot reload maps them to nil. Handles cannot be serialized to a profile.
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

## Storage and export

[Private images](private-images.md) covers durable objects, the ordered manifest and side-by-side playback. [PNG export](png-export.md) describes preparation, gesture-bound controls and host results for both captured and loaded handles.
