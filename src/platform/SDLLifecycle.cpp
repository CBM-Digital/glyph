#include "platform/SDLInternal.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace glyph::platform {

#ifdef __MACOSX__
int SDLCALL recordMacFocus(void*, SDL_Event*);
#endif

void startFocusWatch(SDLState& sdl) {
#ifdef __MACOSX__
  if (std::string_view(SDL_GetCurrentVideoDriver()) == "cocoa") {
    // Let AppKit consume the entire activating press, including a held click.
    SDL_SetHintWithPriority(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "0", SDL_HINT_OVERRIDE);
    SDL_AddEventWatch(recordMacFocus, &sdl.lifecycle.nativeFocusClicks.emplace());
  }
#endif
}

void stopFocusWatch(SDLState& sdl) {
#ifdef __MACOSX__
  if (sdl.lifecycle.nativeFocusClicks) SDL_DelEventWatch(recordMacFocus, &*sdl.lifecycle.nativeFocusClicks);
#endif
}

void initializeWindowFocus(SDLState& sdl, runtime::RuntimeShell& shell) {
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(__IPHONEOS__)
  // A window launched behind another application may never receive FOCUS_LOST.
  // Wait for queued launch events before applying the normal suspend policy.
  const std::string_view driver = SDL_GetCurrentVideoDriver();
  if (driver != "dummy" && driver != "offscreen" && SDL_GetKeyboardFocus() != sdl.window) {
    sdl.lifecycle.blurred = true;
    shell.input().setWindowFocused(false);
  }
#endif
}

bool consumeFocusClick(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event) {
  // Some backends deliver the activating press after FOCUS_GAINED, others
  // only deliver its release. Never turn an unmatched release into a swipe.
  if (sdl.lifecycle.guardFocusClick &&
      (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) &&
      event.button.which != SDL_TOUCH_MOUSEID) {
    sdl.lifecycle.guardFocusClick = false;
    if (event.common.timestamp - sdl.lifecycle.focusTime <= 100) {
      shell.input().queueActivationClick();
      return true;
    }
  }
  return false;
}

void updatePause(SDLState& sdl, runtime::RuntimeShell& shell) {
  shell.setPaused(sdl.lifecycle.backgrounded || sdl.lifecycle.userPaused || sdl.lifecycle.activationPending);
  sdl.output.setPaused(shell.paused());
}

void setActivationPending(SDLState& sdl, runtime::RuntimeShell& shell, bool pending) {
  sdl.lifecycle.activationPending = pending;
  updatePause(sdl, shell);
}

void resumeFromMenu(SDLState& sdl, runtime::RuntimeShell& shell, bool popScene) {
  if (popScene) {
    if (shell.sceneDepth() <= 1) return;
    shell.host().navigation().pop();
  }
  sdl.lifecycle.userPaused = false;
  updatePause(sdl, shell);
}

static void applySuspension(SDLState& sdl, runtime::RuntimeShell& shell, bool paused) {
  sdl.lifecycle.backgrounded = paused;
  sdl.redrawRequested = true;
  sdl.lifecycle.resetClock = true;
  sdl.lifecycle.nextPresent = 0;
  if (paused) {
    clearDeviceControls(sdl, shell);
    if (exportPending(sdl)) {
      updatePause(sdl, shell);
      return;
    }
    if (shell.host().definition().gameHandlesPause)
      sdl.lifecycle.pendingSuspend = true;
    else
      sdl.lifecycle.userPaused = true;
  }
  updatePause(sdl, shell);
}
// Keep each reason independent. In particular, gaining focus is neither a
// restore event nor permission to resume after a system suspension.
void syncWindow(SDLState& sdl, runtime::RuntimeShell& shell, bool preview) {
  if (sdl.lifecycle.blurred) stopHaptics(sdl);
  shell.input().setWindowFocused(!sdl.lifecycle.blurred && !sdl.lifecycle.mobileFocusLost);
  const auto policy = shell.host().vm().unfocusedPolicy;
  const bool blocked = sdl.lifecycle.suspended || sdl.lifecycle.hidden || sdl.lifecycle.minimized ||
                       sdl.lifecycle.mobileFocusLost ||
                       (sdl.lifecycle.blurred && !preview && !policy.keepUpdating);
  const bool active = sdl.lifecycle.blurred && !blocked && policy.keepUpdating;
  const bool mute = active && policy.mute;
  sdl.output.setFocusMuted(mute);
  const int fps = active ? policy.fps : 0;
  if (fps != sdl.lifecycle.presentationFps) {
    sdl.lifecycle.presentationFps = fps;
    sdl.lifecycle.nextPresent = 0;
  }
  if (blocked != sdl.lifecycle.backgrounded) applySuspension(sdl, shell, blocked);
}

void setLifecyclePaused(SDLState& sdl, runtime::RuntimeShell& shell, bool paused, bool preview) {
  sdl.lifecycle.suspended = paused;
  syncWindow(sdl, shell, preview);
}

void mobileWindowEvent(SDLState& sdl, runtime::RuntimeShell& shell, Uint8 event) {
  // Mobile focus loss always suspends, regardless of desktop continuation policy.
  switch (event) {
  case SDL_WINDOWEVENT_FOCUS_LOST:
    sdl.lifecycle.mobileFocusLost = true;
    break;
  case SDL_WINDOWEVENT_FOCUS_GAINED:
    sdl.lifecycle.mobileFocusLost = false;
    break;
  case SDL_WINDOWEVENT_HIDDEN:
    sdl.lifecycle.hidden = true;
    break;
  case SDL_WINDOWEVENT_SHOWN:
    sdl.lifecycle.hidden = false;
    break;
  case SDL_WINDOWEVENT_MINIMIZED:
    sdl.lifecycle.minimized = true;
    break;
  case SDL_WINDOWEVENT_RESTORED:
    sdl.lifecycle.minimized = false;
    break;
  default:
    return;
  }
  syncWindow(sdl, shell);
}

