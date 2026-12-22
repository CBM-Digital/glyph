#pragma once
#include "runtime/Resources.h"

#include "assets/AssetManager.h"
#include <SDL.h>
#if GLYPH_HAS_SDL_MIXER
#include <SDL_mixer.h>
#endif
#include <filesystem>
#include <list>
#include <map>
#include <unordered_map>
#include <vector>
#include <atomic>
#include <functional>

namespace glyph::game {
class GameHost;
}

namespace glyph::platform {

struct AudioAsset {
  std::vector<float> samples;
};

struct SDLAudio {
  std::map<StringId, runtime::ResourceUse> usage;
  SDL_AudioDeviceID audioDevice = 0;
  std::function<void(SDL_AudioDeviceID, int)> pauseDevice = SDL_PauseAudioDevice;
  std::function<void(SDL_AudioDeviceID)> clearQueue = SDL_ClearQueuedAudio;
  SDL_AudioSpec audioSpec{};
  bool nativeAudioPaused = false;
  std::atomic<bool> focusMuted{false};
#if GLYPH_HAS_SDL_MIXER
  // Seven one-shot channels at the reference tone's slowest rate.
  std::uint64_t pitchBudget = 7 * 96000;
  struct PitchBytes {
    std::uint64_t pinned = 0, idle = 0, finishing = 0;
  };
  PitchBytes pitchBytes() const;
  bool mixerOpen = false;
#endif

  std::unordered_map<StringId, AudioAsset> queuedAssets;
#if GLYPH_HAS_SDL_MIXER
  using PitchKey = std::pair<StringId, int>;
  struct Variant {
    Mix_Chunk* chunk;
    runtime::ResourceUse use;
    std::list<PitchKey>::iterator position;
  };
  std::list<PitchKey> recent;
  std::uint64_t resident = 0;
  void trimPitch(std::uint64_t limit);
  std::vector<std::pair<std::string, Mix_Chunk*>> finishingSounds;
  std::unordered_map<StringId, Mix_Chunk*> chunks;
  std::unordered_map<StringId, Mix_Music*> tracks;
  std::map<PitchKey, Variant> pitched;
#endif

  void load(const assets::AssetInfo& asset, const std::filesystem::path& path);
  void clearAssets(bool keepPlayingSounds = false);
  void process(game::GameHost& host, std::uint64_t frame = 0);
  void open(bool lowLatency);
  void close();
  void setPaused(bool paused);
  void setFocusMuted(bool mute);

private:
  float musicVolume = 0.2f;
#if GLYPH_HAS_SDL_MIXER
  void releaseFinishedSounds();
  Mix_Chunk* pitchedChunk(StringId asset, Mix_Chunk* source, float pitch, std::uint64_t frame);
#endif
};

void enqueueSceneMusic(game::GameHost& host);

#if GLYPH_HAS_SDL_MIXER
void SDLCALL filterOutput(void* data, Uint8* stream, int length);
#endif

} // namespace glyph::platform
