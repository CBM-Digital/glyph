// Interactive desktop only. Exercise a real owned dialog without choosing a file or target.
#define SDL_MAIN_HANDLED
#define NOMINMAX
#include "platform/DesktopExport.h"
#include <SDL.h>
#include <SDL_syswm.h>
#include <iostream>

namespace {
HWND owner;
bool dismissed = false;
BOOL CALLBACK dismiss(HWND window, LPARAM) {
  wchar_t type[64]{};
  GetClassNameW(window, type, 64);
  if (GetWindow(window, GW_OWNER) == owner && IsWindowVisible(window) &&
      wcscmp(type, L"#32770") == 0) {
    dismissed = PostMessageW(window, WM_CLOSE, 0, 0);
    return FALSE;
  }
  return TRUE;
}
void CALLBACK tick(HWND, UINT, UINT_PTR, DWORD) {
  EnumThreadWindows(GetCurrentThreadId(), dismiss, 0);
}
}

int main() {
  using namespace glyph;
  SDL_SetMainReady();
  if (SDL_Init(SDL_INIT_VIDEO)) return 1;
  auto window = SDL_CreateWindow("Glyph PNG test", 100, 100, 320, 180, SDL_WINDOW_SHOWN);
  SDL_SysWMinfo info{};
  SDL_VERSION(&info.version);
  if (!window || !SDL_GetWindowWMInfo(window, &info)) return 2;
  owner = info.info.win.window;
  auto bridge = platform::desktopExport(window);
  if (!bridge || !(bridge->routes() & media::File)) return 3;
  std::cout << "Share available: " << bool(bridge->routes() & media::Share) << std::endl;
  media::PngExport png;
  png.prepare({1,1,{42,0,255,255}}, 3);
  png.step();
  auto timer = SetTimer(nullptr, 0, 100, tick);
  if (!timer) return 4;
  auto transfer = std::make_shared<media::Transfer>();
  bridge->start(media::File, png.bytes, transfer);
  KillTimer(nullptr, timer);
  bridge.reset();
  SDL_DestroyWindow(window);
  SDL_Quit();
  return dismissed && transfer->result == media::Result::Cancelled ? 0 : 5;
}
