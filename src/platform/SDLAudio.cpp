#include "platform/SDLAudio.h"

#if GLYPH_HAS_SDL_MIXER
#include <SDL_mixer.h>
#endif
#include <iostream>

namespace glyph::platform {

#if GLYPH_HAS_SDL_MIXER
// Silence the output without changing channel gains or playback clocks.
void SDLCALL filterOutput(void* data, Uint8* stream, int length) {
  if (static_cast<SDLAudio*>(data)->focusMuted) SDL_memset(stream, 0, length);
}
#endif

void SDLAudio::open(bool lowLatency) {
  audioSpec = {};
  audioSpec.freq = 48000;
  audioSpec.format = AUDIO_F32SYS;
  audioSpec.channels = 2;
  audioSpec.samples = lowLatency ? 1024 : 2048;
#if GLYPH_HAS_SDL_MIXER
  if (Mix_OpenAudioDevice(audioSpec.freq, AUDIO_S16SYS, 2, audioSpec.samples, nullptr, 0) == 0) {
    mixerOpen = true;
    Mix_SetPostMix(filterOutput, this);
    Mix_ReserveChannels(1); // Channel zero loops synthesized music.
    return;
  }
  std::cerr << "warning: falling back to queued audio: " << Mix_GetError() << '\n';
#endif
  audioDevice = SDL_OpenAudioDevice(nullptr, 0, &audioSpec, nullptr, 0);
  if (audioDevice) pauseDevice(audioDevice, 0);
  else std::cerr << "warning: audio disabled: " << SDL_GetError() << '\n';
}

void SDLAudio::close() {
  if (audioDevice) {
    SDL_CloseAudioDevice(audioDevice);
    audioDevice = 0;
  }
#if GLYPH_HAS_SDL_MIXER
  if (mixerOpen) {
    Mix_SetPostMix(nullptr, nullptr);
    Mix_CloseAudio();
    mixerOpen = false;
  }
#endif
  nativeAudioPaused = false;
  focusMuted = false;
}

void SDLAudio::setFocusMuted(bool mute) {
  if (mute == focusMuted) return;
  focusMuted = mute;
  if (mute && audioDevice) clearQueue(audioDevice);
}

void SDLAudio::setPaused(bool paused) {
  if (nativeAudioPaused == paused) {
    return;
  }

  if (audioDevice != 0) {
    pauseDevice(audioDevice, paused ? 1 : 0);
  }
#if GLYPH_HAS_SDL_MIXER
  if (mixerOpen) {
    if (paused) {
      Mix_Pause(-1);
      Mix_PauseMusic();
    } else {
      Mix_Resume(-1);
      Mix_ResumeMusic();
    }
  }
#endif
  nativeAudioPaused = paused;
}

} // namespace glyph::platform
