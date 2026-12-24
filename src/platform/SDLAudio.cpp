#include "platform/SDLAudio.h"

#include "game/GameHost.h"
#include "profile/ProfileStore.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <stdexcept>
#include <fstream>
#include <numbers>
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
  if (audioDevice)
    pauseDevice(audioDevice, 0);
  else
    std::cerr << "warning: audio disabled: " << SDL_GetError() << '\n';
}

void SDLAudio::close() {
  clearAssets();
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

static AudioAsset makeTone(float frequency, float seconds, float volume, int sampleRate) {
  const int frames = std::max(1, static_cast<int>(seconds * sampleRate));
  AudioAsset asset;
  asset.samples.resize(static_cast<std::size_t>(frames * 2));
  for (int i = 0; i < frames; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(sampleRate);
    const float envelope =
        std::min(1.0f, static_cast<float>(frames - i) / static_cast<float>(sampleRate) * 8.0f);
    const float sample = std::sin(t * frequency * 2.0f * std::numbers::pi_v<float>) * volume * envelope;
    asset.samples[static_cast<std::size_t>(i * 2)] = sample;
    asset.samples[static_cast<std::size_t>(i * 2 + 1)] = sample;
  }
  return asset;
}

static AudioAsset loadTone(const std::filesystem::path& path, int sampleRate, bool music) {
  std::ifstream input(path);
  float frequency = music ? 220.0f : 660.0f;
  float seconds = music ? 1.5f : 0.18f;
  float volume = music ? 0.18f : 0.35f;
  if (input) {
    input >> frequency >> seconds >> volume;
  }
  return makeTone(frequency, seconds, volume, sampleRate);
}

static AudioAsset loadWav(const std::filesystem::path& path, const SDL_AudioSpec& targetSpec) {
  SDL_AudioSpec sourceSpec{};
  Uint8* sourceData = nullptr;
  Uint32 sourceBytes = 0;
  if (!SDL_LoadWAV(path.string().c_str(), &sourceSpec, &sourceData, &sourceBytes)) {
    return {};
  }

  SDL_AudioCVT cvt{};
  if (SDL_BuildAudioCVT(&cvt, sourceSpec.format, sourceSpec.channels, sourceSpec.freq, targetSpec.format,
                        targetSpec.channels, targetSpec.freq) < 0) {
    SDL_FreeWAV(sourceData);
    return {};
  }

  cvt.len = static_cast<int>(sourceBytes);
  cvt.buf = static_cast<Uint8*>(SDL_malloc(static_cast<std::size_t>(cvt.len * cvt.len_mult)));
  std::memcpy(cvt.buf, sourceData, sourceBytes);
  SDL_FreeWAV(sourceData);
  if (SDL_ConvertAudio(&cvt) < 0) {
    SDL_free(cvt.buf);
    return {};
  }

  AudioAsset asset;
  const auto sampleCount = static_cast<std::size_t>(cvt.len_cvt / sizeof(float));
  asset.samples.assign(reinterpret_cast<float*>(cvt.buf), reinterpret_cast<float*>(cvt.buf) + sampleCount);
  SDL_free(cvt.buf);
  return asset;
}

static void queueAudio(SDL_AudioDeviceID device, const AudioAsset& asset, float volume, float pitch = 1.0f) {
  if (device == 0 || asset.samples.empty()) {
    return;
  }
  pitch = std::clamp(pitch, 0.25f, 4.0f);
  const std::size_t frames = asset.samples.size() / 2;
  std::vector<float> scaled(static_cast<std::size_t>(frames / pitch) * 2);
  for (std::size_t i = 0; i < scaled.size() / 2; ++i) {
    const double position = i * pitch;
    const auto a = std::min(static_cast<std::size_t>(position), frames - 1);
    const auto b = std::min(a + 1, frames - 1);
    const float frac = static_cast<float>(position - a);
    for (int c = 0; c < 2; ++c)
      scaled[i * 2 + c] = asset.samples[a * 2 + c] * (1 - frac) + asset.samples[b * 2 + c] * frac;
  }
  for (float& sample : scaled) {
    sample = std::clamp(sample * volume, -1.0f, 1.0f);
  }
  SDL_QueueAudio(device, scaled.data(), static_cast<Uint32>(scaled.size() * sizeof(float)));
}

#if GLYPH_HAS_SDL_MIXER
// The mixer uses signed 16-bit stereo at the synthesis rate.
static Mix_Chunk* mixerSamples(const AudioAsset& asset) {
  const auto bytes = asset.samples.size() * sizeof(Sint16);
  auto* pcm = static_cast<Sint16*>(SDL_malloc(bytes));
  if (!pcm) throw std::bad_alloc();
  std::transform(asset.samples.begin(), asset.samples.end(), pcm,
                 [](float sample) { return static_cast<Sint16>(std::clamp(sample, -1.0f, 1.0f) * 32767); });
  auto* chunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8*>(pcm), static_cast<Uint32>(bytes));
  if (chunk)
    chunk->allocated = 1;
  else
    SDL_free(pcm);
  return chunk;
}
#endif

