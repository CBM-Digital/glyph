#pragma once

#include "platform/DeviceHaptics.h"
#include <functional>

namespace glyph::runtime { class RuntimeShell; }

namespace glyph::platform {

struct SDLState;
enum class HapticTarget { None, Controller, Device };

struct SDLFeedback {
  HapticTarget target = HapticTarget::None;
  std::function<void(SDL_GameController*, float, Uint32)> device = deviceHaptic;
#if SDL_VERSION_ATLEAST(2, 0, 9)
  std::function<int(SDL_GameController*, Uint16, Uint16, Uint32)> rumble = SDL_GameControllerRumble;
#endif
};

void processHaptics(SDLState& sdl, runtime::RuntimeShell& shell);
void stopHaptics(SDLState& sdl);

} // namespace glyph::platform
