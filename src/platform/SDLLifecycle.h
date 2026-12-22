#pragma once

#include <SDL.h>
#include <deque>
#include <optional>

namespace glyph::runtime { class RuntimeShell; }

namespace glyph::platform {

struct SDLState;

struct SDLLifecycle {
  bool backgrounded = false;
  bool resetClock = false;
  bool blurred = false;
  bool mobileFocusLost = false;
  bool hidden = false;
  bool minimized = false;
  bool suspended = false;
  std::optional<std::deque<bool>> nativeFocusClicks;
  bool guardFocusClick = false;
  Uint32 focusTime = 0;
  int presentationFps = 0; // unfocused policy
  int foregroundFps = 0;
  bool inputPending = false;
  bool tickPending = false;
  double nextPresent = 0;
  bool userPaused = false;
  bool activationPending = false;
  bool pendingSuspend = false;
};

void initializeWindowFocus(SDLState& sdl, runtime::RuntimeShell& shell);
bool consumeFocusClick(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event);
void prepareFrameInput(SDLState& sdl, runtime::RuntimeShell& shell);
void resumeFromMenu(SDLState& sdl, runtime::RuntimeShell& shell, bool popScene = false);
void setActivationPending(SDLState& sdl, runtime::RuntimeShell& shell, bool pending);
void startFocusWatch(SDLState& sdl);
void stopFocusWatch(SDLState& sdl);
bool consumeLifecycleEvent(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event, bool runUnfocused);
void updatePause(SDLState& sdl, runtime::RuntimeShell& shell);
void syncWindow(SDLState& sdl, runtime::RuntimeShell& shell, bool preview = false);
void setLifecyclePaused(SDLState& sdl, runtime::RuntimeShell& shell, bool paused, bool preview = false);
void mobileWindowEvent(SDLState& sdl, runtime::RuntimeShell& shell, Uint8 event);
int waitMilliseconds(const SDLState& sdl, const runtime::RuntimeShell& shell, double now, double elapsed);
bool presentationDue(SDLState& sdl, double now, int foregroundFps = 0);
void requestPause(SDLState& sdl, runtime::RuntimeShell& shell, bool disconnected = false);
void deliverPendingSuspend(SDLState& sdl, runtime::RuntimeShell& shell);

} // namespace glyph::platform
