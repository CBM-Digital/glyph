#include "platform/SDLInternal.h"

#include <algorithm>
#include <cmath>

namespace glyph::platform {

void stopHaptics(SDLState& sdl) {
#if SDL_VERSION_ATLEAST(2, 0, 9)
  if (sdl.feedback.target == HapticTarget::Controller) sdl.feedback.rumble(sdl.input.controller, 0, 0, 0);
#endif
  if (sdl.feedback.target == HapticTarget::Device) sdl.feedback.device(nullptr, 0, 0);
  sdl.feedback.target = HapticTarget::None;
}

void processHaptics(SDLState& sdl, runtime::RuntimeShell& shell) {
  auto& pending = shell.host().vm().pendingHaptic;
  if (!pending) return;
  const auto pulse = *pending;
  pending.reset();
  if (!pulse.milliseconds || shell.paused() || sdl.lifecycle.backgrounded || sdl.lifecycle.blurred || sdl.png.handoff) {
    stopHaptics(sdl);
    return;
  }
#if SDL_VERSION_ATLEAST(2, 0, 9)
  if (sdl.input.controller) {
    const auto magnitude = static_cast<Uint16>(std::max(1L, std::lround(pulse.strength * 65535)));
    if (sdl.feedback.rumble(sdl.input.controller, magnitude, magnitude, pulse.milliseconds) == 0) {
      if (sdl.feedback.target == HapticTarget::Device) stopHaptics(sdl);
      sdl.feedback.target = HapticTarget::Controller;
      return;
    }
  }
#endif
  if (sdl.feedback.target == HapticTarget::Controller) stopHaptics(sdl);
  sdl.feedback.device(sdl.input.controller, pulse.strength, pulse.milliseconds);
  sdl.feedback.target = HapticTarget::Device;
}

} // namespace glyph::platform
