# Desktop PNG bridge decisions

## Windows

Microsoft's [Share source guide](https://learn.microsoft.com/en-us/windows/apps/develop/windows-integration/integrate-sharesheet-send) supports packaged and unpackaged Win32 sources. Use [IDataTransferManagerInterop](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nn-shobjidl_core-idatatransfermanagerinterop) with the SDL HWND for both the manager and UI. The current-view API assumes UWP. Registering a *target* is a different task. No manifest changes are needed for this source.

Prefer the [Common Item Dialog](https://learn.microsoft.com/en-us/windows/win32/shell/common-file-dialog) over a WinRT picker requiring separate owner initialization. Show IFileSaveDialog on the window thread in an STA, request filesystem results and overwrite confirmation, and distinguish ERROR_CANCELLED from other HRESULTs. Save works independently of the Share contract.

Share needs the WinRT projection and working shell services. Stage a real StorageFile for SetStorageItems. DataRequested supplies content, opening the sheet proves nothing, and [ShareCompleted](https://learn.microsoft.com/en-us/uwp/api/windows.applicationmodel.datatransfer.datapackage.sharecompleted) and [ShareCanceled](https://learn.microsoft.com/en-us/uwp/api/windows.applicationmodel.datatransfer.datapackage.sharecanceled) are asynchronous. Require both events at runtime. Keep files available for deferred reads. Installed targets, accepted formats and delivery are outside the game's control.

## Linux

Use the session bus org.freedesktop.portal.Desktop for both ordinary and sandbox launches. [FileChooser.SaveFile](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.FileChooser.html) returns URIs, potentially through the document portal. Write only the selected local file URI, without translating mount paths to host paths. A direct toolkit dialog cannot grant sandbox access.

The [portal catalog](https://flatpak.github.io/xdg-desktop-portal/docs/) has no general share sheet. OpenURI opens a viewer. [Email.ComposeEmail](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Email.html) can compose with attachment_fds and no recipients. Require Email ≥ 3 conservatively (v4 adds activation_token), Unix FD passing and a mail handler where detectable. A backend or client can still reject or ignore attachments. Success means composer handoff only. The portal gives no signal that the client has finished reading.

[Backend selection](https://flatpak.github.io/xdg-desktop-portal/docs/portals.conf.html) is per interface. A compositor backend may need a separate GTK or KDE backend. Probe FileChooser ≥ 1 and Email independently. Subscribe before calling using the modern [Request](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Request.html) token convention. [Parent identifiers](https://flatpak.github.io/xdg-desktop-portal/docs/window-identifiers.html) use hexadecimal XIDs or exported xdg-foreign handles, never Wayland pointers. An empty parent is the fallback when export is unavailable.