void SDLAudio::load(const assets::AssetInfo& asset, const std::filesystem::path& path) {
  struct DecodeTimer {
    runtime::ResourceUse& use;
    runtime::ResourceUse::Clock::time_point start = runtime::ResourceUse::Clock::now();
    ~DecodeTimer() { use.decodeMs = runtime::ResourceUse::elapsed(start); }
  } timer{usage[asset.name]};
  const bool song = asset.type == assets::AssetType::Music;
  const bool synthesized = path.extension() == ".tone" || (song && path.extension() == ".music");
#if GLYPH_HAS_SDL_MIXER
  if (mixerOpen && !synthesized) {
    if (song) {
      if (auto* track = Mix_LoadMUS(path.string().c_str())) {
        tracks[asset.name] = track;
        return;
      }
    } else if (auto* chunk = Mix_LoadWAV(path.string().c_str())) {
      chunks[asset.name] = chunk;
      return;
    }
  }
#endif
  auto clip = synthesized ? loadTone(path, audioSpec.freq, song) : loadWav(path, audioSpec);
  if (clip.samples.empty()) {
    if (std::getenv("GLYPH_SMOKE_FRAMES"))
      throw std::runtime_error("Could not decode audio: " + path.string());
    clip =
        song ? makeTone(220.0f, 1.5f, 0.18f, audioSpec.freq) : makeTone(660.0f, 0.18f, 0.35f, audioSpec.freq);
  }
#if GLYPH_HAS_SDL_MIXER
  if (mixerOpen) {
    chunks[asset.name] = mixerSamples(clip);
    return;
  }
#endif
  queuedAssets[asset.name] = std::move(clip);
}

#if GLYPH_HAS_SDL_MIXER
// Only the main thread starts channels. Playback may finish during
// inspection, so a positive result can conservatively pin one extra tick.
static bool playing(Mix_Chunk* chunk) {
  const int channels = Mix_AllocateChannels(-1);
  for (int i = 1; i < channels; ++i)
    if (Mix_Playing(i) && Mix_GetChunk(i) == chunk) return true;
  return false;
}

SDLAudio::PitchBytes SDLAudio::pitchBytes() const {
  PitchBytes bytes;
  for (auto& [_, entry] : pitched)
    (playing(entry.chunk) ? bytes.pinned : bytes.idle) += entry.chunk->alen;
  for (auto& [_, chunk] : finishingSounds) bytes.finishing += chunk->alen;
  return bytes;
}

void SDLAudio::trimPitch(std::uint64_t limit) {
  for (auto it = recent.begin(); resident > limit && it != recent.end();) {
    auto entry = pitched.find(*it);
    auto* chunk = entry->second.chunk;
    if (playing(chunk)) {
      ++it;
      continue;
    }
    resident -= chunk->alen;
    Mix_FreeChunk(chunk);
    pitched.erase(entry);
    it = recent.erase(it);
  }
}

