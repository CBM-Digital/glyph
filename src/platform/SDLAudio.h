#pragma once

#include <SDL.h>
#include <atomic>
#include <functional>

namespace glyph::platform {

struct SDLAudio {
  SDL_AudioDeviceID audioDevice = 0;
  std::function<void(SDL_AudioDeviceID, int)> pauseDevice = SDL_PauseAudioDevice;
  std::function<void(SDL_AudioDeviceID)> clearQueue = SDL_ClearQueuedAudio;
  SDL_AudioSpec audioSpec {};
  bool nativeAudioPaused = false;
  std::atomic<bool> focusMuted{false};
#if GLYPH_HAS_SDL_MIXER
  bool mixerOpen = false;
#endif

  void open(bool lowLatency);
  void close();
  void setPaused(bool paused);
  void setFocusMuted(bool mute);
};

#if GLYPH_HAS_SDL_MIXER
void SDLCALL filterOutput(void* data, Uint8* stream, int length);
#endif

} // namespace glyph::platform
