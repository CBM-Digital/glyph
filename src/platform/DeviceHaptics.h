#pragma once

#include <SDL.h>

namespace glyph::platform {

// Called when SDL controller rumble is unavailable. Zero duration cancels.
#if defined(__ANDROID__)
void deviceHaptic(SDL_GameController* controller, float strength, Uint32 milliseconds);
#else
inline void deviceHaptic(SDL_GameController*, float, Uint32) {}
#endif

} // namespace glyph::platform
