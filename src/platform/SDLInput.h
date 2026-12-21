#pragma once

#include "core/Types.h"
#include <SDL.h>
#include <optional>
#include <set>

namespace glyph::runtime { class RuntimeShell; }

namespace glyph::platform {

struct SDLState;

struct SDLInput {
  SDL_GameController* controller = nullptr;
  SDL_JoystickID controllerId = -1;
  std::set<SDL_Keycode> keys;
  std::set<Uint8> controllerButtons;
  float controllerX = 0, controllerY = 0;
  std::optional<SDL_FingerID> steeringFinger;
  Vec2 steeringOrigin{};
  float touchX = 0, touchY = 0;
  bool touchJump = false;
  bool mouseDown = false;
  std::optional<SDL_FingerID> activeFinger;
};

Vec2 normalizedTouchToLogical(const SDLState& sdl, float x, float y);
void consumeInputEvent(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event, bool& running);
void selectController(SDLState& sdl);
bool openController(SDLState& sdl, int deviceIndex);
void closeController(SDLState& sdl);
void clearDeviceControls(SDLState& sdl, runtime::RuntimeShell& shell);
void clearControls(SDLState& sdl, runtime::RuntimeShell& shell);

} // namespace glyph::platform
