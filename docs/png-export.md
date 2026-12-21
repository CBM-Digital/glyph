# PNG export and sharing

Run `python3 tools/desktop.py run examples/png-export/game.glyph`. Press the scene to freeze it. The white mark indicates a ready image. The up arrow opens sharing and the down arrow opens local saving where available. On macOS, the sharing picker also offers **Save PNG…**. Press the preview above the controls to release it and resume motion. The example uses amber for busy, coral for cancelled, blue for handed off and green for verified export.

## Game API

Check `pngExport` in the build capabilities. This means the preparation and input APIs are present. Check each route at runtime before showing its control. On Linux the flag requires a linked SDL2 and GIO portal bridge. Discovery is asynchronous and the available routes can change while the image remains prepared.

- Call `(png-prepare h 3)` once from update. Keep its token in transient state. Both a capture and a loaded private image work. The SDL host copies the pixels immediately. The source handle can be released independently. Keep it if the preview remains on screen.
- Poll `(png-status p)`. During `:preparing`, the host encodes up to four stored DEFLATE blocks per active frame. A 320×180 image at 3× takes six steps and produces a 960×540 opaque RGB PNG of 1,555,923 bytes. Each source pixel becomes an exact 3×3 block. Only IHDR, IDAT and IEND are emitted. The output excludes UI, paths, IDs and ancillary metadata. Scales must be integers from 1 through 16 with at most 8,388,608 output pixels.
- Once `:ready`, query `(png-capable? p :share)` and `(png-capable? p :file)` independently. Draw only the available controls. Call `(png-control! p :share x y w h)` or its `:file` equivalent in **every update while visible**. Coordinates are logical, top-left based and must match the drawn button. Up to two controls can be armed. The call returns a boolean. Registration alone never opens a picker.
- The last update in a simulation batch supplies the controls for presentation. The host consumes the press and release of the same pointer in the same control. Leaving the control before release cancels activation. Suspension, scene changes and successful reloads cancel incomplete presses. No keyboard binding is implicit. Avoid overlapping controls and stop arming them while showing a game-owned pause overlay.
- `:busy` means the host owns an active handoff. Keep the preview. After a terminal result, keep arming the same token for a fresh gesture to retry. The result remains visible until another handoff starts. A short return guard suppresses double taps. Do not prepare again while busy. A competing prepare returns a busy sentinel.
- A handoff belongs to the scene and request that started it. If you push a child scene while sharing, the parent can read the result after the child pops. A new scene can reuse the same token number without inheriting that result.
- `(png-release! p)` retires the token and returns true once. A new accepted preparation also replaces the old token. Released or replaced tokens report `:stale`. An already active host retains its own bytes through completion. Release cannot withdraw files already handed off.

| Result | Meaning |
| --- | --- |
| `:cancelled` | Picker dismissed, browser AbortError or chooser returned without a selection signal |
| `:unsupported` | No host route or selected route no longer available |
| `:failed` | Invalid source or scale, host error, or file verification failed |
| `:handed-off` | Host reported a share handoff. Delivery and recipient actions are unknown. |
| `:exported` | Local file write completed and the entire file matched the prepared bytes on readback |

## Target matrix

| Host | Share | File | Verification |
| --- | --- | --- | --- |
| macOS | NSSharingServicePicker at the pressed control with a custom **Save PNG…** service | NSSavePanel with atomic write and byte verification | Metal and software PNG identity, real picker and panel cancellation, temporary lifetime, local post-approval writer |
| Web | Secure context, permitted web-share policy and positive canShare for the prepared File | Top-level secure context exposing showSaveFilePicker | Chromium WebGL with real pointer input and local substitutes for the external APIs |
| iOS and iPadOS | UIActivityViewController with a source view and popover rectangle | No separate route. System activities may offer Save to Files. | Simulator build |
| Android | ACTION_SEND chooser with a private content URI and temporary read grant | No separate route | Android 35 arm64 emulator, chooser presentation, Back cancellation, cache removal and preview restoration |
| Windows | Windows Share via HWND on supported MSVC builds | IFileSaveDialog | See desktop checks below |
| Linux | Email portal with attachment and mail handler | FileChooser portal | See desktop checks below |
| Other desktop platforms | No native bridge | No native bridge | Routes omitted |
| Headless | No renderer | No renderer | Cannot prepare a drawable |

The stock web lifecycle bridge invokes the host during a trusted pointer release on the canvas. Capability checks use the actual prepared file. There is no automatic download fallback. A browser can restrict sharing even after a positive check. Custom hosts must install the stock lifecycle bridge.

Apple hosts hold a unique temporary PNG until the share service or activity finishes. Android deletes a cancelled file and leaves a selected file in private cache so a receiving activity can open it later. The provider accepts read-only opens of a single generated name. The grant is temporary. Cache files older than one day are swept on the next share. No recipient is chosen by Glyph.

See [Windows and Linux decisions, dependencies and checks](desktop-png.md). The Linux share control opens an email composer. Describe it as “Share PNG by email” on hosts where the route is known, or use a generic share icon like the stock example.

## Reproduce

```sh
python3 tools/desktop.py test
build/glyph_platform_tests --frames metal
tools/build-web.sh
# With Playwright Chromium and Pillow
python3 tests/web/png_export.py build/web/player
# Optional visible AppKit test on macOS 13+
clang++ -std=c++20 -fobjc-arc -Isrc $(pkg-config --cflags sdl2) \
  tests/platform/AppleExportTests.mm src/media/PngExport.cpp \
  -framework AppKit $(pkg-config --libs sdl2) -o build/glyph_picker_tests
build/glyph_picker_tests
```

The AppKit test cancels the real panels and passes the retained data to the production writer at a unique temporary destination. The web test decodes every pixel, checks the chunk list, interrupts a press, denies policy, simulates cancellation and failed readback, and checks that a double tap opens one route. No external recipient or delivery is part of these tests.