// Channel zero belongs to scene music. Keep one-shot samples alive until
// their last playback finishes, even when a pop destroys the owning host.
void SDLAudio::releaseFinishedSounds() {
  if (finishingSounds.empty()) return;
  std::erase_if(finishingSounds, [](const auto& entry) {
    auto* chunk = entry.second;
    if (playing(chunk)) return false;
    Mix_FreeChunk(chunk);
    return true;
  });
}
#endif

void SDLAudio::clearAssets([[maybe_unused]] bool keepPlayingSounds) {
#if GLYPH_HAS_SDL_MIXER
  if (mixerOpen) {
    Mix_HaltChannel(keepPlayingSounds ? 0 : -1);
    Mix_HaltMusic();
  }
  for (auto& [key, entry] : pitched)
    finishingSounds.emplace_back(std::to_string(key.first) + "/" + std::to_string(key.second), entry.chunk);
  pitched.clear();
  recent.clear();
  resident = 0;
  for (auto& [id, chunk] : chunks)
    if (chunk) finishingSounds.emplace_back(std::to_string(id), chunk);
  releaseFinishedSounds();
  chunks.clear();
  for (auto& [_, music] : tracks) {
    if (music) {
      Mix_FreeMusic(music);
    }
  }
  tracks.clear();
#endif
  queuedAssets.clear();
  usage.clear();
}

#if GLYPH_HAS_SDL_MIXER
Mix_Chunk* SDLAudio::pitchedChunk(StringId asset, Mix_Chunk* source, float pitch, std::uint64_t frame) {
  const int key = static_cast<int>(std::round(std::clamp(pitch, 0.25f, 4.0f) * 100));
  if (key == 100) return source;
  const auto cacheKey = std::make_pair(asset, key);
  auto found = pitched.find(cacheKey);
  if (found != pitched.end()) {
    auto& entry = found->second;
    entry.use.access(true, frame);
    recent.splice(recent.end(), recent, entry.position);
    return entry.chunk;
  }
  runtime::ResourceUse stats;
  stats.access(false, frame);
  auto start = runtime::ResourceUse::Clock::now();
  int frequency = 0, channels = 0;
  Uint16 format = 0;
  if (!Mix_QuerySpec(&frequency, &format, &channels) || format != AUDIO_S16SYS || channels != 2)
    return source;
  const auto* samples = reinterpret_cast<const Sint16*>(source->abuf);
  const std::size_t frames = source->alen / (sizeof(Sint16) * 2);
  if (frames == 0) return source;
  const double rate = key / 100.0;
  const std::size_t count = static_cast<std::size_t>(frames / rate);
  if (!count || count > UINT32_MAX / 4) return source;
  auto* output = static_cast<Sint16*>(SDL_malloc(count * 2 * sizeof(Sint16)));
  if (!output) return source;
  for (std::size_t i = 0; i < count; ++i) {
    const double position = i * rate;
    const auto a = std::min(static_cast<std::size_t>(position), frames - 1), b = std::min(a + 1, frames - 1);
    const double fraction = position - a;
    for (int c = 0; c < 2; ++c)
      output[i * 2 + c] =
          static_cast<Sint16>(samples[a * 2 + c] * (1 - fraction) + samples[b * 2 + c] * fraction);
  }
  auto* chunk =
      Mix_QuickLoad_RAW(reinterpret_cast<Uint8*>(output), static_cast<Uint32>(count * 2 * sizeof(Sint16)));
  if (!chunk) {
    SDL_free(output);
    return source;
  }
  chunk->allocated = 1;
  stats.decodeMs = runtime::ResourceUse::elapsed(start);
  recent.push_back(cacheKey);
  pitched.emplace(cacheKey, Variant{chunk, stats, std::prev(recent.end())});
  resident += chunk->alen;
  return chunk;
}
#endif

