#pragma once

#include <SDL.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace glyph::platform {

// Called when SDL controller rumble is unavailable. Zero duration cancels.
#if defined(__ANDROID__) || defined(__IPHONEOS__)
void deviceHaptic(SDL_GameController* controller, float strength, Uint32 milliseconds);
#elif defined(__EMSCRIPTEN__)
inline void deviceHaptic(SDL_GameController*, float strength, Uint32 milliseconds) {
  EM_ASM({ Module.haptic($0, $1); }, strength, milliseconds);
}
#else
inline void deviceHaptic(SDL_GameController*, float, Uint32) {}
#endif

} // namespace glyph::platform
