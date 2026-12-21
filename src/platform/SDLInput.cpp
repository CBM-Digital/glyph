#include "platform/SDLInternal.h"

#include <algorithm>
#include <cmath>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace glyph::platform {

// SDL additions use transient device indices. Input and removal use instance IDs.
bool openController(SDLState& sdl, int deviceIndex) {
  if (sdl.input.controller || !SDL_IsGameController(deviceIndex)) return false;
  auto* controller = SDL_GameControllerOpen(deviceIndex);
  if (!controller) return false;
  const auto id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controller));
  if (id < 0 || !SDL_GameControllerGetAttached(controller)) {
    SDL_GameControllerClose(controller);
    return false;
  }
  sdl.input.controller = controller;
  sdl.input.controllerId = id;
  return true;
}

void selectController(SDLState& sdl) {
  for (int i = 0, count = SDL_NumJoysticks(); i < count; ++i)
    if (openController(sdl, i)) break;
}

void closeController(SDLState& sdl) {
  if (sdl.input.controller) SDL_GameControllerClose(sdl.input.controller);
  sdl.input.controller = nullptr;
  sdl.input.controllerId = -1;
}

void clearDeviceControls(SDLState& sdl, runtime::RuntimeShell& shell) {
  stopHaptics(sdl);
  shell.host().vm().pendingHaptic.reset();
  sdl.input.pngDown.reset();
  shell.host().vm().capture->png.disarm();
#ifdef __EMSCRIPTEN__
  EM_ASM({ Module.png?.clear(); });
#endif
  sdl.input.keys.clear();
  sdl.input.controllerButtons.clear();
  sdl.input.activeFinger.reset();
  sdl.input.steeringFinger.reset();
  sdl.input.touchX = sdl.input.touchY = sdl.input.controllerX = sdl.input.controllerY = 0;
  sdl.input.touchJump = sdl.input.mouseDown = false;
}

