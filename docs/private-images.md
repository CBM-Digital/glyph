# Private images

Look for `privateImages: true` in desktop `--capabilities` or web `capabilities.json`. This feature stores opaque logical images locally for the active game and profile. It does not publish files or request access to a photo library.

## Try Light Crossing Album

Run `python3 tools/desktop.py run examples/private-images/game.glyph`. For an isolated desktop album set `GLYPH_PROFILE_PATH` to a new profile filename before launching. Reuse that filename on restart.

1. Press the moving scene to freeze the preceding lit frame without the pink bar.
2. Press the right half above the bottom 40 pixels to keep it. The example saves, commits the new order, releases the capture and displays the newly loaded image. Wait for the image to return after the dark busy screen.
3. Restart to see that image again. Press it to resume motion, then press again to freeze a second frame.
4. Press the left half to compare the new capture on the left with the last saved image on the right. Press again to leave comparison. Press the bottom 40 pixels while frozen to discard the capture.

Amber indicates quota exhaustion. Red indicates another failure. The example retains the error keyword in state. See [the executable source](../examples/private-images/game.glyph) for the polling loop.

## Request contract

Start one request at a time in update. Store its token in transient state and call `(image-result token)` during subsequent updates until it returns a terminal result. Polling drives the operation. Finish polling before changing scenes or quitting. A second request while busy gets a token that reports `:busy`. A terminal result remains readable until the next accepted request. Request tokens and image handles are session values. Only durable IDs belong in saved game data.

| Call | Successful `:value` |
| --- | --- |
| `(image-save! h)` | New opaque string ID. The source can be a capture or loaded image. Pixels are copied at request time. |
| `(image-list)` | Unordered vector of maps with `:id`, `:width`, `:height`, `:bytes` (encoded image bytes, excluding index and manifest). Includes unreferenced objects. |
| `(image-load id)` | Immutable drawable handle. One loaded handle can coexist with one capture. |
| `(image-manifest)` | App-ordered vector of unique durable IDs. Initially empty. |
| `(image-manifest-set! ids)` | True after atomic commit of the entire ordered vector. All IDs must exist. |
| `(image-delete! id)` | True after deletion. Referenced objects are protected. A loaded handle stays usable. |
| `(image-collect!)` | Count of removed objects. Preserves committed IDs and objects staged since the last successful manifest commit in this session. |

Poll results are `{:status :pending}`, `{:status :ok :value ...}` or `{:status :error :error ...}`. Check status even for empty lists. Errors include `:busy`, `:invalid-request`, `:invalid-image`, `:invalid-manifest`, `:missing`, `:referenced`, `:quota`, `:unavailable`, `:io`, `:corrupt` and `:conflict`. On conflict, reopen the session and reread the manifest. On corrupt or unavailable storage, keep the current state and avoid collection.

Use `(image-valid? h)` and `(image-release! h)` for either kind of handle. Releasing a handle leaves the durable object intact. Use consecutive image nodes first, with optional top-left logical coordinates and positive scale. The playback background is black and controls can follow the images.

```clojure
(group
  (draw-image photo :x 0 :y 45 :scale 0.5)
  (draw-image old :x 160 :y 45 :scale 0.5)
  (rect :x 144 :y 152 :w 32 :h 8 :color "#ff2080"))
```

## Commit and recovery

The media manifest is the sole authority for retention. Read it on startup. Save the new image, wait for the ID, then submit the desired order. Only replace the app's committed order after `:ok`. Collect after that acknowledgement or after reading the committed manifest on startup. A crash between save and commit leaves an unreferenced object that startup collection can retire. A failed manifest update leaves the prior order intact. If a separate profile key mirrors IDs, treat it as a cache. Profile writes, backups and recovery are independent and cannot protect objects from collection.

The store uses a versioned checksummed archive with lossless opaque RGB runs. It limits each app/profile to 4,096 objects and 16 MiB including the object index, with separate room for the ordered IDs. Each operation reads the bounded archive and mutations rewrite it. Allow temporary space for the replacement. Large albums can stall a frame, especially on desktop where file operations are synchronous.

Desktop scopes the archive by profile path and entry game ID, holds a writer lock and replaces the flushed archive atomically. Browser scope includes the origin, profile database, profile ID and entry game ID. A separate IndexedDB transaction compares revisions and acknowledges writes on completion. The browser can evict data. A fresh session with no archive sees an empty manifest and old IDs return `:missing`. Offline relaunch also requires a cached player and bundle. Use separate origins for mutually untrusted web apps. Scope names provide logical separation, without encryption or protection against other code running under the same origin or OS account.

## Verification

| Target | Checks |
| --- | --- |
| macOS SDL software and Metal | Exact RGB equality after destroying and reopening the game and store, 320×180 logical dimensions, half-size comparison with controls, app and profile isolation, writer lock, ID profile round-trip, quota, missing objects, torn temporary file, invalid manifest, deletion, collection and stale handles |
| Chromium WebGL with SwiftShader enabled | Decoded screenshot equality across browser process restart with server stopped, half-size comparison, separate origin, aborted manifest transaction, injected quota error and database eviction |
| Headless, mobile, other browsers | Headless requests report unavailable. Mobile and other browsers are unverified. |

```sh
python3 tools/desktop.py test
build/glyph_platform_tests --frames metal
tools/build-web.sh
# With Pillow and Playwright Chromium installed
python3 tests/web/private_images.py build/web/player
python3 tests/web/capture.py build/web/player
```

## Image previews

Discover `imagePreviews: true`. Call `(image-preview source width height)` in update, then poll `(image-result token)` exactly as for `image-load`. Supply a durable ID, current capture or full loaded handle. Success returns an independent immutable drawable handle. Use `(image-valid? h)` and `(image-release! h)`. Up to eight previews coexist with one full load and one capture. Positive integer dimensions up to 320×180 and no larger than the source on either axis are supported. Errors include `:invalid-size`, `:preview-limit`, `:invalid-image` and the usual store errors. Request sequentially and retain handles during motion.

Draw with `(draw-image h :x 20 :y 30 :scale 1)` in ordinary layer order, including inside cameras and transforms or after a capture boundary. Reduction averages opaque RGB by exact source pixel overlap, rounding ties up, once at request time. Present at scale 1 with integer coordinates for stable logical pixels. Releasing or deleting the source leaves existing previews intact. Renderer reset invalidates handles.
