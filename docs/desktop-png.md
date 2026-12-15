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
- Linux builds discover gio-unix-2.0 ≥ 2.52 via pkg-config. Without it neither portal route is built. Install wayland-client, wayland-scanner and wayland-protocols for optional xdg-foreign v2 support. Both Wayland and X11 use SDL2 native window information. A missing bus or backend removes the corresponding capability. Reprepare after installing services.
- Glyph queries [OpenURI.SchemeSupported](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.OpenURI.html) for mailto without opening a URI. On older portals ordinary launches fall back to GIO default handler discovery. Flatpak and Snap launches conservatively suppress sharing without positive host confirmation. Sandbox permissions and the document mount must permit writing and reading the selected file. A successful composer launch cannot guarantee attachment support in the client.
- Portal version probes and request creation are synchronous and can briefly stall the SDL thread on slow services (1.5 seconds per property or scheme query, 3 seconds for request creation). The dialog response is asynchronous. Response 1 is cancellation, 2 is failure even if triggered by Escape. Windows Save As is modal. Direct local writes can leave a partial file on I/O failure. Only exact readback returns :exported.
- Pending portal and Windows share requests time out after five minutes. An unanswered request is a failure. The system UI or a recipient may outlive that timeout. Staged files live under Glyph-PNG in Windows temporary storage or glyph-png in the Linux user cache. Confirmed cancellation removes the file. Successful and uncertain handoffs retain it until a later share sweeps entries over 24 hours old. OS cleanup or an exceptionally late read can still prevent access.

## Checks with synthetic data

Run the portable glyph_export_tests target. On Windows run glyph_windows_export_tests.exe in an interactive session. It prints availability and closes the owned file dialog. For manual coverage freeze the example, cancel Share, retry, switch focus and return, then save locally. Never select a recipient. Repeat with an existing packaged host if available.

On Debian with SDL2 media development packages, libglib2.0-dev, dbus, python3-dbus, python3-gi, python3-pil, xdotool, xvfb and xauth, run from the project root after building:

```sh
xvfb-run -a /usr/bin/python3 tests/platform/linux_png.py build/glyph
```

This starts a private bus and mock portal before launching the stock example. It checks X11 parenting, exact attachment bytes, cancellation, duplicate gestures, version gating, service loss and retry. For a live portal check use the down arrow, cancel, then retry with a new local PNG. Inspect the result indicator. On Wayland a compositor with xdg-foreign v2 should receive a wayland: parent. Do not send any mail.
