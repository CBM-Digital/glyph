#define NOMINMAX
#include <windows.h>
#include "platform/SDLSession.h"
#include "GameConfig.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  try {
    wchar_t path[32768];
    const auto length = GetModuleFileNameW(nullptr, path, 32768);
    if (!length || length >= 32768) throw std::runtime_error("Cannot locate player");
    const auto root = fs::path(path).parent_path();
    glyph::runtime::RuntimeShell shell(root / L"game" / gameEntry);
    if (auto profile = _wgetenv(L"GLYPH_PROFILE_PATH"); profile && *profile) {
      shell.openProfile(profile);
    } else {
      auto local = _wgetenv(L"LOCALAPPDATA");
      if (!local || !*local) throw std::runtime_error("LOCALAPPDATA is unavailable");
      shell.openProfile(fs::path(local) / profileDirectory / profileFile);
    }
    glyph::platform::SDLAppOptions options;
    options.title = gameTitle;
    options.resizableWindow = true;
    options.blackLetterbox = blackLetterbox;
    options.lowLatencyAudio = lowLatencyAudio;
    int frames = -1;
    if (auto limit = _wgetenv(L"GLYPH_SMOKE_FRAMES")) {
      frames = std::stoi(limit);
      if (frames < 1 || frames > 10000) return 2;
    }
    return glyph::platform::SDLSession(std::move(shell), options).run(frames);
  } catch (const std::exception& e) {
    OutputDebugStringA(e.what());
    std::cerr << e.what() << std::endl;
    return 1;
  }
}
