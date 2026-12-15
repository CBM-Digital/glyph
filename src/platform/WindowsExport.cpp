#define NOMINMAX
#include "platform/DesktopExport.h"
#include <SDL_syswm.h>
#include <shobjidl.h>
#include <wrl/client.h>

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

struct WindowsExport final : DesktopExport {
  HWND owner;
  HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  explicit WindowsExport(HWND window) : owner(window) {}
  ~WindowsExport() override {
    if (SUCCEEDED(apartment)) CoUninitialize();
  }
  unsigned routes() override {
    return SUCCEEDED(apartment) && IsWindow(owner) ? media::File : media::None;
  }
  void start(media::Route route, const profile::Bytes& bytes,
             std::shared_ptr<media::Transfer> done) override {
    done->result = routes() & route ? save(owner, bytes) : Result::Unsupported;
  }
  void poll() override {}
};
}
std::unique_ptr<DesktopExport> desktopExport(SDL_Window* window) {
  SDL_SysWMinfo info{};
  SDL_VERSION(&info.version);
  if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WINDOWS) return {};
  return std::make_unique<WindowsExport>(info.info.win.window);
}
}
