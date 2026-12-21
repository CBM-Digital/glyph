# Desktop PNG bridge decisions

## Windows

Microsoft's [Share source guide](https://learn.microsoft.com/en-us/windows/apps/develop/windows-integration/integrate-sharesheet-send) supports packaged and unpackaged Win32 sources. Use [IDataTransferManagerInterop](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nn-shobjidl_core-idatatransfermanagerinterop) with the SDL HWND for both the manager and UI. The current-view API assumes UWP. Registering a *target* is a different task. No manifest changes are needed for this source.

Prefer the [Common Item Dialog](https://learn.microsoft.com/en-us/windows/win32/shell/common-file-dialog) over a WinRT picker requiring separate owner initialization. Show IFileSaveDialog on the window thread in an STA, request filesystem results and overwrite confirmation, and distinguish ERROR_CANCELLED from other HRESULTs. Save works independently of the Share contract.

Share needs the WinRT projection and working shell services. Stage a real StorageFile for SetStorageItems. DataRequested supplies content, opening the sheet proves nothing, and [ShareCompleted](https://learn.microsoft.com/en-us/uwp/api/windows.applicationmodel.datatransfer.datapackage.sharecompleted) and [ShareCanceled](https://learn.microsoft.com/en-us/uwp/api/windows.applicationmodel.datatransfer.datapackage.sharecanceled) are asynchronous. Require both events at runtime. Keep files available for deferred reads. Installed targets, accepted formats and delivery are outside the game's control.

## Linux

Use the session bus org.freedesktop.portal.Desktop for both ordinary and sandbox launches. [FileChooser.SaveFile](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.FileChooser.html) returns URIs, potentially through the document portal. Write only the selected local file URI, without translating mount paths to host paths. A direct toolkit dialog cannot grant sandbox access.

The [portal catalog](https://flatpak.github.io/xdg-desktop-portal/docs/) has no general share sheet. OpenURI opens a viewer. [Email.ComposeEmail](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Email.html) can compose with attachment_fds and no recipients. Require Email ≥ 3 conservatively (v4 adds activation_token), Unix FD passing and a mail handler where detectable. A backend or client can still reject or ignore attachments. Success means composer handoff only. The portal gives no signal that the client has finished reading.

[Backend selection](https://flatpak.github.io/xdg-desktop-portal/docs/portals.conf.html) is per interface. A compositor backend may need a separate GTK or KDE backend. Probe FileChooser ≥ 1 and Email independently. Subscribe before calling using the modern [Request](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Request.html) token convention. [Parent identifiers](https://flatpak.github.io/xdg-desktop-portal/docs/window-identifiers.html) use hexadecimal XIDs or exported xdg-foreign handles, never Wayland pointers. An empty parent is the fallback when export is unavailable.

## Build and runtime requirements

- Windows desktop builds use SDL2 and COM. MSVC builds additionally use C++/WinRT from a current Windows SDK (10.0.19041 or newer) and windowsapp. MinGW builds provide Save As only. The SDL window thread needs an STA. ShareCanceled sets the runtime floor at Windows 10 version 2004. Opening the file is asynchronous. Keep pumping SDL events. Focus return alone does not complete a transfer.
- Linux builds discover gio-unix-2.0 ≥ 2.52 via pkg-config. Without it neither portal route is built. Install wayland-client, wayland-scanner and wayland-protocols for optional xdg-foreign v2 support. Both Wayland and X11 use SDL2 native window information. The desktop player's `--capabilities` includes `pngExport` when SDL2 and GIO are linked. The Wayland parent helper is optional. Its absence uses an empty parent and leaves both routes eligible. Use `png-capable?` to decide which buttons to draw on the running desktop. A missing bus or service leaves no route. Reprepare after restoring a disconnected bus or changing installed handlers.
- Glyph queries [OpenURI.SchemeSupported](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.OpenURI.html) for mailto without opening a URI. On older portals ordinary launches fall back to GIO default handler discovery. Flatpak and Snap launches conservatively suppress sharing without positive host confirmation. Sandbox permissions and the document mount must permit writing and reading the selected file. A successful composer launch cannot guarantee attachment support in the client.
- Linux probes both routes asynchronously. The image stays `:preparing` until a route is ready or all probes fail. A slow or absent mail handler does not block file saving. A service owner change invalidates cached answers and a replacement triggers fresh discovery. A gesture enters `:busy` during the asynchronous route recheck. Losing focus, resetting, releasing the image or changing scenes before dispatch retires that gesture. After dispatch the native request owns the handoff. D-Bus property, scheme and request calls each have a three-second timeout. Response 1 is cancellation, 2 is failure even if triggered by Escape. Windows Save As is modal. Direct local writes can leave a partial file on I/O failure. Only exact readback returns :exported.
- Pending portal and Windows share requests time out after five minutes. An unanswered request is a failure. The system UI or a recipient may outlive that timeout. Staged files live under Glyph-PNG in Windows temporary storage or glyph-png in the Linux user cache. Confirmed cancellation removes the file. Linux deletes unconfirmed staging on timeout, owner loss or bus disconnect. Successful handoffs and uncertain Windows handoffs retain the file until a later share sweeps entries over 24 hours old. OS cleanup or an exceptionally late read can still prevent access.

## Checks with synthetic data

Run the portable glyph_export_tests target. On Windows run glyph_windows_export_tests.exe in an interactive session. It prints availability and closes the owned file dialog. For manual coverage freeze the example, cancel Share, retry, switch focus and return, then save locally. Never select a recipient. Repeat with an existing packaged host if available.

On Ubuntu 24.04 install the dependencies listed in [the Linux export workflow](../.github/workflows/linux-export.yml). Use a non-root session for Sway. Run from the repository root with a fresh build directory per variant.

```sh
for variant in full no-parent no-gio no-sdl; do
  /usr/bin/python3 tests/platform/linux_build.py "$variant" "build/linux-$variant" || exit 1
done
xvfb-run -a /usr/bin/python3 tests/platform/linux_png.py build/linux-full/glyph
xvfb-run -a /usr/bin/python3 tests/platform/linux_wayland.py build/linux-full/glyph
xvfb-run -a /usr/bin/python3 tests/platform/linux_wayland.py build/linux-no-parent/glyph --no-parent
```

The matrix compares ELF dependencies, the player's report and a consumer requirement for `pngExport`. Only full and no-parent should satisfy the requirement. Each runtime test uses a disposable profile, local cache, private session bus without service activation and a fake portal. No desktop mail client is invoked.

- X11 checks the hexadecimal window ID, delayed replies, focus loss, reset, navigation, duplicate gestures, cancellation, successful save, attachment bytes, missing services, version and mail-handler gating, request timeout, owner loss and bus disconnect.
- Wayland runs SDL as a native client of nested Sway. Xvfb provides Sway's display and synthetic input. The fixture enables unfocused updates so the nested compositor can grant focus after the first buffer. Both variants check service recovery, cancellation and saving. The full build must export a nonempty `wayland:` handle. The no-parent build must supply an empty string.

## SteamOS smoke procedure

1. Use Desktop Mode with a disposable user profile and a stock Linux build. Record the SteamOS version, session type, compositor, player digest and `--capabilities`. Confirm that `pngExport` is true. Record whether the session bus, desktop portal and KDE backend are running. Leave system services and user associations unchanged.
2. Run the following in a terminal from the checkout. Use `SDL_VIDEODRIVER=x11` for the X11 or XWayland pass. Repeat in a Wayland session with `SDL_VIDEODRIVER=wayland` if available. Log an unavailable driver separately.

```sh
work=$(mktemp -d)
GLYPH_PROFILE_PATH="$work/profile.glyphdata" XDG_CACHE_HOME="$work" \
  SDL_VIDEODRIVER=x11 build/glyph --desktop examples/png-export/game.glyph
```

3. Confirm motion, freeze the preview and release it during preparation. Freeze again. Record File and Share visibility independently. With no mail handler the file button should still work if FileChooser is present. Never select the share button, choose a recipient or send anything.
4. Press the down arrow. Cancel the picker and check that no file was created. Retry after the short return guard. Save a new PNG in the disposable directory. Expect a green mark, a readable 960×540 image and a responsive preview after focus returns. Release it and confirm motion resumes. If File is absent, record backend availability and the indicator instead.
5. Repeat from the intended Steam launch environment using a fresh temporary profile and cache. Record window parenting, focus return and the local save result for each session. Remove only the test directories after inspecting the output.
