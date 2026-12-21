#pragma once

#include "media/PngExport.h"
#ifdef GLYPH_DESKTOP_EXPORT
#include "platform/DesktopExport.h"
#endif
#include <SDL.h>
#include <memory>
#include <optional>

namespace glyph::script { struct CaptureState; }
namespace glyph::runtime { class RuntimeShell; }

namespace glyph::platform {

struct SDLState;

struct PNGSession {
  std::optional<media::Control> pressed;
  std::optional<SDL_FingerID> finger;
  unsigned token = 0;
  std::weak_ptr<script::CaptureState> owner;
  Uint64 ignoreUntil = 0;
#ifdef GLYPH_DESKTOP_EXPORT
  std::unique_ptr<DesktopExport> exporter;
#endif
  std::shared_ptr<media::Transfer> handoff;

  bool blocksInput() const {
#ifdef GLYPH_DESKTOP_EXPORT
    // A portal capability recheck has no native UI yet. Keep pumping
    // game input, including reset and scene navigation, until dispatch.
    if (exporter && exporter->checkingActivation()) return false;
#endif
    return bool(handoff);
  }
};

#ifndef __EMSCRIPTEN__
bool pngPointer(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event);
#endif
bool exportPending(const SDLState& sdl);
void cancelPNG(SDLState& sdl, runtime::RuntimeShell& shell);
void advancePNG(SDLState& sdl, runtime::RuntimeShell& shell);
void publishPNG(SDLState& sdl, runtime::RuntimeShell& shell);
void closePNG(SDLState& sdl);

} // namespace glyph::platform