// elapsed includes the previous update, draw and any blocking vsync.
int waitMilliseconds(const SDLState& sdl, const runtime::RuntimeShell& shell, double now, double elapsed) {
  const auto& life = sdl.lifecycle;
  if (life.backgrounded) return 50;
  if (life.activationPending) return 17;
  double delay = (shell.paused() ? game::GameHost::fixedDt : shell.untilTick()) - elapsed;
  if (life.presentationFps) delay = std::min(delay, life.nextPresent - now);
  return delay > 0 ? static_cast<int>(std::ceil(delay * 1000)) : 0;
}

bool presentationDue(SDLState& sdl, double now, int foregroundFps) {
  auto& life = sdl.lifecycle;
  const int cap = life.blurred ? 0 : foregroundFps;
  if (life.foregroundFps != cap) {
    life.foregroundFps = cap;
    life.nextPresent = 0;
  }
  const int fps = life.blurred ? life.presentationFps : cap;
  // An unfocused continuation has its own schedule, including paused overlays.
  const bool scheduledBlur = life.blurred && fps;
  if (!scheduledBlur && !sdl.redrawRequested && !life.tickPending) return false;
  if (fps) {
    // An early interactive redraw leaves the next scheduled slot in place.
    if (now + 1e-9 < life.nextPresent) {
      if (scheduledBlur || !sdl.redrawRequested) return false;
    } else {
      const double period = 1.0 / fps;
      life.nextPresent += period;
      if (life.nextPresent <= now) life.nextPresent = now + period;
    }
  }
  life.tickPending = false;
  return true;
}

void requestPause(SDLState& sdl, runtime::RuntimeShell& shell, bool disconnected) {
  if (shell.host().definition().gameHandlesPause) {
    clearControls(sdl, shell);
    if (disconnected)
      sdl.lifecycle.pendingSuspend = true;
    else {
      shell.setActionDown(":pause", true);
      shell.setActionDown(":pause", false);
    }
    return;
  }
  if (sdl.lifecycle.userPaused)
    clearControls(sdl, shell);
  else
    clearDeviceControls(sdl, shell);
  sdl.lifecycle.userPaused = disconnected || !sdl.lifecycle.userPaused;
  updatePause(sdl, shell);
}
void deliverPendingSuspend(SDLState& sdl, runtime::RuntimeShell& shell) {
  // Deliver once on the first foreground frame, after stale input is discarded.
  if (sdl.lifecycle.pendingSuspend) {
    sdl.lifecycle.pendingSuspend = false;
    clearControls(sdl, shell);
    shell.setActionDown(":suspend", true);
    shell.setActionDown(":suspend", false);
  }
}

void prepareFrameInput(SDLState& sdl, runtime::RuntimeShell& shell) {
  deliverPendingSuspend(sdl, shell);
  if (sdl.lifecycle.userPaused) shell.input().clear();
}

bool consumeLifecycleEvent(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event,
                           bool runUnfocused) {
  switch (event.type) {
    // The browser host supplies visibility and focus with glyph_background().
    // SDL also posts synthetic window transitions while attaching WebGL.
#ifndef __EMSCRIPTEN__
  case SDL_APP_WILLENTERBACKGROUND:
  case SDL_APP_DIDENTERBACKGROUND:
    setLifecyclePaused(sdl, shell, true, runUnfocused);
    break;
  case SDL_APP_DIDENTERFOREGROUND:
    setLifecyclePaused(sdl, shell, false, runUnfocused);
    break;
  case SDL_WINDOWEVENT:
#if defined(__ANDROID__) || defined(__IPHONEOS__)
    mobileWindowEvent(sdl, shell, event.window.event);
#else
    switch (event.window.event) {
    case SDL_WINDOWEVENT_FOCUS_LOST:
      sdl.lifecycle.blurred = true;
      if (runUnfocused || shell.host().vm().unfocusedPolicy.keepUpdating) clearControls(sdl, shell);
      break;
    case SDL_WINDOWEVENT_FOCUS_GAINED:
      if (sdl.lifecycle.nativeFocusClicks) {
        auto& clicks = *sdl.lifecycle.nativeFocusClicks;
        if (!clicks.empty()) {
          if (sdl.lifecycle.blurred && clicks.front()) shell.input().queueActivationClick();
          clicks.pop_front();
        }
      } else if (sdl.lifecycle.blurred) {
        sdl.lifecycle.guardFocusClick = true;
        sdl.lifecycle.focusTime = event.common.timestamp;
      }
      sdl.lifecycle.blurred = false;
      break;
    case SDL_WINDOWEVENT_MINIMIZED:
      sdl.lifecycle.minimized = true;
      break;
    case SDL_WINDOWEVENT_RESTORED:
      sdl.lifecycle.minimized = false;
      break;
    case SDL_WINDOWEVENT_HIDDEN:
      sdl.lifecycle.hidden = true;
      break;
    case SDL_WINDOWEVENT_SHOWN:
      sdl.lifecycle.hidden = false;
      break;
    default:
      return true;
    }
    syncWindow(sdl, shell, runUnfocused);
#endif
    break;
#endif
  default:
    return false;
  }
  return true;
}

} // namespace glyph::platform
