#include "platform/SDLInternal.h"

#include <string_view>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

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

static void setNativeAudioPaused(SDLState& sdl, bool paused) {
  if (sdl.lifecycle.nativeAudioPaused == paused) {
    return;
  }

  if (sdl.audioDevice != 0) {
    sdl.pauseDevice(sdl.audioDevice, paused ? 1 : 0);
  }
#if GLYPH_HAS_SDL_MIXER
  if (sdl.mixerOpen) {
    if (paused) {
      Mix_Pause(-1);
      Mix_PauseMusic();
    } else {
      Mix_Resume(-1);
      Mix_ResumeMusic();
    }
  }
#endif
  sdl.lifecycle.nativeAudioPaused = paused;
}

void updatePause(SDLState& sdl, runtime::RuntimeShell& shell) {
  shell.setPaused(sdl.lifecycle.backgrounded || sdl.lifecycle.userPaused || sdl.lifecycle.activationPending);
  setNativeAudioPaused(sdl, shell.paused());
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
  if (paused) {
    clearDeviceControls(sdl, shell);
    bool exporting = bool(sdl.handoff);
#ifdef __EMSCRIPTEN__
    // The browser can blur synchronously inside share(), before the next tick.
    exporting |= EM_ASM_INT({ return !!Module.png?.result; });
#endif
    if (exporting) {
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
  if (mute != sdl.lifecycle.focusMuted) {
    sdl.lifecycle.focusMuted = mute;
    if (mute && sdl.audioDevice) sdl.clearQueue(sdl.audioDevice);
  }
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

bool presentationDue(SDLState& sdl, double now) {
  if (!sdl.lifecycle.presentationFps) return true;
  if (now < sdl.lifecycle.nextPresent) return false;
  const double period = 1.0 / sdl.lifecycle.presentationFps;
  sdl.lifecycle.nextPresent += period;
  if (sdl.lifecycle.nextPresent <= now) sdl.lifecycle.nextPresent = now + period;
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