void clearControls(SDLState& sdl, runtime::RuntimeShell& shell) {
  clearDeviceControls(sdl, shell);
  shell.input().clear();
}
static void refreshControls(SDLState& sdl, runtime::RuntimeShell& shell, bool cancelled = false) {
  const auto key = [&](SDL_Keycode k) { return sdl.input.keys.count(k) > 0; };
  const auto button = [&](Uint8 b) { return sdl.input.controllerButtons.count(b) > 0; };
  const bool left = key(SDLK_a) || key(SDLK_LEFT) || button(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
  const bool right = key(SDLK_d) || key(SDLK_RIGHT) || button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
  const bool up = key(SDLK_w) || key(SDLK_UP) || button(SDL_CONTROLLER_BUTTON_DPAD_UP);
  const bool down = key(SDLK_s) || key(SDLK_DOWN) || button(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
  shell.setAxis(":move-x", std::clamp(float(right) - float(left) + sdl.input.controllerX + sdl.input.touchX,
                                      -1.0f, 1.0f));
  shell.setAxis(":move-y",
                std::clamp(float(down) - float(up) + sdl.input.controllerY + sdl.input.touchY, -1.0f, 1.0f));
  shell.setActionDown(":left", left);
  shell.setActionDown(":right", right);
  shell.setActionDown(":up", up);
  shell.setActionDown(":down", down);
  const bool confirm = key(SDLK_SPACE) || key(SDLK_RETURN) || button(SDL_CONTROLLER_BUTTON_A);
  shell.setActionDown(":confirm", confirm);
  const bool tap =
      confirm || sdl.input.mouseDown || sdl.input.touchJump || sdl.input.activeFinger.has_value();
  if (cancelled && !tap)
    shell.input().cancelAction(shell.host().vm().interner().intern(":tap"));
  else
    shell.setActionDown(":tap", tap);
  shell.setActionDown(":secondary", key(SDLK_x) || button(SDL_CONTROLLER_BUTTON_X));
  shell.setActionDown(":cancel", key(SDLK_BACKSPACE) || button(SDL_CONTROLLER_BUTTON_B));
}

static Vec2 normalizedTouchToLogical(const SDLState& sdl, float x, float y) {
  // SDL's logical renderer already remaps finger events into the normalized
  // viewport before SDL_PollEvent. Applying the window transform again moves
  // off-center touches whenever the display and scene have different aspects.
  int width = 0, height = 0;
  SDL_RenderGetLogicalSize(sdl.renderer, &width, &height);
  return Vec2{x * width, y * height};
}

static void setSwipeFromPointerRelease(runtime::RuntimeShell& shell, Vec2 pos) {
  const Vec2 start = shell.input().pointerStartPosition();
  const float dx = pos.x - start.x;
  const float dy = pos.y - start.y;
  if (std::abs(dx) > 32.0f || std::abs(dy) > 32.0f) {
    if (std::abs(dx) > std::abs(dy)) {
      shell.setSwipe(dx < 0 ? input::SwipeDirection::Left : input::SwipeDirection::Right);
    } else {
      shell.setSwipe(dy < 0 ? input::SwipeDirection::Up : input::SwipeDirection::Down);
    }
  }
}

#ifndef __EMSCRIPTEN__
static bool pngPointer(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event) {
  bool mouse = event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP;
  bool touch = event.type == SDL_FINGERDOWN || event.type == SDL_FINGERUP;
  if (!mouse && !touch) return false;
  if (SDL_GetTicks64() < sdl.input.ignorePNGUntil) return true;
  if (mouse && (event.button.button != SDL_BUTTON_LEFT || event.button.which == SDL_TOUCH_MOUSEID))
    return false;
  auto& png = shell.host().vm().capture->png;
  Vec2 pos = mouse ? Vec2{float(event.button.x), float(event.button.y)}
                   : normalizedTouchToLogical(sdl, event.tfinger.x, event.tfinger.y);
  auto hit = png.hit(pos.x, pos.y);
  const auto finger = mouse ? std::optional<SDL_FingerID>{} : std::optional{event.tfinger.fingerId};
  if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_FINGERDOWN) {
    if (sdl.input.pngDown) return true;
    if (!hit || sdl.lifecycle.userPaused || sdl.input.mouseDown || sdl.input.activeFinger) return false;
    sdl.input.pngDown = hit;
    sdl.input.pngToken = png.token;
    sdl.input.pngFinger = finger;
    return true;
  }
  if (!sdl.input.pngDown) return false;
  if (sdl.input.pngFinger != finger) return true;
  auto pressed = sdl.input.pngDown;
  sdl.input.pngDown.reset();
  if (pressed == hit && png.token == sdl.input.pngToken) beginPNGExport(sdl, shell, *hit);
  return true;
}
#endif

void consumeInputEvent(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event, bool& running) {
  const bool input = (event.type >= SDL_KEYDOWN && event.type <= SDL_KEYUP) ||
                     (event.type >= SDL_MOUSEMOTION && event.type <= SDL_MOUSEWHEEL) ||
                     (event.type >= SDL_CONTROLLERAXISMOTION && event.type <= SDL_CONTROLLERBUTTONUP) ||
                     (event.type >= SDL_FINGERDOWN && event.type <= SDL_FINGERMOTION);
  if (input && (sdl.lifecycle.blurred || sdl.lifecycle.backgrounded || sdl.handoff)) return;
  // Some backends deliver the activating press after FOCUS_GAINED, others
  // only deliver its release. Never turn an unmatched release into a swipe.
  if (sdl.lifecycle.guardFocusClick &&
      (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) &&
      event.button.which != SDL_TOUCH_MOUSEID) {
    sdl.lifecycle.guardFocusClick = false;
    if (event.common.timestamp - sdl.lifecycle.focusTime <= 100) {
      shell.input().queueActivationClick();
      return;
    }
  }
#ifndef __EMSCRIPTEN__
  if (input && pngPointer(sdl, shell, event)) return;
#endif
  if (event.type == SDL_MOUSEBUTTONUP && !sdl.input.mouseDown) return;
  // SDL can clamp contacts in the bars to exactly 0 or 1. Once cancelled,
  // the rest of that contact must not become a release or a swipe.
  if ((event.type == SDL_FINGERDOWN || event.type == SDL_FINGERUP || event.type == SDL_FINGERMOTION) &&
      shell.host().definition().cancelOutsideTouches &&
      !(event.tfinger.x > 0 && event.tfinger.x < 1 && event.tfinger.y > 0 && event.tfinger.y < 1)) {
    if (event.type != SDL_FINGERDOWN && sdl.input.activeFinger == event.tfinger.fingerId) {
      sdl.input.activeFinger.reset();
      sdl.input.touchJump = false;
      shell.input().cancelPointer();
      refreshControls(sdl, shell, true);
    }
    if (event.type != SDL_FINGERDOWN && sdl.input.steeringFinger == event.tfinger.fingerId) {
      sdl.input.steeringFinger.reset();
      sdl.input.touchX = sdl.input.touchY = 0;
      refreshControls(sdl, shell);
    }
    return;
  }
  switch (event.type) {
  case SDL_KEYDOWN:
  case SDL_KEYUP: {
    const bool down = event.type == SDL_KEYDOWN;
    const auto key = event.key.keysym.sym;
    if (down && event.key.repeat) break;
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(__IPHONEOS__)
    if (key == SDLK_F5 && sdl.reload) {
      // Apply once after polling, before the next simulation step, even while paused.
      if (down) sdl.reload->resetRequested = true;
      break;
    }
#endif
    if (key == SDLK_ESCAPE || key == SDLK_AC_BACK) {
      if (down) requestPause(sdl, shell);
      break;
    }
    if (sdl.lifecycle.userPaused && down) {
      if (key == SDLK_RETURN || key == SDLK_SPACE) {
        sdl.lifecycle.userPaused = false;
        updatePause(sdl, shell);
      }
      if (key == SDLK_BACKSPACE && shell.sceneDepth() > 1) {
        shell.host().navigation().pop();
        sdl.lifecycle.userPaused = false;
        updatePause(sdl, shell);
      }
      if (key == SDLK_q) running = false;
      break;
    }
    if (down)
      sdl.input.keys.insert(key);
    else
      sdl.input.keys.erase(key);
    refreshControls(sdl, shell);
    break;
  }
  case SDL_CONTROLLERDEVICEADDED:
    openController(sdl, event.cdevice.which);
    break;
  case SDL_CONTROLLERDEVICEREMOVED:
    if (sdl.input.controller && event.cdevice.which == sdl.input.controllerId) {
      stopHaptics(sdl);
      closeController(sdl);
      requestPause(sdl, shell, true);
      selectController(sdl);
    }
    break;
  case SDL_CONTROLLERAXISMOTION: {
    if (sdl.input.controllerId < 0 || event.caxis.which != sdl.input.controllerId) break;
    float value = event.caxis.value / 32767.0f;
    value = std::abs(value) < 0.18f ? 0.0f : std::copysign((std::abs(value) - 0.18f) / 0.82f, value);
    if (event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) sdl.input.controllerX = value;
    if (event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) sdl.input.controllerY = value;
    refreshControls(sdl, shell);
    break;
  }
  case SDL_CONTROLLERBUTTONDOWN:
  case SDL_CONTROLLERBUTTONUP: {
    if (sdl.input.controllerId < 0 || event.cbutton.which != sdl.input.controllerId) break;
    const bool down = event.type == SDL_CONTROLLERBUTTONDOWN;
    const auto button = event.cbutton.button;
    if (button == SDL_CONTROLLER_BUTTON_START) {
      if (down) requestPause(sdl, shell);
      break;
    }
    if (sdl.lifecycle.userPaused && down) {
      if (button == SDL_CONTROLLER_BUTTON_A) {
        sdl.lifecycle.userPaused = false;
        updatePause(sdl, shell);
      }
      if (button == SDL_CONTROLLER_BUTTON_B && shell.sceneDepth() > 1) {
        shell.host().navigation().pop();
        sdl.lifecycle.userPaused = false;
        updatePause(sdl, shell);
      }
      if (button == SDL_CONTROLLER_BUTTON_Y) running = false;
      break;
    }
    if (down)
      sdl.input.controllerButtons.insert(button);
    else
      sdl.input.controllerButtons.erase(button);
    refreshControls(sdl, shell);
    break;
  }
  case SDL_MOUSEBUTTONDOWN:
    if (event.button.which == SDL_TOUCH_MOUSEID) {
      break;
    }
    sdl.input.mouseDown = true;
    refreshControls(sdl, shell);
    shell.setPointerDown(true, Vec2{static_cast<float>(event.button.x), static_cast<float>(event.button.y)});
    break;
  case SDL_MOUSEBUTTONUP: {
    if (event.button.which == SDL_TOUCH_MOUSEID) {
      break;
    }
    sdl.input.mouseDown = false;
    refreshControls(sdl, shell);
    const Vec2 pos{static_cast<float>(event.button.x), static_cast<float>(event.button.y)};
    if (sdl.lifecycle.userPaused) {
      if (pos.y >= 150 && pos.y < 192) {
        sdl.lifecycle.userPaused = false;
        updatePause(sdl, shell);
      } else if (pos.y >= 192 && pos.y < 234 && shell.sceneDepth() > 1) {
        shell.host().navigation().pop();
        sdl.lifecycle.userPaused = false;
        updatePause(sdl, shell);
      } else if (pos.y >= 234 && pos.y < 276)
        running = false;
      shell.input().clear();
      break;
    }
    shell.setPointerDown(false, pos);
    setSwipeFromPointerRelease(shell, pos);
    break;
  }
  case SDL_MOUSEMOTION:
    if (event.motion.which == SDL_TOUCH_MOUSEID) {
      break;
    }
    shell.setPointerPosition(Vec2{static_cast<float>(event.motion.x), static_cast<float>(event.motion.y)});
    break;
  case SDL_FINGERDOWN: {
    const Vec2 pos = normalizedTouchToLogical(sdl, event.tfinger.x, event.tfinger.y);
    const auto& state = shell.host().state();
    const auto phaseId = shell.host().vm().interner().intern(":phase");
    const auto playId = shell.host().vm().interner().intern(":play");
    const bool skiing =
        shell.host().vm().interner().resolve(shell.host().definition().id) == ":alpine-rush" &&
        state.kind == script::ValueKind::Map && state.map()->contains(phaseId) &&
        state.map()->at(phaseId).kind == script::ValueKind::Keyword && state.map()->at(phaseId).id == playId;
    if (skiing && !sdl.lifecycle.userPaused && pos.y > 90) {
      if (pos.x < 320 && !sdl.input.steeringFinger) {
        sdl.input.steeringFinger = event.tfinger.fingerId;
        sdl.input.steeringOrigin = pos;
      } else if (!sdl.input.activeFinger) {
        sdl.input.activeFinger = event.tfinger.fingerId;
        sdl.input.touchJump = true;
      }
      refreshControls(sdl, shell);
      break;
    }
    if (sdl.input.activeFinger) break;
    sdl.input.activeFinger = event.tfinger.fingerId;
    shell.setPointerDown(true, pos);
    refreshControls(sdl, shell);
    break;
  }
  case SDL_FINGERUP: {
    const Vec2 pos = normalizedTouchToLogical(sdl, event.tfinger.x, event.tfinger.y);
    if (sdl.input.steeringFinger == event.tfinger.fingerId) {
      sdl.input.steeringFinger.reset();
      sdl.input.touchX = sdl.input.touchY = 0;
      refreshControls(sdl, shell);
      break;
    }
    if (sdl.input.activeFinger != event.tfinger.fingerId) break;
    sdl.input.activeFinger.reset();
    sdl.input.touchJump = false;
    if (sdl.lifecycle.userPaused) {
      if (pos.y >= 150 && pos.y < 192) {
        sdl.lifecycle.userPaused = false;
        updatePause(sdl, shell);
      } else if (pos.y >= 192 && pos.y < 234 && shell.sceneDepth() > 1) {
        shell.host().navigation().pop();
        sdl.lifecycle.userPaused = false;
        updatePause(sdl, shell);
      } else if (pos.y >= 234 && pos.y < 276)
        running = false;
      shell.input().clear();
      break;
    }
    shell.setPointerDown(false, pos);
    setSwipeFromPointerRelease(shell, pos);
    refreshControls(sdl, shell);
    break;
  }
  case SDL_FINGERMOTION: {
    const Vec2 pos = normalizedTouchToLogical(sdl, event.tfinger.x, event.tfinger.y);
    if (sdl.input.steeringFinger == event.tfinger.fingerId) {
      sdl.input.touchX = std::clamp((pos.x - sdl.input.steeringOrigin.x) / 50.0f, -1.0f, 1.0f);
      sdl.input.touchY = std::clamp((pos.y - sdl.input.steeringOrigin.y) / 65.0f, -1.0f, 1.0f);
      refreshControls(sdl, shell);
    } else if (sdl.input.activeFinger == event.tfinger.fingerId)
      shell.setPointerPosition(pos);
    break;
  }
  default:
    break;
  }
}

} // namespace glyph::platform
