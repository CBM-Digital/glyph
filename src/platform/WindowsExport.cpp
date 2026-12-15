#define NOMINMAX
#include "platform/DesktopExport.h"
#include <SDL_syswm.h>
#include <shobjidl.h>
#include <wrl/client.h>
#ifdef GLYPH_WINRT_SHARE
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Storage.h>
#endif

namespace glyph::platform {
namespace {
using Microsoft::WRL::ComPtr;

Result save(HWND owner, const profile::Bytes& bytes) {
  ComPtr<IFileSaveDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&dialog)))) return Result::Failed;
  FILEOPENDIALOGOPTIONS options{};
  COMDLG_FILTERSPEC filter{L"PNG image", L"*.png"};
  if (FAILED(dialog->GetOptions(&options)) ||
      FAILED(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT |
                                FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR)) ||
      FAILED(dialog->SetFileTypes(1, &filter)) ||
      FAILED(dialog->SetDefaultExtension(L"png")) ||
      FAILED(dialog->SetFileName(L"Glyph.png"))) return Result::Failed;
  auto hr = dialog->Show(owner);
  if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return Result::Cancelled;
  ComPtr<IShellItem> item;
  PWSTR name = nullptr;
  if (FAILED(hr) || FAILED(dialog->GetResult(&item)) ||
      FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) return Result::Failed;
  std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> guard(name, CoTaskMemFree);
  return writePNG(name, bytes);
}

#ifdef GLYPH_WINRT_SHARE
namespace dt = winrt::Windows::ApplicationModel::DataTransfer;
namespace wf = winrt::Windows::Foundation;
namespace storage = winrt::Windows::Storage;

struct Share {
  winrt::com_ptr<IDataTransferManagerInterop> interop;
  dt::DataTransferManager manager{nullptr};
  dt::DataTransferManager::DataRequested_revoker listener;
  wf::IAsyncOperation<storage::StorageFile> opening{nullptr};
  std::shared_ptr<media::Transfer> done;
  ShareFile file;
  ULONGLONG deadline = GetTickCount64() + 300000;
  bool shown = false;

  explicit Share(HWND owner) {
    using wf::Metadata::ApiInformation;
    if (!ApiInformation::IsEventPresent(L"Windows.ApplicationModel.DataTransfer.DataPackage", L"ShareCanceled") ||
        !ApiInformation::IsEventPresent(L"Windows.ApplicationModel.DataTransfer.DataPackage", L"ShareCompleted"))
      throw winrt::hresult_error(E_NOTIMPL);
    interop = winrt::get_activation_factory<dt::DataTransferManager, IDataTransferManagerInterop>();
    winrt::check_hresult(interop->GetForWindow(owner, winrt::guid_of<dt::IDataTransferManager>(),
                                              winrt::put_abi(manager)));
  }

  void begin(const profile::Bytes& bytes, std::shared_ptr<media::Transfer> transfer) {
    done = transfer;
    GUID id{};
    winrt::check_hresult(CoCreateGuid(&id));
    wchar_t name[40]{};
    StringFromGUID2(id, name, 40);
    if (!file.stage(fs::temp_directory_path() / "Glyph-PNG", fs::path(name).string(), bytes))
      throw winrt::hresult_error(E_FAIL);
    opening = storage::StorageFile::GetFileFromPathAsync(file.path.wstring());
  }

  void poll(HWND owner) {
    if (GetTickCount64() >= deadline) {
      done->result = Result::Failed;
      return;
    }
    if (shown || opening.Status() == wf::AsyncStatus::Started) return;
    auto item = opening.GetResults();
    listener = manager.DataRequested(winrt::auto_revoke,
      [item, transfer = done](auto const&, dt::DataRequestedEventArgs const& args) {
        try {
          auto data = args.Request().Data();
          data.Properties().Title(L"Glyph PNG");
          auto files = winrt::single_threaded_vector<storage::IStorageItem>();
          files.Append(item);
          data.SetStorageItems(files, true);
          data.ShareCompleted([transfer](auto const&, auto const&) {
            auto expected = Result::Busy;
            transfer->result.compare_exchange_strong(expected, Result::HandedOff);
          });
          data.ShareCanceled([transfer](auto const&, auto const&) {
            auto expected = Result::Busy;
            transfer->result.compare_exchange_strong(expected, Result::Cancelled);
          });
        } catch (...) {
          transfer->result = Result::Failed;
          try { args.Request().FailWithDisplayText(L"Could not share PNG"); } catch (...) {}
        }
      });
    winrt::check_hresult(interop->ShowShareUIForWindow(owner));
    shown = true;
    file.retain = true; // Interrupted or timed out with an unknown reader.
  }
  ~Share() {
    listener.revoke();
    if (done) {
      auto expected = Result::Busy;
      done->result.compare_exchange_strong(expected, Result::Failed);
      if (done->result == Result::Cancelled) file.retain = false;
    }
  }
};
#endif

struct WindowsExport final : DesktopExport {
  HWND owner;
  HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#ifdef GLYPH_WINRT_SHARE
  HRESULT runtime = RoInitialize(RO_INIT_SINGLETHREADED);
  std::unique_ptr<Share> share;
#endif
  explicit WindowsExport(HWND window) : owner(window) {}
  ~WindowsExport() override {
#ifdef GLYPH_WINRT_SHARE
    share.reset();
    if (SUCCEEDED(runtime)) RoUninitialize();
#endif
    if (SUCCEEDED(apartment)) CoUninitialize();
  }
  unsigned routes() override {
    if (FAILED(apartment) || !IsWindow(owner)) return media::None;
#ifdef GLYPH_WINRT_SHARE
    if (SUCCEEDED(runtime)) {
      try {
        Share probe(owner);
        return media::File | media::Share;
      } catch (...) {}
    }
#endif
    return media::File;
  }
  void start(media::Route route, const profile::Bytes& bytes,
             std::shared_ptr<media::Transfer> done) override {
    if (!(routes() & route)) {
      done->result = Result::Unsupported;
      return;
    }
    try {
      if (route == media::File) done->result = save(owner, bytes);
#ifdef GLYPH_WINRT_SHARE
      else {
        share = std::make_unique<Share>(owner);
        share->begin(bytes, done);
      }
#endif
    } catch (...) {
      done->result = Result::Failed;
    }
  }
  void poll() override {
#ifdef GLYPH_WINRT_SHARE
    if (!share) return;
    try {
      if (share->done->result == Result::Busy) share->poll(owner);
    } catch (...) {
      share->done->result = Result::Failed;
    }
    if (share->done->result != Result::Busy) share.reset();
#endif
  }
};
}
std::unique_ptr<DesktopExport> desktopExport(SDL_Window* window) {
  SDL_SysWMinfo info{};
  SDL_VERSION(&info.version);
  if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WINDOWS) return {};
  return std::make_unique<WindowsExport>(info.info.win.window);
}
}