void SDLAudio::process(game::GameHost& host, std::uint64_t frame) {
  // A paused scene can queue music on activation. Starting a new mixer
  // channel now would bypass the earlier device pause.
  if (host.audio().paused()) return;
  const auto mute =
      host.vm().profile()
          ? host.vm().profile()->get(":muted", script::Value::booleanValue(false), host.vm().interner())
          : script::Value::booleanValue(false);
  const bool muted = mute.kind == script::ValueKind::Bool && mute.boolean;
#if GLYPH_HAS_SDL_MIXER
  if (mixerOpen) {
    releaseFinishedSounds();
    trimPitch(pitchBudget);
    if (muted) Mix_Volume(-1, 0);
    Mix_Volume(0, muted ? 0 : static_cast<int>(musicVolume * MIX_MAX_VOLUME));
    Mix_VolumeMusic(muted ? 0 : static_cast<int>(musicVolume * MIX_MAX_VOLUME));
  }
#endif
  for (const auto& command : host.audio().commands()) {
    if (command.type == audio::AudioCommandType::PlayMusic || command.type == audio::AudioCommandType::PlaySound)
      if (auto it = usage.find(command.asset); it != usage.end()) it->second.access(true, frame);
    switch (command.type) {
    case audio::AudioCommandType::PlaySound:
#if GLYPH_HAS_SDL_MIXER
      if (auto chunk = chunks.find(command.asset); chunk != chunks.end() && chunk->second) {
        const int channel = Mix_PlayChannel(-1, pitchedChunk(command.asset, chunk->second, command.pitch, frame), 0);
        // The channel now pins its chunk, or playback failed and it is disposable.
        trimPitch(pitchBudget);
        if (channel >= 0)
          Mix_Volume(channel, static_cast<int>(std::clamp((muted ? 0.0f : command.volume), 0.0f, 1.0f) *
                                               MIX_MAX_VOLUME));
        break;
      }
#endif
      [[fallthrough]];
    case audio::AudioCommandType::PlayMusic: {
#if GLYPH_HAS_SDL_MIXER
      if (mixerOpen && command.type == audio::AudioCommandType::PlayMusic) {
        Mix_HaltChannel(0);
        musicVolume = std::clamp(command.volume, 0.0f, 1.0f);
        if (auto chunk = chunks.find(command.asset); chunk != chunks.end() && chunk->second) {
          Mix_HaltMusic();
          Mix_Volume(0, muted ? 0 : static_cast<int>(musicVolume * MIX_MAX_VOLUME));
          Mix_PlayChannel(0, chunk->second, -1);
          break;
        }
        if (auto music = tracks.find(command.asset); music != tracks.end() && music->second) {
          Mix_VolumeMusic(muted ? 0 : static_cast<int>(musicVolume * MIX_MAX_VOLUME));
          Mix_PlayMusic(music->second, -1);
          break;
        }
      }
#endif
      auto found = queuedAssets.find(command.asset);
      if (found != queuedAssets.end() && !focusMuted) {
        queueAudio(audioDevice, found->second, muted ? 0.0f : command.volume, command.pitch);
      }
      break;
    }
    case audio::AudioCommandType::StopMusic:
#if GLYPH_HAS_SDL_MIXER
      if (mixerOpen) {
        Mix_HaltMusic();
        Mix_HaltChannel(0);
      }
#endif
      if (audioDevice) clearQueue(audioDevice);
      break;
    case audio::AudioCommandType::SetMusicVolume:
      musicVolume = std::clamp(command.volume, 0.0f, 1.0f);
#if GLYPH_HAS_SDL_MIXER
      if (mixerOpen)
        Mix_VolumeMusic(
            static_cast<int>(std::clamp((muted ? 0.0f : command.volume), 0.0f, 1.0f) * MIX_MAX_VOLUME));
#endif
      break;
    }
  }
  host.audio().flush();
}

void enqueueSceneMusic(game::GameHost& host) {
  for (const auto& asset : host.assets().assets()) {
    if (asset.type == assets::AssetType::Music) {
      audio::AudioCommand command{};
      command.type = audio::AudioCommandType::PlayMusic;
      command.asset = asset.name;
      command.handle = host.assets().music(asset.name);
      command.volume = 0.2f;
      host.audio().enqueue(command);
      break;
    }
  }
}

} // namespace glyph::platform
