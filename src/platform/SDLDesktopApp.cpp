#include "platform/SDLSession.h"
#include "platform/SDLInternal.h"
#include "platform/DeviceHaptics.h"

#include "audio/AudioSystem.h"
#include "render/DrawCommand.h"
#include "runtime/RuntimeShell.h"
#include "script/Error.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#endif
#if GLYPH_HAS_SDL_IMAGE
#include <SDL_image.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <span>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace glyph::platform {
#if defined(__MACOSX__) || defined(__IPHONEOS__)
void appleExport(SDL_Window*, media::Control, const profile::Bytes&, std::shared_ptr<media::Transfer>);
#elif defined(__ANDROID__)
bool androidCanShare();
void androidShare(const profile::Bytes&, media::Transfer&);
void androidPoll(media::Transfer&);
#endif
#ifdef __MACOSX__
int SDLCALL recordMacFocus(void*, SDL_Event*);
#endif
constexpr float pi = 3.14159265358979323846f;

struct Transform {
  float a = 1.0f;
  float b = 0.0f;
  float c = 0.0f;
  float d = 1.0f;
  float tx = 0.0f;
  float ty = 0.0f;
};

static Color parseColor(const std::string& value);

bool LightingCache::prepare(SDL_Renderer* renderer, int w, int h, bool aligned) {
  if (!radial) {
    std::array<Uint32, 64 * 64> pixels{};
    for (int y = 0; y < 64; ++y) {
      for (int x = 0; x < 64; ++x) {
        const double t = std::max(0., 1 - std::hypot(x - 31.5, y - 31.5) / 31.5);
        pixels[y * 64 + x] = (Uint32(255 * t * t) << 24) | 0xffffff;
      }
    }
    radial = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 64, 64);
    if (!radial || SDL_UpdateTexture(radial, nullptr, pixels.data(), 64 * sizeof(Uint32)) < 0) {
      SDL_DestroyTexture(radial);
      radial = nullptr;
      return false;
    }
    SDL_RendererInfo info{};
    fallback = SDL_GetRendererInfo(renderer, &info) < 0 || !(info.flags & SDL_RENDERER_ACCELERATED)
               || !SDL_RenderTargetSupported(renderer);
    if (SDL_SetTextureBlendMode(radial, SDL_BLENDMODE_ADD) < 0) {
      SDL_SetTextureBlendMode(radial, SDL_BLENDMODE_BLEND);
      fallback = true;
    }
  }
  if (fallback || w <= 0 || h <= 0) return false;
  if (map && width == w && height == h && alignedMap == aligned) return true;
  SDL_DestroyTexture(map);
  alignedMap = aligned;
  width = w;
  height = h;
  ambient.clear();
  map = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET,
                          aligned ? w : (w + 1) / 2, aligned ? h : (h + 1) / 2);
  if (!map || SDL_SetTextureBlendMode(map, SDL_BLENDMODE_MOD) < 0 ||
      SDL_SetTextureScaleMode(map, aligned ? SDL_ScaleModeNearest : SDL_ScaleModeLinear) < 0) fallback = true;
  return !fallback;
}

SDL_Texture* LightingCache::pixelMask(SDL_Renderer* renderer, int size) {
  for (const auto& mask : masks)
    if (mask.size == size) return mask.texture;
  std::vector<Uint32> pixels(size * size);
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      const double t = std::max(0., 1 - std::hypot(2.0 * x + 1 - size, 2.0 * y + 1 - size) / size);
      pixels[y * size + x] = (Uint32(255 * t * t) << 24) | 0xffffff;
    }
  }
  SDL_BlendMode blend;
  auto* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, size, size);
  if (!texture || SDL_UpdateTexture(texture, nullptr, pixels.data(), size * sizeof(Uint32)) < 0 ||
      SDL_GetTextureBlendMode(radial, &blend) < 0 || SDL_SetTextureBlendMode(texture, blend) < 0 ||
      SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest) < 0) {
    SDL_DestroyTexture(texture);
    return nullptr;
  }
  auto& slot = masks[nextMask++ % masks.size()];
  SDL_DestroyTexture(slot.texture);
  slot = {size, texture};
  return texture;
}

bool LightingCache::draw(SDL_Renderer* renderer, const Light& light, float sx, float sy, float gain, bool aligned) {
  if (!radial) return false;
  SDL_FRect dst{(light.x - light.radius) * sx, (light.y - light.radius) * sy,
                2 * light.radius * sx, 2 * light.radius * sy};
  auto* texture = radial;
  if (aligned) {
    // Integral logical bounds and an integral number of logical pixels per
    // texel keep every nearest-neighbour sample on the presentation grid.
    if (!std::isfinite(light.radius) || light.radius <= 0) return true;
    const double diameter = std::max(1., std::round(2.0 * light.radius));
    const double step = std::ceil(diameter / 128.);
    const int size = int(std::round(diameter / step));
    texture = pixelMask(renderer, size);
    if (!texture) return false;
    dst.w = dst.h = float(size * step);
    dst.x = std::round(light.x - dst.w / 2);
    dst.y = std::round(light.y - dst.h / 2);
  }
  return SDL_SetTextureColorMod(texture, light.red, light.green, light.blue) == 0 &&
         SDL_SetTextureAlphaMod(texture, Uint8(light.alpha * gain)) == 0 &&
         SDL_RenderCopyF(renderer, texture, nullptr, &dst) == 0;
}

bool LightingCache::composite(SDL_Renderer* renderer, const std::string& tint, const std::vector<Light>& points) {
  if (ambient != tint || lights != points) {
    auto* previous = SDL_GetRenderTarget(renderer);
    if (SDL_SetRenderTarget(renderer, map) < 0) return false;
    const auto color = parseColor(tint);
    bool ok = SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, 255) == 0 &&
              SDL_RenderClear(renderer) == 0;
    const float sx = alignedMap ? 1.f : ((width + 1) / 2) / float(width);
    const float sy = alignedMap ? 1.f : ((height + 1) / 2) / float(height);
    for (const auto& light : points) ok = ok && draw(renderer, light, sx, sy, 1);
    if (SDL_SetRenderTarget(renderer, previous) < 0 || !ok) return false;
    ambient = tint;
    lights = points;
  }
  return SDL_RenderCopy(renderer, map, nullptr, nullptr) == 0;
}

void CaptureTargets::reset() {
  if (owner) {
    *owner = {};
    owner->unavailable = owner->error = ":context-lost";
  }
  for (auto& entry : uploaded) SDL_DestroyTexture(entry.second);
  for (auto* slot : slots) if (slot) SDL_DestroyTexture(slot);
  *this = {};
}

#ifdef __EMSCRIPTEN__
static void fitWebSurface(SDLState& sdl, int logicalWidth, int logicalHeight) {
  // The host page controls the displayed size. Render directly into its device
  // pixels so a sprite drawn at half scale can retain its original texels.
  double cssWidth = 0, cssHeight = 0;
  if (emscripten_get_element_css_size("#canvas", &cssWidth, &cssHeight) != EMSCRIPTEN_RESULT_SUCCESS ||
      cssWidth <= 0 || cssHeight <= 0) return;
  double density = emscripten_get_device_pixel_ratio();
  // A CPU framebuffer can still show texels from double-density art. Avoid
  // drawing those same texels dozens of times on large Retina displays.
  if (sdl.softwareSurface) density = std::min({density, 2 * logicalWidth / cssWidth,
                                               2 * logicalHeight / cssHeight});
  const int width = std::max(1, static_cast<int>(std::lround(cssWidth * density)));
  const int height = std::max(1, static_cast<int>(std::lround(cssHeight * density)));
  int currentWidth, currentHeight;
  SDL_GetWindowSize(sdl.window, &currentWidth, &currentHeight);
  if (width != currentWidth || height != currentHeight) SDL_SetWindowSize(sdl.window, width, height);
}
#endif

int fitWindowScale(int width, int height, int requested, SDL_Rect usable) {
  // Leave room for window decorations above the content.
  if (usable.w <= 0 || usable.h <= 0) return std::min(requested, 3);
  return std::max(1, std::min({requested, usable.w / width, (usable.h - 32) / height}));
}

SDL_Window* createSceneWindow(const game::GameDefinition& scene, const SDLAppOptions& options) {
  const int width = static_cast<int>(scene.logicalSize.x);
  const int height = static_cast<int>(scene.logicalSize.y);
  if (width <= 0 || height <= 0) throw std::runtime_error("Invalid logical window size");
  int scale = 1;
  Uint32 flags = SDL_WINDOW_SHOWN;
#ifdef __EMSCRIPTEN__
  SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
#else
  flags |= SDL_WINDOW_ALLOW_HIGHDPI;
#if !defined(__ANDROID__) && !defined(__IPHONEOS__)
  if (!options.fullscreen && scene.windowScale > 1) {
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(0, &usable) != 0) usable = {};
    scale = fitWindowScale(width, height, scene.windowScale, usable);
  }
#endif
#endif
  if (options.resizableWindow) flags |= SDL_WINDOW_RESIZABLE;
  if (options.fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
  auto* window = SDL_CreateWindow(scene.title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  width * scale, height * scale, flags);
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(__IPHONEOS__)
  if (window && options.resizableWindow && scene.windowScale > 1 && !options.fullscreen)
    SDL_SetWindowMinimumSize(window, width, height);
#endif
  return window;
}

static void applySceneWindow(SDLState& sdl, const game::GameHost& host) {
  const int width = static_cast<int>(host.definition().logicalSize.x);
  const int height = static_cast<int>(host.definition().logicalSize.y);
  SDL_SetWindowTitle(sdl.window, host.definition().title.c_str());
#ifdef __EMSCRIPTEN__
  EM_ASM({ Module.sceneChanged(UTF8ToString($0), $1, $2); }, host.definition().title.c_str(), width, height);
  fitWebSurface(sdl, width, height);
#endif
  SDL_RenderSetLogicalSize(sdl.renderer, width, height);
}

static int hexValue(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return 10 + c - 'a';
  }
  if (c >= 'A' && c <= 'F') {
    return 10 + c - 'A';
  }
  return 0;
}

static Color parseColor(const std::string& value) {
  if (value.size() == 4 && value[0] == '#') {
    return Color{static_cast<Uint8>(hexValue(value[1]) * 17),
                 static_cast<Uint8>(hexValue(value[2]) * 17),
                 static_cast<Uint8>(hexValue(value[3]) * 17), 255};
  }
  if (value.size() == 7 && value[0] == '#') {
    return Color{static_cast<Uint8>(hexValue(value[1]) * 16 + hexValue(value[2])),
                 static_cast<Uint8>(hexValue(value[3]) * 16 + hexValue(value[4])),
                 static_cast<Uint8>(hexValue(value[5]) * 16 + hexValue(value[6])), 255};
  }
  return Color{};
}

static Color filteredColor(const std::string& value, const render::ColorFilter& filter) {
  Color color = parseColor(value);
  auto rgb = filter.apply(color.r, color.g, color.b);
  return Color{rgb[0], rgb[1], rgb[2], color.a};
}

static void setColor(SDL_Renderer* renderer, const std::string& value, const render::ColorFilter& filter) {
  const Color color = filteredColor(value, filter);
  SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
}

static SDL_FPoint apply(const Transform& t, float x, float y) {
  return SDL_FPoint{t.a * x + t.c * y + t.tx, t.b * x + t.d * y + t.ty};
}

static Transform multiply(const Transform& lhs, const Transform& rhs) {
  Transform out;
  out.a = lhs.a * rhs.a + lhs.c * rhs.b;
  out.b = lhs.b * rhs.a + lhs.d * rhs.b;
  out.c = lhs.a * rhs.c + lhs.c * rhs.d;
  out.d = lhs.b * rhs.c + lhs.d * rhs.d;
  out.tx = lhs.a * rhs.tx + lhs.c * rhs.ty + lhs.tx;
  out.ty = lhs.b * rhs.tx + lhs.d * rhs.ty + lhs.ty;
  return out;
}

static Transform translateScaleRotate(float x, float y, float scale, float rotationDegrees) {
  const float radians = rotationDegrees * pi / 180.0f;
  const float cs = std::cos(radians) * scale;
  const float sn = std::sin(radians) * scale;
  return Transform{cs, sn, -sn, cs, x, y};
}

static std::optional<std::vector<Uint32>> loadPPM(const std::filesystem::path& path, int& width, int& height) {
  std::ifstream input(path);
  if (!input) {
    return std::nullopt;
  }

  std::string magic;
  input >> magic;
  if (magic != "P3") {
    return std::nullopt;
  }

  input >> width >> height;
  int maxValue = 255;
  input >> maxValue;
  if (width <= 0 || height <= 0 || maxValue <= 0) {
    return std::nullopt;
  }

  std::vector<Uint32> pixels(static_cast<std::size_t>(width * height));
  for (int i = 0; i < width * height; ++i) {
    int r = 0;
    int g = 0;
    int b = 0;
    input >> r >> g >> b;
    r = std::clamp(r * 255 / maxValue, 0, 255);
    g = std::clamp(g * 255 / maxValue, 0, 255);
    b = std::clamp(b * 255 / maxValue, 0, 255);
    pixels[static_cast<std::size_t>(i)] =
        0xff000000u | (static_cast<Uint32>(r) << 16u) | (static_cast<Uint32>(g) << 8u) |
        static_cast<Uint32>(b);
  }
  return pixels;
}

TextureAsset textureFromPixels(SDL_Renderer* renderer, std::vector<Uint32> pixels, int width, int height) {
  auto* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, width, height);
  if (!texture || SDL_UpdateTexture(texture, nullptr, pixels.data(), width * sizeof(Uint32)) < 0) {
    SDL_DestroyTexture(texture);
    throw script::RuntimeError(std::string("unable to upload sprite texture: ") + SDL_GetError());
  }
  SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
  return TextureAsset{texture, width, height, std::move(pixels)};
}

static SDL_Texture* filteredTexture(SDL_Renderer* renderer, TextureAsset& asset, const render::ColorFilter& filter) {
  if (filter.isTint()) {
    const auto rgb = filter.apply(255, 255, 255);
    SDL_SetTextureColorMod(asset.texture, rgb[0], rgb[1], rgb[2]);
    return asset.texture;
  }
  if (asset.filtered && asset.cachedFilter == filter) return asset.filtered;
  std::vector<Uint32> shifted(asset.pixels.size());
  std::transform(asset.pixels.begin(), asset.pixels.end(), shifted.begin(), [&](Uint32 pixel) {
    const auto rgb = filter.apply((pixel >> 16) & 255, (pixel >> 8) & 255, pixel & 255);
    return (pixel & 0xff000000u) | (Uint32(rgb[0]) << 16) | (Uint32(rgb[1]) << 8) | rgb[2];
  });
  auto variant = textureFromPixels(renderer, std::move(shifted), asset.w, asset.h);
  SDL_DestroyTexture(asset.filtered);
  asset.filtered = variant.texture;
  asset.cachedFilter = filter;
  return asset.filtered;
}

static TextureAsset makeFallbackTexture(SDL_Renderer* renderer, StringId name) {
  constexpr int size = 32;
  std::vector<Uint32> pixels(size * size);
  const Uint8 r = static_cast<Uint8>(80 + (name * 53) % 160);
  const Uint8 g = static_cast<Uint8>(80 + (name * 97) % 160);
  const Uint8 b = static_cast<Uint8>(80 + (name * 31) % 160);
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      const bool border = x < 2 || y < 2 || x >= size - 2 || y >= size - 2;
      const bool checker = ((x / 8) + (y / 8)) % 2 == 0;
      const Uint8 shade = static_cast<Uint8>(border ? 255 : (checker ? 210 : 140));
      pixels[static_cast<std::size_t>(y * size + x)] =
          0xff000000u | (static_cast<Uint32>((r * shade) / 255) << 16u) |
          (static_cast<Uint32>((g * shade) / 255) << 8u) | static_cast<Uint32>((b * shade) / 255);
    }
  }
  return textureFromPixels(renderer, pixels, size, size);
}

TextureAsset loadTexture(SDL_Renderer* renderer, const std::filesystem::path& path, StringId name) {
  int w = 0;
  int h = 0;
#if GLYPH_HAS_SDL_IMAGE
  SDL_Surface* surface = IMG_Load(path.string().c_str());
#else
  SDL_Surface* surface = nullptr;
#endif
  if (!surface) {
    if (auto ppm = loadPPM(path, w, h))
      return textureFromPixels(renderer, std::move(*ppm), w, h);
    surface = SDL_LoadBMP(path.string().c_str());
  }
  if (surface) {
    SDL_Surface* argb = SDL_ConvertSurfaceFormat(surface, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(surface);
    if (argb) {
      w = argb->w;
      h = argb->h;
      std::vector<Uint32> pixels(static_cast<std::size_t>(w) * h);
      for (int y = 0; y < h; ++y)
        std::memcpy(pixels.data() + static_cast<std::size_t>(y) * w,
                    static_cast<Uint8*>(argb->pixels) + static_cast<std::size_t>(y) * argb->pitch,
                    w * sizeof(Uint32));
      SDL_FreeSurface(argb);
      return textureFromPixels(renderer, std::move(pixels), w, h);
    }
  }

  std::cerr << "warning: using fallback texture for " << path << '\n';
  return makeFallbackTexture(renderer, name);
}

static FontAsset loadFont(const std::filesystem::path& path, SDLState& sdl) {
  FontAsset font;
#if GLYPH_HAS_SDL_TTF
  font.path = path.string();
#else
  (void)path;
#endif
  (void)sdl;
  return font;
}

static AudioAsset makeTone(float frequency, float seconds, float volume, int sampleRate) {
  const int frames = std::max(1, static_cast<int>(seconds * sampleRate));
  AudioAsset asset;
  asset.samples.resize(static_cast<std::size_t>(frames * 2));
  for (int i = 0; i < frames; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(sampleRate);
    const float envelope = std::min(1.0f, static_cast<float>(frames - i) / static_cast<float>(sampleRate) * 8.0f);
    const float sample = std::sin(t * frequency * 2.0f * pi) * volume * envelope;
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
  SDL_AudioSpec sourceSpec {};
  Uint8* sourceData = nullptr;
  Uint32 sourceBytes = 0;
  if (!SDL_LoadWAV(path.string().c_str(), &sourceSpec, &sourceData, &sourceBytes)) {
    return {};
  }

  SDL_AudioCVT cvt {};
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
  const std::size_t frames = asset.samples.size()/2;
  std::vector<float> scaled(static_cast<std::size_t>(frames / pitch)*2);
  for (std::size_t i=0;i<scaled.size()/2;++i) {
    const double position=i*pitch;
    const auto a=std::min(static_cast<std::size_t>(position),frames-1);
    const auto b=std::min(a+1,frames-1);
    const float frac=static_cast<float>(position-a);
    for(int c=0;c<2;++c) scaled[i*2+c]=asset.samples[a*2+c]*(1-frac)+asset.samples[b*2+c]*frac;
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
  std::transform(asset.samples.begin(), asset.samples.end(), pcm, [](float sample) {
    return static_cast<Sint16>(std::clamp(sample, -1.0f, 1.0f) * 32767);
  });
  auto* chunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8*>(pcm), static_cast<Uint32>(bytes));
  if (chunk) chunk->allocated = 1;
  else SDL_free(pcm);
  return chunk;
}
#endif

static void loadSDLAssets(SDLState& sdl, runtime::RuntimeShell& shell) {
  for (const auto& asset : shell.host().assets().assets()) {
    const auto path = shell.assetPath(asset.path);
    switch (asset.type) {
    case assets::AssetType::Texture:
      sdl.textures[asset.name] = loadTexture(sdl.renderer, path, asset.name);
      break;
    case assets::AssetType::Font:
      sdl.fonts[asset.name] = loadFont(path, sdl);
      break;
    case assets::AssetType::Sound:
#if GLYPH_HAS_SDL_MIXER
      if (sdl.mixerOpen && path.extension() != ".tone") {
        sdl.chunks[asset.name] = Mix_LoadWAV(path.string().c_str());
        if (sdl.chunks[asset.name]) {
          break;
        }
      }
#endif
      if (path.extension() == ".tone") {
        sdl.audio[asset.name] = loadTone(path, sdl.audioSpec.freq, false);
      } else {
        sdl.audio[asset.name] = loadWav(path, sdl.audioSpec);
      }
      if (sdl.audio[asset.name].samples.empty()) {
        sdl.audio[asset.name] = makeTone(660.0f, 0.18f, 0.35f, sdl.audioSpec.freq);
      }
      break;
    case assets::AssetType::Music:
#if GLYPH_HAS_SDL_MIXER
      if (sdl.mixerOpen && path.extension() != ".tone" && path.extension() != ".music") {
        sdl.music[asset.name] = Mix_LoadMUS(path.string().c_str());
        if (sdl.music[asset.name]) {
          break;
        }
      }
#endif
      if (path.extension() == ".tone" || path.extension() == ".music") {
        sdl.audio[asset.name] = loadTone(path, sdl.audioSpec.freq, true);
      } else {
        sdl.audio[asset.name] = loadWav(path, sdl.audioSpec);
      }
      if (sdl.audio[asset.name].samples.empty()) {
        sdl.audio[asset.name] = makeTone(220.0f, 1.5f, 0.18f, sdl.audioSpec.freq);
      }
      break;
    case assets::AssetType::Script:
    case assets::AssetType::Unknown:
      break;
    }
#if GLYPH_HAS_SDL_MIXER
    if (sdl.mixerOpen) {
      auto samples = sdl.audio.find(asset.name);
      if (samples != sdl.audio.end()) {
        sdl.chunks[asset.name] = mixerSamples(samples->second);
        sdl.audio.erase(samples);
      }
    }
#endif
  }
}

#if GLYPH_HAS_SDL_MIXER
// Channel zero belongs to scene music. Keep one-shot samples alive until
// their last playback finishes, even when a pop destroys the owning host.
static void releaseFinishedSounds(SDLState& sdl) {
  if (sdl.finishingSounds.empty()) return;
  const int channels = Mix_AllocateChannels(-1);
  std::erase_if(sdl.finishingSounds, [channels](Mix_Chunk* chunk) {
    for (int i = 1; i < channels; ++i)
      if (Mix_Playing(i) && Mix_GetChunk(i) == chunk) return false;
    Mix_FreeChunk(chunk);
    return true;
  });
}
#endif

void clearLoadedAssets(SDLState& sdl, [[maybe_unused]] bool keepPlayingSounds) {
  for (auto& [_, texture] : sdl.textures) {
    SDL_DestroyTexture(texture.filtered);
    if (texture.texture) {
      SDL_DestroyTexture(texture.texture);
    }
  }
  sdl.textures.clear();
  for (auto& [_, font] : sdl.fonts) {
    for (auto& [__, glyph] : font.glyphs) {
      if (glyph.texture) {
        SDL_DestroyTexture(glyph.texture);
      }
    }
#if GLYPH_HAS_SDL_TTF
    for (auto& [__, ttf] : font.fonts) {
      if (ttf) {
        TTF_CloseFont(ttf);
      }
    }
#endif
  }
  sdl.fonts.clear();
#if GLYPH_HAS_SDL_MIXER
  Mix_HaltChannel(keepPlayingSounds ? 0 : -1);
  Mix_HaltMusic();
  for (auto& [_, chunk] : sdl.pitched) sdl.finishingSounds.push_back(chunk);
  sdl.pitched.clear();
  for (auto& [_, chunk] : sdl.chunks)
    if (chunk) sdl.finishingSounds.push_back(chunk);
  releaseFinishedSounds(sdl);
  sdl.chunks.clear();
  for (auto& [_, music] : sdl.music) {
    if (music) {
      Mix_FreeMusic(music);
    }
  }
  sdl.music.clear();
#endif
  sdl.audio.clear();
}

#if GLYPH_HAS_SDL_MIXER
static Mix_Chunk* pitchedChunk(SDLState& sdl, StringId asset, Mix_Chunk* source, float pitch) {
  const int key=static_cast<int>(std::round(std::clamp(pitch,0.25f,4.0f)*100));
  if(key==100) return source;
  const auto cacheKey=std::make_pair(asset,key);
  if(auto found=sdl.pitched.find(cacheKey);found!=sdl.pitched.end()) return found->second;
  int frequency=0, channels=0; Uint16 format=0;
  if(!Mix_QuerySpec(&frequency,&format,&channels) || format!=AUDIO_S16SYS || channels!=2) return source;
  const auto* samples=reinterpret_cast<const Sint16*>(source->abuf);
  const std::size_t frames=source->alen/(sizeof(Sint16)*2);
  if(frames==0) return source;
  const double rate=key/100.0;
  const std::size_t count=static_cast<std::size_t>(frames/rate);
  auto* output=static_cast<Sint16*>(SDL_malloc(count*2*sizeof(Sint16)));
  if(!output) return source;
  for(std::size_t i=0;i<count;++i) {
    const double position=i*rate;
    const auto a=std::min(static_cast<std::size_t>(position),frames-1), b=std::min(a+1,frames-1);
    const double fraction=position-a;
    for(int c=0;c<2;++c) output[i*2+c]=static_cast<Sint16>(samples[a*2+c]*(1-fraction)+samples[b*2+c]*fraction);
  }
  auto* chunk=Mix_QuickLoad_RAW(reinterpret_cast<Uint8*>(output),static_cast<Uint32>(count*2*sizeof(Sint16)));
  if(!chunk) { SDL_free(output); return source; }
  chunk->allocated=1;
  sdl.pitched[cacheKey]=chunk;
  return chunk;
}
#endif

#if GLYPH_HAS_SDL_MIXER
void SDLCALL filterOutput(void* data, Uint8* stream, int length) {
  if (static_cast<SDLState*>(data)->focusMuted) SDL_memset(stream, 0, length);
}
#endif

// SDL additions use transient device indices. Input and removal use instance IDs.
bool openController(SDLState& sdl, int deviceIndex) {
  if (sdl.controller || !SDL_IsGameController(deviceIndex)) return false;
  auto* controller = SDL_GameControllerOpen(deviceIndex);
  if (!controller) return false;
  const auto id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controller));
  if (id < 0 || !SDL_GameControllerGetAttached(controller)) {
    SDL_GameControllerClose(controller);
    return false;
  }
  sdl.controller = controller;
  sdl.controllerId = id;
  return true;
}

static void selectController(SDLState& sdl) {
  for (int i = 0, count = SDL_NumJoysticks(); i < count; ++i)
    if (openController(sdl, i)) break;
}

void closeController(SDLState& sdl) {
  if (sdl.controller) SDL_GameControllerClose(sdl.controller);
  sdl.controller = nullptr;
  sdl.controllerId = -1;
}

static void stopHaptics(SDLState& sdl) {
#if SDL_VERSION_ATLEAST(2, 0, 9)
  if (sdl.hapticTarget == HapticTarget::Controller) SDL_GameControllerRumble(sdl.controller, 0, 0, 0);
#endif
  if (sdl.hapticTarget == HapticTarget::Device) deviceHaptic(nullptr, 0, 0);
  sdl.hapticTarget = HapticTarget::None;
}

void processHaptics(SDLState& sdl, runtime::RuntimeShell& shell) {
  auto& pending = shell.host().vm().pendingHaptic;
  if (!pending) return;
  const auto pulse = *pending;
  pending.reset();
  if (!pulse.milliseconds || shell.paused() || sdl.backgrounded || sdl.blurred || sdl.handoff) {
    stopHaptics(sdl);
    return;
  }
#if SDL_VERSION_ATLEAST(2, 0, 9)
  if (sdl.controller) {
    const auto magnitude = static_cast<Uint16>(std::max(1L, std::lround(pulse.strength * 65535)));
    if (SDL_GameControllerRumble(sdl.controller, magnitude, magnitude, pulse.milliseconds) == 0) {
      if (sdl.hapticTarget == HapticTarget::Device) stopHaptics(sdl);
      sdl.hapticTarget = HapticTarget::Controller;
      return;
    }
  }
#endif
  if (sdl.hapticTarget == HapticTarget::Controller) stopHaptics(sdl);
  deviceHaptic(sdl.controller, pulse.strength, pulse.milliseconds);
  sdl.hapticTarget = HapticTarget::Device;
}

static void processAudio(SDLState& sdl, game::GameHost& host) {
  // A paused scene can queue music on activation. Starting a new mixer
  // channel now would bypass the earlier device pause.
  if (host.audio().paused()) return;
  const auto mute=host.vm().profile()?host.vm().profile()->get(":muted",script::Value::booleanValue(false),host.vm().interner()):script::Value::booleanValue(false);
  const bool muted=mute.kind==script::ValueKind::Bool && mute.boolean;
#if GLYPH_HAS_SDL_MIXER
  releaseFinishedSounds(sdl);
  if(muted) Mix_Volume(-1,0);
  Mix_Volume(0, muted ? 0 : static_cast<int>(sdl.musicVolume * MIX_MAX_VOLUME));
  Mix_VolumeMusic(muted?0:static_cast<int>(sdl.musicVolume*MIX_MAX_VOLUME));
#endif
  for (const auto& command : host.audio().commands()) {
    switch (command.type) {
    case audio::AudioCommandType::PlaySound:
#if GLYPH_HAS_SDL_MIXER
      if (auto chunk = sdl.chunks.find(command.asset); chunk != sdl.chunks.end() && chunk->second) {
        const int channel=Mix_PlayChannel(-1, pitchedChunk(sdl,command.asset,chunk->second,command.pitch),0);
        if(channel>=0) Mix_Volume(channel,static_cast<int>(std::clamp((muted?0.0f:command.volume),0.0f,1.0f)*MIX_MAX_VOLUME));
        break;
      }
#endif
      [[fallthrough]];
    case audio::AudioCommandType::PlayMusic: {
#if GLYPH_HAS_SDL_MIXER
      if (command.type == audio::AudioCommandType::PlayMusic) {
        Mix_HaltChannel(0);
        sdl.musicVolume = std::clamp(command.volume, 0.0f, 1.0f);
        if (auto chunk = sdl.chunks.find(command.asset); chunk != sdl.chunks.end() && chunk->second) {
          Mix_HaltMusic();
          Mix_Volume(0, muted ? 0 : static_cast<int>(sdl.musicVolume * MIX_MAX_VOLUME));
          Mix_PlayChannel(0, chunk->second, -1);
          break;
        }
        if (auto music = sdl.music.find(command.asset); music != sdl.music.end() && music->second) {
          Mix_VolumeMusic(static_cast<int>(std::clamp((muted?0.0f:command.volume), 0.0f, 1.0f) * MIX_MAX_VOLUME));
          Mix_PlayMusic(music->second, -1);
          break;
        }
      }
#endif
      auto found = sdl.audio.find(command.asset);
      if (found != sdl.audio.end() && !sdl.focusMuted) {
        queueAudio(sdl.audioDevice, found->second, muted?0.0f:command.volume, command.pitch);
      }
      break;
    }
    case audio::AudioCommandType::StopMusic:
#if GLYPH_HAS_SDL_MIXER
      Mix_HaltMusic();
      Mix_HaltChannel(0);
#endif
      if (sdl.audioDevice) sdl.clearQueue(sdl.audioDevice);
      break;
    case audio::AudioCommandType::SetMusicVolume:
      sdl.musicVolume = std::clamp(command.volume, 0.0f, 1.0f);
#if GLYPH_HAS_SDL_MIXER
      Mix_VolumeMusic(static_cast<int>(std::clamp((muted?0.0f:command.volume), 0.0f, 1.0f) * MIX_MAX_VOLUME));
#endif
      break;
    }
  }
  host.audio().flush();
}

static void activateScene(SDLState& sdl, runtime::RuntimeShell& shell) {
  clearLoadedAssets(sdl, true);
  loadSDLAssets(sdl, shell);
  applySceneWindow(sdl, shell.host());
  for(const auto& asset:shell.host().assets().assets()) {
    if(asset.type==assets::AssetType::Music) {
      audio::AudioCommand command{}; command.type=audio::AudioCommandType::PlayMusic; command.asset=asset.name;
      command.handle=shell.host().assets().music(asset.name); command.volume=0.2f;
      shell.host().audio().enqueue(command); break;
    }
  }
}

static void setNativeAudioPaused(SDLState& sdl, bool paused) {
  if (sdl.nativeAudioPaused == paused) {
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
  sdl.nativeAudioPaused = paused;
}

void updatePause(SDLState& sdl, runtime::RuntimeShell& shell) {
  shell.setPaused(sdl.backgrounded || sdl.userPaused || sdl.activationPending);
  setNativeAudioPaused(sdl, shell.paused());
}
static void clearDeviceControls(SDLState& sdl, runtime::RuntimeShell& shell) {
  stopHaptics(sdl);
  shell.host().vm().pendingHaptic.reset();
  sdl.pngDown.reset();
  shell.host().vm().capture->png.disarm();
#ifdef __EMSCRIPTEN__
  EM_ASM({ Module.png?.clear(); });
#endif
  sdl.keys.clear(); sdl.controllerButtons.clear();
  sdl.activeFinger.reset(); sdl.steeringFinger.reset();
  sdl.touchX=sdl.touchY=sdl.controllerX=sdl.controllerY=0;
  sdl.touchJump=sdl.mouseDown=false;
}

void clearControls(SDLState& sdl, runtime::RuntimeShell& shell) {
  clearDeviceControls(sdl, shell);
  shell.input().clear();
}
static void applySuspension(SDLState& sdl, runtime::RuntimeShell& shell, bool paused) {
  sdl.backgrounded=paused;
  if(paused) {
    clearDeviceControls(sdl, shell);
    bool exporting = bool(sdl.handoff);
#ifdef __EMSCRIPTEN__
    // The browser can blur synchronously inside share(), before the next tick.
    exporting |= EM_ASM_INT({ return !!Module.png?.result; });
#endif
    if (exporting) { updatePause(sdl, shell); return; }
    if(shell.host().definition().gameHandlesPause) sdl.pendingSuspend=true;
    else sdl.userPaused=true;
  }
  updatePause(sdl,shell);
}
// Keep each reason independent. In particular, gaining focus is neither a
// restore event nor permission to resume after a system suspension.
void syncWindow(SDLState& sdl, runtime::RuntimeShell& shell, bool preview) {
  if (sdl.blurred) stopHaptics(sdl);
  shell.input().setWindowFocused(!sdl.blurred && !sdl.mobileFocusLost);
  const auto policy = shell.host().vm().unfocusedPolicy;
  const bool blocked = sdl.suspended || sdl.hidden || sdl.minimized || sdl.mobileFocusLost ||
                       (sdl.blurred && !preview && !policy.keepUpdating);
  const bool active = sdl.blurred && !blocked && policy.keepUpdating;
  const bool mute = active && policy.mute;
  if (mute != sdl.focusMuted) {
    sdl.focusMuted = mute;
    if (mute && sdl.audioDevice) sdl.clearQueue(sdl.audioDevice);
  }
  const int fps = active ? policy.fps : 0;
  if (fps != sdl.presentationFps) {
    sdl.presentationFps = fps;
    sdl.nextPresent = 0;
  }
  if (blocked != sdl.backgrounded) applySuspension(sdl, shell, blocked);
}

void setLifecyclePaused(SDLState& sdl, runtime::RuntimeShell& shell, bool paused, bool preview) {
  sdl.suspended = paused;
  syncWindow(sdl, shell, preview);
}

void mobileWindowEvent(SDLState& sdl, runtime::RuntimeShell& shell, Uint8 event) {
  // Mobile focus loss always suspends, regardless of desktop continuation policy.
  switch (event) {
  case SDL_WINDOWEVENT_FOCUS_LOST: sdl.mobileFocusLost = true; break;
  case SDL_WINDOWEVENT_FOCUS_GAINED: sdl.mobileFocusLost = false; break;
  case SDL_WINDOWEVENT_HIDDEN: sdl.hidden = true; break;
  case SDL_WINDOWEVENT_SHOWN: sdl.hidden = false; break;
  case SDL_WINDOWEVENT_MINIMIZED: sdl.minimized = true; break;
  case SDL_WINDOWEVENT_RESTORED: sdl.minimized = false; break;
  default: return;
  }
  syncWindow(sdl, shell);
}

bool presentationDue(SDLState& sdl, double now) {
  if (!sdl.presentationFps) return true;
  if (now < sdl.nextPresent) return false;
  const double period = 1.0 / sdl.presentationFps;
  sdl.nextPresent += period;
  if (sdl.nextPresent <= now) sdl.nextPresent = now + period;
  return true;
}

void requestPause(SDLState& sdl, runtime::RuntimeShell& shell, bool disconnected) {
  if(shell.host().definition().gameHandlesPause) {
    clearControls(sdl, shell);
    if(disconnected) sdl.pendingSuspend=true;
    else {
      shell.setActionDown(":pause",true);
      shell.setActionDown(":pause",false);
    }
    return;
  }
  if (sdl.userPaused) clearControls(sdl, shell);
  else clearDeviceControls(sdl, shell);
  sdl.userPaused=disconnected || !sdl.userPaused;
  updatePause(sdl,shell);
}
void deliverPendingSuspend(SDLState& sdl, runtime::RuntimeShell& shell) {
  // Deliver once on the first foreground frame, after stale input is discarded.
  if(sdl.pendingSuspend) {
    sdl.pendingSuspend=false;
    clearControls(sdl,shell);
    shell.setActionDown(":suspend",true);
    shell.setActionDown(":suspend",false);
  }
}
static void refreshControls(SDLState& sdl, runtime::RuntimeShell& shell, bool cancelled = false) {
  const auto key=[&](SDL_Keycode k){ return sdl.keys.count(k)>0; };
  const auto button=[&](Uint8 b){ return sdl.controllerButtons.count(b)>0; };
  const bool left=key(SDLK_a)||key(SDLK_LEFT)||button(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
  const bool right=key(SDLK_d)||key(SDLK_RIGHT)||button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
  const bool up=key(SDLK_w)||key(SDLK_UP)||button(SDL_CONTROLLER_BUTTON_DPAD_UP);
  const bool down=key(SDLK_s)||key(SDLK_DOWN)||button(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
  shell.setAxis(":move-x",std::clamp(float(right)-float(left)+sdl.controllerX+sdl.touchX,-1.0f,1.0f));
  shell.setAxis(":move-y",std::clamp(float(down)-float(up)+sdl.controllerY+sdl.touchY,-1.0f,1.0f));
  shell.setActionDown(":left",left); shell.setActionDown(":right",right);
  shell.setActionDown(":up",up); shell.setActionDown(":down",down);
  const bool confirm=key(SDLK_SPACE)||key(SDLK_RETURN)||button(SDL_CONTROLLER_BUTTON_A);
  shell.setActionDown(":confirm",confirm);
  const bool tap = confirm || sdl.mouseDown || sdl.touchJump || sdl.activeFinger.has_value();
  if (cancelled && !tap) shell.input().cancelAction(shell.host().vm().interner().intern(":tap"));
  else shell.setActionDown(":tap", tap);
  shell.setActionDown(":secondary",key(SDLK_x)||button(SDL_CONTROLLER_BUTTON_X));
  shell.setActionDown(":cancel",key(SDLK_BACKSPACE)||button(SDL_CONTROLLER_BUTTON_B));
}

static std::string overlayText(std::string value) {
  constexpr std::size_t maxLength = 36;
  if (value.size() > maxLength) {
    value.resize(maxLength);
  }
  for (char& c : value) {
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != ' ') {
      c = ' ';
    }
  }
  return value;
}

static std::array<std::string_view, 7> glyphFor(char c) {
  switch (c) {
  case '0':
    return {"111", "101", "101", "101", "101", "101", "111"};
  case '1':
    return {"010", "110", "010", "010", "010", "010", "111"};
  case '2':
    return {"111", "001", "001", "111", "100", "100", "111"};
  case '3':
    return {"111", "001", "001", "111", "001", "001", "111"};
  case '4':
    return {"101", "101", "101", "111", "001", "001", "001"};
  case '5':
    return {"111", "100", "100", "111", "001", "001", "111"};
  case '6':
    return {"111", "100", "100", "111", "101", "101", "111"};
  case '7':
    return {"111", "001", "001", "010", "010", "010", "010"};
  case '8':
    return {"111", "101", "101", "111", "101", "101", "111"};
  case '9':
    return {"111", "101", "101", "111", "001", "001", "111"};
  case 'A':
    return {"010", "101", "101", "111", "101", "101", "101"};
  case 'B':
    return {"110", "101", "101", "110", "101", "101", "110"};
  case 'C':
    return {"111", "100", "100", "100", "100", "100", "111"};
  case 'D':
    return {"110", "101", "101", "101", "101", "101", "110"};
  case 'E':
    return {"111", "100", "100", "111", "100", "100", "111"};
  case 'F':
    return {"111", "100", "100", "111", "100", "100", "100"};
  case 'G':
    return {"111", "100", "100", "101", "101", "101", "111"};
  case 'H':
    return {"101", "101", "101", "111", "101", "101", "101"};
  case 'I':
    return {"111", "010", "010", "010", "010", "010", "111"};
  case 'J':
    return {"001", "001", "001", "001", "001", "101", "111"};
  case 'K':
    return {"101", "101", "110", "100", "110", "101", "101"};
  case 'L':
    return {"100", "100", "100", "100", "100", "100", "111"};
  case 'M':
    return {"101", "111", "111", "101", "101", "101", "101"};
  case 'N':
    return {"101", "111", "111", "111", "101", "101", "101"};
  case 'O':
    return {"111", "101", "101", "101", "101", "101", "111"};
  case 'P':
    return {"111", "101", "101", "111", "100", "100", "100"};
  case 'Q':
    return {"111", "101", "101", "101", "111", "001", "001"};
  case 'R':
    return {"110", "101", "101", "110", "101", "101", "101"};
  case 'S':
    return {"111", "100", "100", "111", "001", "001", "111"};
  case 'T':
    return {"111", "010", "010", "010", "010", "010", "010"};
  case 'U':
    return {"101", "101", "101", "101", "101", "101", "111"};
  case 'V':
    return {"101", "101", "101", "101", "101", "101", "010"};
  case 'W':
    return {"101", "101", "101", "101", "111", "111", "101"};
  case 'X':
    return {"101", "101", "101", "010", "101", "101", "101"};
  case 'Y':
    return {"101", "101", "101", "010", "010", "010", "010"};
  case 'Z':
    return {"111", "001", "001", "010", "100", "100", "111"};
  default:
    return {"000", "000", "000", "000", "000", "000", "000"};
  }
}

static void drawText(SDL_Renderer* renderer, const Transform& transform, const render::DrawCommand& command) {
  setColor(renderer, command.color.empty() ? "#fff" : command.color, command.filter);
  const float pixel = std::max(1.0f, static_cast<float>(command.scale) / 8.0f);
  float cursor = static_cast<float>(command.x);
  for (char raw : command.text) {
    const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    if (c == ' ') {
      cursor += pixel * 4.0f;
      continue;
    }
    const auto glyph = glyphFor(c);
    for (int y = 0; y < 7; ++y) {
      for (int x = 0; x < 3; ++x) {
        if (glyph[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] == '1') {
          const SDL_FPoint p = apply(transform, cursor + x * pixel, static_cast<float>(command.y) + y * pixel);
          SDL_FRect rect{p.x, p.y, pixel, pixel};
          SDL_RenderFillRectF(renderer, &rect);
        }
      }
    }
    cursor += pixel * 4.0f;
  }
}

#if GLYPH_HAS_SDL_TTF
static TTF_Font* ttfFont(FontAsset& font, int size) {
  if (font.path.empty()) {
    return nullptr;
  }
  size = std::max(8, size);
  auto found = font.fonts.find(size);
  if (found != font.fonts.end()) {
    return found->second;
  }
  // Android assets live inside the APK, so filesystem::exists is not a valid check.
  SDL_RWops* stream = SDL_RWFromFile(font.path.c_str(), "rb");
  TTF_Font* loaded = stream ? TTF_OpenFontRW(stream, 1, size) : nullptr;
  if (!loaded) std::cerr << "warning: could not load font " << font.path << ": " << TTF_GetError() << '\n';
  font.fonts[size] = loaded;
  return loaded;
}

static bool drawTTFText(SDLState& sdl, const Transform& transform, const render::DrawCommand& command) {
  auto found = sdl.fonts.find(command.font);
  if (found == sdl.fonts.end()) {
    return false;
  }

  const Color color = filteredColor(command.color.empty() ? "#fff" : command.color, command.filter);
  const int size = static_cast<int>(std::max(8.0, command.scale));
  TTF_Font* font = ttfFont(found->second, size);
  if (!font) {
    return false;
  }
  SDL_Color sdlColor{color.r, color.g, color.b, color.a};
  SDL_Surface* surface = TTF_RenderUTF8_Blended(font, command.text.c_str(), sdlColor);
  if (!surface) {
    return false;
  }
  SDL_Texture* texture = SDL_CreateTextureFromSurface(sdl.renderer, surface);
  const SDL_FPoint p = apply(transform, static_cast<float>(command.x), static_cast<float>(command.y));
  SDL_FRect dst{p.x, p.y, static_cast<float>(surface->w), static_cast<float>(surface->h)};
  SDL_FreeSurface(surface);
  if (!texture) {
    return false;
  }
  SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
  SDL_RenderCopyF(sdl.renderer, texture, nullptr, &dst);
  SDL_DestroyTexture(texture);
  return true;
}
#endif

static void drawReloadErrorOverlay(SDL_Renderer* renderer, int width, const std::string& error) {
  if (error.empty()) {
    return;
  }

  SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(renderer, 15, 10, 16, 220);
  SDL_FRect background{8.0f, 8.0f, static_cast<float>(std::max(240, width - 16)), 58.0f};
  SDL_RenderFillRectF(renderer, &background);
  SDL_SetRenderDrawColor(renderer, 255, 85, 85, 255);
  SDL_RenderDrawRectF(renderer, &background);

  render::DrawCommand title;
  title.type = render::DrawCommandType::Text;
  title.x = 16;
  title.y = 18;
  title.scale = 16;
  title.color = "#f55";
  title.text = "RELOAD ERROR";
  drawText(renderer, Transform{}, title);

  render::DrawCommand detail;
  detail.type = render::DrawCommandType::Text;
  detail.x = 16;
  detail.y = 42;
  detail.scale = 12;
  detail.color = "#fff";
  detail.text = overlayText(error);
  drawText(renderer, Transform{}, detail);
}

static void drawCircle(SDL_Renderer* renderer, const Transform& transform, const render::DrawCommand& command) {
  setColor(renderer, command.color.empty() ? "#fff" : command.color, command.filter);
  const SDL_FPoint center = apply(transform, static_cast<float>(command.x), static_cast<float>(command.y));
  const int radius = static_cast<int>(std::abs(command.r * transform.a));
  for (int y = -radius; y <= radius; ++y) {
    for (int x = -radius; x <= radius; ++x) {
      if (x * x + y * y <= radius * radius) {
        SDL_RenderDrawPointF(renderer, center.x + static_cast<float>(x), center.y + static_cast<float>(y));
      }
    }
  }
}

static void drawLine(SDL_Renderer* renderer, const SDL_FPoint& a, const SDL_FPoint& b, float width) {
  width = std::max(1.0f, width);
  const float dx = b.x - a.x;
  const float dy = b.y - a.y;
  const float length = std::sqrt(dx * dx + dy * dy);
  if (length <= 0.0f || width <= 1.0f) {
    SDL_RenderDrawLineF(renderer, a.x, a.y, b.x, b.y);
    return;
  }

  const float nx = -dy / length;
  const float ny = dx / length;
  const int steps = static_cast<int>(std::ceil(width));
  const float start = (static_cast<float>(steps) - 1.0f) * -0.5f;
  for (int i = 0; i < steps; ++i) {
    const float offset = start + static_cast<float>(i);
    SDL_RenderDrawLineF(renderer, a.x + nx * offset, a.y + ny * offset, b.x + nx * offset,
                        b.y + ny * offset);
  }
}

static int frameIndex(const StringInterner& interner, StringId frame) {
  if (frame == 0) {
    return 0;
  }
  const auto name = interner.resolve(frame);
  if (name.size() > 2 && name[0] == ':' && name[1] == 'f') {
    int index = 0;
    for (std::size_t i = 2; i < name.size(); ++i) {
      if (!std::isdigit(static_cast<unsigned char>(name[i]))) {
        return static_cast<int>(frame % 4);
      }
      index = index * 10 + (name[i] - '0');
    }
    return index;
  }
  if (name == ":block") {
    return 0;
  }
  if (name == ":player") {
    return 1;
  }
  if (name == ":obstacle") {
    return 2;
  }
  if (name == ":target") {
    return 3;
  }
  if (name == ":marker") {
    return 4;
  }
  return static_cast<int>(frame % 4);
}

SDL_Rect fittedViewport(int width, int height, int logicalW, int logicalH, bool integerScale) {
  int sceneW = width, sceneH = height;
  if (integerScale) {
    const int scale = std::max(1, std::min(width / logicalW, height / logicalH));
    sceneW = logicalW * scale;
    sceneH = logicalH * scale;
  } else if (Sint64(width) * logicalH > Sint64(height) * logicalW) {
    sceneW = static_cast<int>(Sint64(height) * logicalW / logicalH);
  } else {
    sceneH = static_cast<int>(Sint64(width) * logicalH / logicalW);
  }
  return {(width - sceneW) / 2, (height - sceneH) / 2, sceneW, sceneH};
}

// SDL's fractional scale can lose a backing pixel along the bottom or right.
// Render into the exact fit, then restore logical input units before polling.
struct SceneViewport {
  SDL_Renderer* renderer;
  int w = 0, h = 0;
  bool adjusted = false;

  explicit SceneViewport(SDL_Renderer* target) : renderer(target) {
    SDL_RenderGetLogicalSize(renderer, &w, &h);
    int width, height;
    if (w <= 0 || h <= 0 || SDL_RenderGetIntegerScale(renderer) ||
        SDL_GetRendererOutputSize(renderer, &width, &height) != 0) return;
    const auto fit = fittedViewport(width, height, w, h, false);
    float sx, sy;
    SDL_RenderGetScale(renderer, &sx, &sy);
    if (fit.w <= 0 || fit.h <= 0 ||
        (std::lround(sx * w) == fit.w && std::lround(sy * h) == fit.h)) return;
    if (SDL_RenderSetLogicalSize(renderer, fit.w, fit.h) != 0) return;
    adjusted = true;
    // Round upward by one float step so software rasterizers do not truncate the last row.
    SDL_RenderSetScale(renderer, std::nextafter(float(fit.w) / w, INFINITY),
                       std::nextafter(float(fit.h) / h, INFINITY));
  }

  ~SceneViewport() {
    if (adjusted) SDL_RenderSetLogicalSize(renderer, w, h);
  }
};

static SDL_Texture* imageTexture(SDLState& sdl, const std::shared_ptr<script::ImageHandle>& handle) {
  auto& targets = sdl.capture;
  auto& state = *targets.owner;
  if (handle && handle == state.live) return targets.slots[state.pinned];
  auto preview = state.previews.find(handle);
  if (!handle || (handle != state.loaded && preview == state.previews.end())) {
    state.error = ":invalid-image";
    return nullptr;
  }
  if (auto found = targets.uploaded.find(handle); found != targets.uploaded.end()) return found->second;
  const auto& pixels = handle == state.loaded ? state.pixels : preview->second;
  auto* texture = SDL_CreateTexture(sdl.renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                    pixels.width, pixels.height);
  if (texture && (SDL_UpdateTexture(texture, nullptr, pixels.rgba.data(), pixels.width * 4) ||
                  SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE) ||
                  SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest))) {
    SDL_DestroyTexture(texture);
    texture = nullptr;
  }
  if (texture) targets.uploaded.emplace(handle, texture);
  else state.error = ":unavailable";
  return texture;
}

static void renderCommands(SDLState& sdl, const StringInterner& interner,
                    std::span<const render::DrawCommand> commands, const SceneViewport& viewport) {
  auto* destination = SDL_GetRenderTarget(sdl.renderer);
  std::vector<Transform> stack;
  stack.push_back(Transform{});

  auto& cache = sdl.lighting;
  int width = 0, height = 0;
  const render::DrawCommand* lighting = nullptr;
  std::vector<Light> points;
  bool useMap = false;
  bool drawn = false;
  for (const auto& source : commands) {
    using Type = render::DrawCommandType;
    if (source.type == Type::BeginLighting) {
      lighting = &source;
      points.clear();
      width = viewport.w;
      height = viewport.h;
      useMap = cache.prepare(sdl.renderer, width, height, source.pixelAligned) && !drawn;
      continue;
    }
    if (source.type == Type::EndLighting) {
      if (useMap && !cache.composite(sdl.renderer, lighting->color, points)) {
        // Replay the world with ambient tint if a target fails mid-frame.
        cache.fallback = true;
        if (SDL_SetRenderTarget(sdl.renderer, destination) < 0)
          throw script::RuntimeError(SDL_GetError());
        renderCommands(sdl, interner, commands, viewport);
        return;
      }
      if (!useMap)
        for (const auto& point : points) cache.draw(sdl.renderer, point, 1, 1, 0.35f, lighting->pixelAligned);
      drawn = true;
      lighting = nullptr;
      continue;
    }
    if (source.type == Type::PointLight || source.type == Type::Glow) {
      const auto& t = stack.back();
      const auto pos = apply(t, source.x, source.y);
      const float radius = source.r * std::hypot(t.a, t.b);
      const auto color = filteredColor(source.color, source.filter);
      Light light{pos.x, pos.y, radius, color.r, color.g, color.b, Uint8(source.intensity * 255)};
      if (source.type == Type::Glow) {
        cache.prepare(sdl.renderer, 0, 0);
        cache.draw(sdl.renderer, light, 1, 1, 1, source.pixelAligned || (lighting && lighting->pixelAligned));
        drawn = true;
      } else if (width <= 0 || (pos.x + radius > 0 && pos.x - radius < width &&
                                pos.y + radius > 0 && pos.y - radius < height)) {
        points.push_back(light);
      }
      continue;
    }
    if (source.type == Type::Clear) drawn = false;
    else if (source.type == Type::Rect || source.type == Type::Circle || source.type == Type::Line ||
             source.type == Type::DrawImage || source.type == Type::Sprite || source.type == Type::Text) drawn = true;
    std::optional<render::DrawCommand> tinted;
    if (lighting && !useMap) {
      tinted = source;
      tinted->filter = lighting->filter.after(source.filter);
    }
    const auto& command = tinted ? *tinted : source;
    Transform current = stack.back();
    switch (command.type) {
    case Type::DrawImage: {
      if (!sdl.capture.owner) break;
      auto* texture = imageTexture(sdl, command.handle);
      if (!texture) break;
      int w, h;
      auto& state = *sdl.capture.owner;
      if (SDL_QueryTexture(texture, nullptr, nullptr, &w, &h)) {
        state.error = ":unavailable";
        break;
      }
      const auto p = apply(current, float(command.x), float(command.y));
      const float scale = float(command.scale) * std::hypot(current.a, current.b);
      SDL_FRect dst{p.x, p.y, w * scale, h * scale};
      SDL_FPoint origin{};
      int status = current.b == 0 && current.a >= 0
          ? SDL_RenderCopyF(sdl.renderer, texture, nullptr, &dst)
          : SDL_RenderCopyExF(sdl.renderer, texture, nullptr, &dst,
                              std::atan2(current.b, current.a) * 180 / pi, &origin, SDL_FLIP_NONE);
      if (status) state.error = ":unavailable";
      break;
    }
    case Type::CaptureBoundary:
    case Type::BeginLighting:
    case Type::EndLighting:
    case Type::Glow:
    case Type::PointLight:
      break; // Handled before applying the ambient filter.
    case render::DrawCommandType::Clear:
      sdl.clearColor = filteredColor(command.color.empty() ? "#000" : command.color, command.filter);
      SDL_SetRenderDrawColor(sdl.renderer, sdl.clearColor.r, sdl.clearColor.g, sdl.clearColor.b, sdl.clearColor.a);
      SDL_RenderClear(sdl.renderer);
      break;
    case render::DrawCommandType::Rect: {
      setColor(sdl.renderer, command.color.empty() ? "#fff" : command.color, command.filter);
      const SDL_FPoint p = apply(current, static_cast<float>(command.x), static_cast<float>(command.y));
      SDL_FRect rect{p.x, p.y, static_cast<float>(command.w * current.a), static_cast<float>(command.h * current.d)};
      SDL_RenderFillRectF(sdl.renderer, &rect);
      break;
    }
    case render::DrawCommandType::Circle:
      drawCircle(sdl.renderer, current, command);
      break;
    case render::DrawCommandType::Line: {
      setColor(sdl.renderer, command.color.empty() ? "#fff" : command.color, command.filter);
      const SDL_FPoint a = apply(current, static_cast<float>(command.x1), static_cast<float>(command.y1));
      const SDL_FPoint b = apply(current, static_cast<float>(command.x2), static_cast<float>(command.y2));
      drawLine(sdl.renderer, a, b, static_cast<float>(command.width * std::abs(current.a)));
      break;
    }
    case render::DrawCommandType::Sprite: {
      auto found = sdl.textures.find(command.image);
      if (found != sdl.textures.end() && found->second.texture) {
        const SDL_FPoint p = apply(current, static_cast<float>(command.x), static_cast<float>(command.y));
        const float scale = static_cast<float>(command.scale);
        SDL_Rect src{0, 0, found->second.w, found->second.h};
        if (command.hasSourceRect) {
          src.x = command.sourceRect.x;
          src.y = command.sourceRect.y;
          src.w = command.sourceRect.w;
          src.h = command.sourceRect.h;
        } else if (command.frame != 0 && found->second.w >= found->second.h && found->second.h > 0) {
          const int tile = found->second.h;
          const int frames = std::max(1, found->second.w / tile);
          src.x = (frameIndex(interner, command.frame) % frames) * tile;
          src.w = tile;
          src.h = tile;
        }
        SDL_FRect dst{p.x, p.y, src.w * scale, src.h * scale};
        SDL_FPoint pivot{static_cast<float>(command.pivotX * dst.w),
                         static_cast<float>(command.pivotY * dst.h)};
        if (command.hasOrigin) {
          const float originX = static_cast<float>(command.originX * dst.w);
          const float originY = static_cast<float>(command.originY * dst.h);
          if (command.hasPivot && std::abs(command.rotation) > 0.0001) {
            const float radians = static_cast<float>(command.rotation) * pi / 180.0f;
            const float cs = std::cos(radians);
            const float sn = std::sin(radians);
            const float dx = originX - pivot.x;
            const float dy = originY - pivot.y;
            dst.x = p.x - pivot.x - (cs * dx - sn * dy);
            dst.y = p.y - pivot.y - (sn * dx + cs * dy);
          } else {
            dst.x = p.x - originX;
            dst.y = p.y - originY;
          }
        }
        SDL_RendererFlip flip = SDL_FLIP_NONE;
        if (command.flipX) {
          flip = static_cast<SDL_RendererFlip>(flip | SDL_FLIP_HORIZONTAL);
        }
        if (command.flipY) {
          flip = static_cast<SDL_RendererFlip>(flip | SDL_FLIP_VERTICAL);
        }
        auto* texture = filteredTexture(sdl.renderer, found->second, command.filter);
        SDL_RenderCopyExF(sdl.renderer, texture, &src, &dst, command.rotation, &pivot,
                          flip);
      }
      break;
    }
    case render::DrawCommandType::Text:
#if GLYPH_HAS_SDL_TTF
      if (command.font != 0 && drawTTFText(sdl, current, command)) {
        break;
      }
#endif
      drawText(sdl.renderer, current, command);
      break;
    case render::DrawCommandType::PushCamera:
      stack.push_back(multiply(current, Transform{static_cast<float>(command.zoom), 0.0f, 0.0f,
                                                  static_cast<float>(command.zoom),
                                                  static_cast<float>(-command.x * command.zoom),
                                                  static_cast<float>(-command.y * command.zoom)}));
      break;
    case render::DrawCommandType::PopCamera:
      if (stack.size() > 1) {
        stack.pop_back();
      }
      break;
    case render::DrawCommandType::PushTransform:
      stack.push_back(multiply(current, translateScaleRotate(static_cast<float>(command.x),
                                                             static_cast<float>(command.y),
                                                             static_cast<float>(command.scale),
                                                             static_cast<float>(command.rotation))));
      break;
    case render::DrawCommandType::PopTransform:
      if (stack.size() > 1) {
        stack.pop_back();
      }
      break;
    }
  }
}

void renderCommands(SDLState& sdl, const StringInterner& interner,
                    const std::vector<render::DrawCommand>& commands) {
  renderCommands(sdl, interner, commands, SceneViewport(sdl.renderer));
}

// Paint pillar/letterboxes in backing pixels after every scene draw. In
// particular, fractional Metal viewports can leave partial GPU tiles in the
// margins even after the initial render-pass clear.
void finishLetterbox(SDLState& sdl) {
  SDL_Renderer* renderer = sdl.renderer;
  int width, height, logicalW, logicalH;
  if (SDL_GetRendererOutputSize(renderer, &width, &height) != 0) return;
  SDL_RenderGetLogicalSize(renderer, &logicalW, &logicalH);
  if (!logicalW || !logicalH || Sint64(width) * logicalH == Sint64(height) * logicalW) return;

  // SDL2 and its SDL3 compatibility layer expose scaled viewports differently.
  // Compute SDL's centered fit using backing pixels; temporarily remove the
  // logical presentation so margin coordinates address the entire framebuffer.
  float sx, sy;
  SDL_RenderGetScale(renderer, &sx, &sy);
  if (sx * logicalW >= width - .001f && sy * logicalH >= height - .001f) return;
  const SDL_Rect scene = fittedViewport(width, height, logicalW, logicalH, SDL_RenderGetIntegerScale(renderer));
  SDL_RenderSetLogicalSize(renderer, 0, 0);
  SDL_SetRenderDrawColor(renderer, sdl.clearColor.r, sdl.clearColor.g, sdl.clearColor.b, 255);
  const SDL_Rect margins[] = {
    {0, 0, scene.x, height}, {scene.x + scene.w, 0, width - scene.x - scene.w, height},
    {scene.x, 0, scene.w, scene.y}, {scene.x, scene.y + scene.h, scene.w, height - scene.y - scene.h},
  };
  for (const SDL_Rect& margin : margins)
    if (margin.w > 0 && margin.h > 0) SDL_RenderFillRect(renderer, &margin);
  SDL_RenderSetLogicalSize(renderer, logicalW, logicalH);
}

// SDL owns the texture until renderer teardown. Reuse it across window resizes.
// A frame without a clear may depend on the previous backbuffer, so keep it direct.
template<class Draw>
static bool drawFrameImpl(SDLState& sdl, bool logical, bool blackBars,
               const std::vector<render::DrawCommand>& commands, Draw draw) {
  auto* renderer = sdl.renderer;
  auto paint = [&] {
    draw();
    if (blackBars) sdl.clearColor = {0, 0, 0, 255};
  };
  auto direct = [&] {
    paint();
    finishLetterbox(sdl);
    return false;
  };
  SDL_RendererInfo info{};
  if (!logical || SDL_GetRendererInfo(renderer, &info) || !(info.flags & SDL_RENDERER_SOFTWARE) ||
      !SDL_RenderTargetSupported(renderer) || SDL_GetRenderTarget(renderer)) return direct();

  int w, h, width, height;
  SDL_RenderGetLogicalSize(renderer, &w, &h);
  if (w <= 0 || h <= 0 || SDL_GetRendererOutputSize(renderer, &width, &height)) return direct();
  const auto fit = fittedViewport(width, height, w, h, SDL_RenderGetIntegerScale(renderer));
  if (fit.w <= w || fit.h <= h ||
      std::none_of(commands.begin(), commands.end(), [](const auto& cmd) {
        return cmd.type == render::DrawCommandType::Clear;
      })) return direct();

  auto& frame = sdl.softwareFrame;
  int tw, th;
  if (frame && (SDL_QueryTexture(frame, nullptr, nullptr, &tw, &th) || tw != w || th != h)) {
    SDL_DestroyTexture(frame);
    frame = nullptr;
  }
  if (!frame) {
    frame = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
    if (!frame || SDL_SetTextureBlendMode(frame, SDL_BLENDMODE_NONE) ||
        SDL_SetTextureScaleMode(frame, SDL_ScaleModeNearest)) {
      SDL_DestroyTexture(frame);
      frame = nullptr;
      return direct();
    }
  }
  if (SDL_SetRenderTarget(renderer, frame)) return direct();
  paint();
  if (SDL_SetRenderTarget(renderer, nullptr))
    throw std::runtime_error(SDL_GetError());

  // Copy in physical pixels so fractional fits cover the exact last row/column.
  // Restore SDL's logical event mapping before polling or presenting.
  if (SDL_RenderSetLogicalSize(renderer, 0, 0)) return direct();
  const auto color = sdl.clearColor;
  bool ok = true;
  if (fit.w != width || fit.h != height)
    ok = !SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, 255) && !SDL_RenderClear(renderer);
  ok = ok && !SDL_RenderCopy(renderer, frame, nullptr, &fit);
  if (SDL_RenderSetLogicalSize(renderer, w, h)) throw std::runtime_error(SDL_GetError());
  return ok || direct();
}

// Keep the in-frame lambda statically dispatched while allowing external
// callers to supply a painter without instantiating the renderer in a header.
bool drawFrame(SDLState& sdl, bool logical, bool blackBars,
               const std::vector<render::DrawCommand>& commands, const std::function<void()>& draw) {
  return drawFrameImpl(sdl, logical, blackBars, commands, std::ref(draw));
}

static Vec2 normalizedTouchToLogical(const SDLState& sdl, float x, float y) {
  // SDL's logical renderer already remaps finger events into the normalized
  // viewport before SDL_PollEvent. Applying the window transform again moves
  // off-center touches whenever the display and scene have different aspects.
  int width = 0, height = 0;
  SDL_RenderGetLogicalSize(sdl.renderer, &width, &height);
  return Vec2{x * width, y * height};
}

static void setSwipeFromPointerRelease(runtime::RuntimeShell& shell, Vec2 pos) {
  const Vec2 start = shell.input().pointerStartPosition();
  const float dx = pos.x - start.x;
  const float dy = pos.y - start.y;
  if (std::abs(dx) > 32.0f || std::abs(dy) > 32.0f) {
    if (std::abs(dx) > std::abs(dy)) {
      shell.setSwipe(dx < 0 ? input::SwipeDirection::Left : input::SwipeDirection::Right);
    } else {
      shell.setSwipe(dy < 0 ? input::SwipeDirection::Up : input::SwipeDirection::Down);
    }
  }
}

static media::Control normalizedControl(SDLState& sdl, media::Control c) {
  int w, h, width, height;
  SDL_RenderGetLogicalSize(sdl.renderer, &w, &h);
  if (!w || !h || SDL_GetRendererOutputSize(sdl.renderer, &width, &height) || !width || !height)
    return {};
  auto fit = fittedViewport(width, height, w, h, SDL_RenderGetIntegerScale(sdl.renderer));
  return {c.route, (fit.x + c.x * fit.w / w) / width, (fit.y + c.y * fit.h / h) / height,
          c.w * fit.w / w / width, c.h * fit.h / h / height};
}

static void advancePNG(SDLState& sdl, runtime::RuntimeShell& shell) {
  using namespace media;
  auto& png = shell.host().vm().capture->png;
#ifdef __EMSCRIPTEN__
  int status = EM_ASM_INT({ return Module.png?.result || 0; });
  if (status) {
    if (!sdl.handoff) sdl.handoff = png.transfer = std::make_shared<Transfer>();
    if (status != int(Result::Busy)) {
      sdl.handoff->result = Result(status);
      EM_ASM({ Module.png.result = 0; });
    }
  }
#elif defined(__ANDROID__)
  if (sdl.handoff) androidPoll(*sdl.handoff);
#endif
#ifdef GLYPH_DESKTOP_EXPORT
  if (sdl.exporter && sdl.handoff) sdl.exporter->poll();
#endif
  if (sdl.handoff && sdl.handoff->result != Result::Busy) {
#ifdef GLYPH_DESKTOP_EXPORT
    if (png.transfer == sdl.handoff && sdl.handoff->result == Result::Unsupported)
      png.routes &= ~unsigned(png.lastRoute);
#endif
    clearControls(sdl, shell);
    sdl.handoff.reset();
    sdl.ignorePNGUntil = SDL_GetTicks64() + 350;
  }
#ifdef __EMSCRIPTEN__
  if (png.routes && !sdl.handoff)
    png.routes = EM_ASM_INT({ return Module.png?.routes(Module.png.file) || 0; });
#endif
  if (png.status(png.token) != Result::Preparing) return;
  png.step();
  if (png.status(png.token) != Result::Ready) return;
#ifdef __EMSCRIPTEN__
  png.routes = EM_ASM_INT({
    const bridge = Module.png;
    if (!bridge || typeof File === 'undefined') return 0;
    bridge.file = new File([HEAPU8.subarray($0, $0 + $1)], "Image.png", {type:"image/png", lastModified:0});
    return bridge.routes(bridge.file);
  }, png.bytes.data(), png.bytes.size());
#elif defined(__MACOSX__)
  png.routes = Share | File;
#elif defined(__IPHONEOS__)
  png.routes = Share;
#elif defined(__ANDROID__)
  png.routes = androidCanShare() ? Share : None;
#elif defined(GLYPH_DESKTOP_EXPORT)
  if (!sdl.exporter) sdl.exporter = desktopExport(sdl.window);
  if (sdl.exporter) png.routes = sdl.exporter->routes();
#endif
  if (!png.routes) png.unsupported();
}

void publishPNG(SDLState& sdl, runtime::RuntimeShell& shell) {
  auto& png = shell.host().vm().capture->png;
  if (shell.paused() || sdl.blurred || sdl.backgrounded || sdl.handoff) png.disarm();
  png.visible = png.controls;
#ifdef __EMSCRIPTEN__
  EM_ASM({
    if (Module.png) {
      Module.png.controls = [];
      if (!$0) Module.png.file = null;
    }
  }, png.routes);
  for (auto c : png.visible) {
    auto r = normalizedControl(sdl, c);
    EM_ASM({ Module.png.controls.push({route:$0,x:$1,y:$2,w:$3,h:$4}); }, int(r.route), r.x,r.y,r.w,r.h);
  }
#endif
}

#ifndef __EMSCRIPTEN__
static bool pngPointer(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event) {
  bool mouse = event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP;
  bool touch = event.type == SDL_FINGERDOWN || event.type == SDL_FINGERUP;
  if (!mouse && !touch) return false;
  if (SDL_GetTicks64() < sdl.ignorePNGUntil) return true;
  if (mouse && (event.button.button != SDL_BUTTON_LEFT || event.button.which == SDL_TOUCH_MOUSEID)) return false;
  auto& png = shell.host().vm().capture->png;
  Vec2 pos = mouse ? Vec2{float(event.button.x), float(event.button.y)}
                   : normalizedTouchToLogical(sdl, event.tfinger.x, event.tfinger.y);
  auto hit = png.hit(pos.x, pos.y);
  const auto finger = mouse ? std::optional<SDL_FingerID>{} : std::optional{event.tfinger.fingerId};
  if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_FINGERDOWN) {
    if (sdl.pngDown) return true;
    if (!hit || sdl.userPaused || sdl.mouseDown || sdl.activeFinger) return false;
    sdl.pngDown = hit;
    sdl.pngToken = png.token;
    sdl.pngFinger = finger;
    return true;
  }
  if (!sdl.pngDown) return false;
  if (sdl.pngFinger != finger) return true;
  auto pressed = sdl.pngDown;
  sdl.pngDown.reset();
  if (pressed != hit || png.token != sdl.pngToken) return true;
  auto done = png.begin(*hit);
  if (!done) return true;
  sdl.handoff = done;
  clearControls(sdl, shell);
#if defined(__MACOSX__) || defined(__IPHONEOS__)
  appleExport(sdl.window, normalizedControl(sdl, *hit), png.bytes, done);
#elif defined(__ANDROID__)
  androidShare(png.bytes, *done);
#elif defined(GLYPH_DESKTOP_EXPORT)
  if (sdl.exporter) sdl.exporter->start(hit->route, png.bytes, done);
  else done->result = media::Result::Unsupported;
#else
  done->result = media::Result::Unsupported;
#endif
  return true;
}
#endif

void consumeEvent(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event, bool& running, bool runUnfocused) {
  const bool input = (event.type >= SDL_KEYDOWN && event.type <= SDL_KEYUP) ||
                     (event.type >= SDL_MOUSEMOTION && event.type <= SDL_MOUSEWHEEL) ||
                     (event.type >= SDL_CONTROLLERAXISMOTION && event.type <= SDL_CONTROLLERBUTTONUP) ||
                     (event.type >= SDL_FINGERDOWN && event.type <= SDL_FINGERMOTION);
  if (input && (sdl.blurred || sdl.backgrounded || sdl.handoff)) return;
  // Some backends deliver the activating press after FOCUS_GAINED, others
  // only deliver its release. Never turn an unmatched release into a swipe.
  if (sdl.guardFocusClick &&
      (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) &&
      event.button.which != SDL_TOUCH_MOUSEID) {
    sdl.guardFocusClick = false;
    if (event.common.timestamp - sdl.focusTime <= 100) {
      shell.input().queueActivationClick();
      return;
    }
  }
#ifndef __EMSCRIPTEN__
  if (input && pngPointer(sdl, shell, event)) return;
#endif
  if (event.type == SDL_MOUSEBUTTONUP && !sdl.mouseDown) return;
  // SDL can clamp contacts in the bars to exactly 0 or 1. Once cancelled,
  // the rest of that contact must not become a release or a swipe.
  if ((event.type == SDL_FINGERDOWN || event.type == SDL_FINGERUP || event.type == SDL_FINGERMOTION) &&
      shell.host().definition().cancelOutsideTouches &&
      !(event.tfinger.x > 0 && event.tfinger.x < 1 && event.tfinger.y > 0 && event.tfinger.y < 1)) {
    if (event.type != SDL_FINGERDOWN && sdl.activeFinger == event.tfinger.fingerId) {
      sdl.activeFinger.reset();
      sdl.touchJump = false;
      shell.input().cancelPointer();
      refreshControls(sdl, shell, true);
    }
    if (event.type != SDL_FINGERDOWN && sdl.steeringFinger == event.tfinger.fingerId) {
      sdl.steeringFinger.reset();
      sdl.touchX = sdl.touchY = 0;
      refreshControls(sdl, shell);
    }
    return;
  }
  switch (event.type) {
  case SDL_RENDER_TARGETS_RESET:
    sdl.capture.reset();
    sdl.lighting.ambient.clear();
    break;
  case SDL_RENDER_DEVICE_RESET:
    sdl.capture.reset();
    SDL_DestroyTexture(sdl.softwareFrame);
    sdl.softwareFrame = nullptr;
    SDL_DestroyTexture(sdl.lighting.radial);
    SDL_DestroyTexture(sdl.lighting.map);
    for (auto mask : sdl.lighting.masks) SDL_DestroyTexture(mask.texture);
    sdl.lighting = {};
    break;
  case SDL_QUIT:
    running = false;
    break;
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
      sdl.blurred = true;
      if (runUnfocused || shell.host().vm().unfocusedPolicy.keepUpdating) clearControls(sdl, shell);
      break;
    case SDL_WINDOWEVENT_FOCUS_GAINED:
      if (sdl.nativeFocusClicks) {
        auto& clicks = *sdl.nativeFocusClicks;
        if (!clicks.empty()) {
          if (sdl.blurred && clicks.front()) shell.input().queueActivationClick();
          clicks.pop_front();
        }
      } else if (sdl.blurred) {
        sdl.guardFocusClick = true;
        sdl.focusTime = event.common.timestamp;
      }
      sdl.blurred = false;
      break;
    case SDL_WINDOWEVENT_MINIMIZED: sdl.minimized = true; break;
    case SDL_WINDOWEVENT_RESTORED: sdl.minimized = false; break;
    case SDL_WINDOWEVENT_HIDDEN: sdl.hidden = true; break;
    case SDL_WINDOWEVENT_SHOWN: sdl.hidden = false; break;
    default: return;
    }
    syncWindow(sdl, shell, runUnfocused);
#endif
    break;
#endif
  case SDL_KEYDOWN:
  case SDL_KEYUP: {
    const bool down=event.type==SDL_KEYDOWN;
    const auto key=event.key.keysym.sym;
    if(down && event.key.repeat) break;
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(__IPHONEOS__)
    if (key == SDLK_F5 && sdl.reload) {
      // Apply once after polling, before the next simulation step, even while paused.
      if (down) sdl.reload->resetRequested = true;
      break;
    }
#endif
    if(key==SDLK_ESCAPE || key==SDLK_AC_BACK) {
      if(down) requestPause(sdl,shell);
      break;
    }
    if(sdl.userPaused && down) {
      if(key==SDLK_RETURN || key==SDLK_SPACE) { sdl.userPaused=false; updatePause(sdl,shell); }
      if(key==SDLK_BACKSPACE && shell.sceneDepth()>1) { shell.host().navigation().pop(); sdl.userPaused=false; updatePause(sdl,shell); }
      if(key==SDLK_q) running=false;
      break;
    }
    if(down) sdl.keys.insert(key); else sdl.keys.erase(key);
    refreshControls(sdl,shell);
    break;
  }
  case SDL_CONTROLLERDEVICEADDED:
    openController(sdl, event.cdevice.which);
    break;
  case SDL_CONTROLLERDEVICEREMOVED:
    if (sdl.controller && event.cdevice.which == sdl.controllerId) {
      stopHaptics(sdl);
      closeController(sdl);
      requestPause(sdl,shell,true);
      selectController(sdl);
    }
    break;
  case SDL_CONTROLLERAXISMOTION: {
    if (sdl.controllerId < 0 || event.caxis.which != sdl.controllerId) break;
    float value=event.caxis.value/32767.0f;
    value=std::abs(value)<0.18f?0.0f:std::copysign((std::abs(value)-0.18f)/0.82f,value);
    if(event.caxis.axis==SDL_CONTROLLER_AXIS_LEFTX) sdl.controllerX=value;
    if(event.caxis.axis==SDL_CONTROLLER_AXIS_LEFTY) sdl.controllerY=value;
    refreshControls(sdl,shell); break;
  }
  case SDL_CONTROLLERBUTTONDOWN:
  case SDL_CONTROLLERBUTTONUP: {
    if (sdl.controllerId < 0 || event.cbutton.which != sdl.controllerId) break;
    const bool down=event.type==SDL_CONTROLLERBUTTONDOWN;
    const auto button=event.cbutton.button;
    if(button==SDL_CONTROLLER_BUTTON_START) {
      if(down) requestPause(sdl,shell);
      break;
    }
    if(sdl.userPaused && down) {
      if(button==SDL_CONTROLLER_BUTTON_A) { sdl.userPaused=false; updatePause(sdl,shell); }
      if(button==SDL_CONTROLLER_BUTTON_B && shell.sceneDepth()>1) { shell.host().navigation().pop(); sdl.userPaused=false; updatePause(sdl,shell); }
      if(button==SDL_CONTROLLER_BUTTON_Y) running=false;
      break;
    }
    if(down) sdl.controllerButtons.insert(button); else sdl.controllerButtons.erase(button);
    refreshControls(sdl,shell); break;
  }
  case SDL_MOUSEBUTTONDOWN:
    if (event.button.which == SDL_TOUCH_MOUSEID) {
      break;
    }
    sdl.mouseDown=true; refreshControls(sdl,shell);
    shell.setPointerDown(true, Vec2{static_cast<float>(event.button.x), static_cast<float>(event.button.y)});
    break;
  case SDL_MOUSEBUTTONUP: {
    if (event.button.which == SDL_TOUCH_MOUSEID) {
      break;
    }
    sdl.mouseDown=false; refreshControls(sdl,shell);
    const Vec2 pos{static_cast<float>(event.button.x), static_cast<float>(event.button.y)};
    if(sdl.userPaused) {
      if(pos.y>=150 && pos.y<192) { sdl.userPaused=false; updatePause(sdl,shell); }
      else if(pos.y>=192 && pos.y<234 && shell.sceneDepth()>1) { shell.host().navigation().pop(); sdl.userPaused=false; updatePause(sdl,shell); }
      else if(pos.y>=234 && pos.y<276) running=false;
      shell.input().clear(); break;
    }
    shell.setPointerDown(false, pos);
    setSwipeFromPointerRelease(shell, pos);
    break;
  }
  case SDL_MOUSEMOTION:
    if (event.motion.which == SDL_TOUCH_MOUSEID) {
      break;
    }
    shell.setPointerPosition(Vec2{static_cast<float>(event.motion.x), static_cast<float>(event.motion.y)});
    break;
  case SDL_FINGERDOWN: {
    const Vec2 pos=normalizedTouchToLogical(sdl,event.tfinger.x,event.tfinger.y);
    const auto& state=shell.host().state();
    const auto phaseId=shell.host().vm().interner().intern(":phase");
    const auto playId=shell.host().vm().interner().intern(":play");
    const bool skiing=shell.host().vm().interner().resolve(shell.host().definition().id)==":alpine-rush" &&
      state.kind==script::ValueKind::Map && state.map()->contains(phaseId) &&
      state.map()->at(phaseId).kind==script::ValueKind::Keyword && state.map()->at(phaseId).id==playId;
    if(skiing && !sdl.userPaused && pos.y>90) {
      if(pos.x<320 && !sdl.steeringFinger) { sdl.steeringFinger=event.tfinger.fingerId; sdl.steeringOrigin=pos; }
      else if(!sdl.activeFinger) { sdl.activeFinger=event.tfinger.fingerId; sdl.touchJump=true; }
      refreshControls(sdl,shell); break;
    }
    if(sdl.activeFinger) break;
    sdl.activeFinger=event.tfinger.fingerId;
    shell.setPointerDown(true,pos); refreshControls(sdl,shell); break;
  }
  case SDL_FINGERUP: {
    const Vec2 pos=normalizedTouchToLogical(sdl,event.tfinger.x,event.tfinger.y);
    if(sdl.steeringFinger==event.tfinger.fingerId) {
      sdl.steeringFinger.reset(); sdl.touchX=sdl.touchY=0; refreshControls(sdl,shell); break;
    }
    if(sdl.activeFinger!=event.tfinger.fingerId) break;
    sdl.activeFinger.reset(); sdl.touchJump=false;
    if(sdl.userPaused) {
      if(pos.y>=150 && pos.y<192) { sdl.userPaused=false; updatePause(sdl,shell); }
      else if(pos.y>=192 && pos.y<234 && shell.sceneDepth()>1) { shell.host().navigation().pop(); sdl.userPaused=false; updatePause(sdl,shell); }
      else if(pos.y>=234 && pos.y<276) running=false;
      shell.input().clear(); break;
    }
    shell.setPointerDown(false,pos); setSwipeFromPointerRelease(shell,pos); refreshControls(sdl,shell); break;
  }
  case SDL_FINGERMOTION: {
    const Vec2 pos=normalizedTouchToLogical(sdl,event.tfinger.x,event.tfinger.y);
    if(sdl.steeringFinger==event.tfinger.fingerId) {
      sdl.touchX=std::clamp((pos.x-sdl.steeringOrigin.x)/50.0f,-1.0f,1.0f);
      sdl.touchY=std::clamp((pos.y-sdl.steeringOrigin.y)/65.0f,-1.0f,1.0f);
      refreshControls(sdl,shell);
    } else if(sdl.activeFinger==event.tfinger.fingerId) shell.setPointerPosition(pos);
    break;
  }
  default:
    break;
  }
}

// AppKit can run an entire resize inside SDL_PollEvent. Replay the last
// frame on the render thread without ticking the game or consuming input.
class LiveResize {
  SDLState& sdl;
  std::function<void()> redraw;
  SDL_threadID thread = SDL_ThreadID();
  int width = 0, height = 0;
  bool polling = false;

  static int SDLCALL watch(void* data, SDL_Event* event) {
    auto& self = *static_cast<LiveResize*>(data);
    if (event->type != SDL_WINDOWEVENT || event->window.event != SDL_WINDOWEVENT_EXPOSED ||
        SDL_ThreadID() != self.thread || !self.polling || self.sdl.backgrounded ||
        event->window.windowID != SDL_GetWindowID(self.sdl.window)) return 0;
    int w, h;
    if (SDL_GetRendererOutputSize(self.sdl.renderer, &w, &h) == 0 &&
        (w != self.width || h != self.height)) {
      self.polling = false;
      self.width = w;
      self.height = h;
      try { self.redraw(); }
      catch (const std::exception& e) { SDL_Log("Resize redraw failed: %s", e.what()); }
      self.polling = true;
    }
    return 0;
  }

public:
  LiveResize(SDLState& state, std::function<void()> draw) : sdl(state), redraw(std::move(draw)) {
    SDL_AddEventWatch(watch, this);
  }
  LiveResize(const LiveResize&) = delete;
  ~LiveResize() { SDL_DelEventWatch(watch, this); }

  int poll(SDL_Event* event) {
    polling = true;
    const int result = SDL_PollEvent(event);
    polling = false;
    return result;
  }

  void presented() { SDL_GetRendererOutputSize(sdl.renderer, &width, &height); }
};

static void cleanup(SDLState& sdl) {
#ifdef __MACOSX__
  if (sdl.nativeFocusClicks) SDL_DelEventWatch(recordMacFocus, &*sdl.nativeFocusClicks);
#endif
  sdl.capture.reset();
  stopHaptics(sdl);
  closeController(sdl);
  clearLoadedAssets(sdl);
  if (sdl.audioDevice != 0) {
    SDL_CloseAudioDevice(sdl.audioDevice);
  }
#if GLYPH_HAS_SDL_MIXER
  if (sdl.mixerOpen) {
    Mix_SetPostMix(nullptr, nullptr);
    Mix_CloseAudio();
  }
#endif
#if GLYPH_HAS_SDL_TTF
  TTF_Quit();
#endif
#if GLYPH_HAS_SDL_IMAGE
  IMG_Quit();
#endif
  if (sdl.renderer) {
    SDL_DestroyRenderer(sdl.renderer);
  }
#ifdef GLYPH_DESKTOP_EXPORT
  sdl.exporter.reset();
#endif
  if (sdl.window) {
    SDL_DestroyWindow(sdl.window);
  }
  SDL_Quit();
}

// Read only on a save request, before the game can release or reuse the slot.
void bindImages(SDLState& sdl, script::VM& vm, profile::ImageStore& store) {
  auto& state = *vm.capture;
  state.store = &store;
  state.read = [&sdl, &state](const std::shared_ptr<script::ImageHandle>& handle) -> profile::Pixels {
    if (!handle) return {};
    if (handle == state.loaded) return state.pixels;
    if (handle != state.live || state.pinned < 0 || sdl.capture.owner.get() != &state) return {};
    auto* texture = sdl.capture.slots[state.pinned];
    profile::Pixels image;
    if (!texture || SDL_QueryTexture(texture, nullptr, nullptr, &image.width, &image.height))
      throw std::runtime_error(SDL_GetError());
    image.rgba.resize(size_t(image.width) * image.height * 4);
    if (SDL_SetRenderTarget(sdl.renderer, texture)) throw std::runtime_error(SDL_GetError());
    int status = SDL_RenderReadPixels(sdl.renderer, nullptr, SDL_PIXELFORMAT_RGBA32,
                                      image.rgba.data(), image.width * 4);
    if (SDL_SetRenderTarget(sdl.renderer, nullptr) || status) throw std::runtime_error(SDL_GetError());
    return image;
  };
}

struct SDLSession::Impl {
  runtime::RuntimeShell shell;
  SDLAppOptions options;
  Impl(runtime::RuntimeShell value, SDLAppOptions appOptions)
      : shell(std::move(value)), options(appOptions) {
    if (options.hotReload) sdl.reload = LiveReload{options.titleSuffix};
  }

  SDLState sdl;
  std::unique_ptr<profile::ImageStore> images;
  std::string lastProfileError;
  std::optional<LiveResize> resize;
  std::vector<render::DrawCommand> commands;
  bool presented = false;
  void present();
  void drawScene();
  Uint64 last = 0;
  double frequency = 0;

  void initialize();
  bool frame();
};

SDLSession::SDLSession(runtime::RuntimeShell shell, SDLAppOptions options)
    : impl_(std::make_unique<Impl>(std::move(shell), options)) {}

SDLSession::~SDLSession() { impl_->resize.reset(); cleanup(impl_->sdl); }

void SDLSession::initialize() { impl_->initialize(); }
bool SDLSession::frame() { return impl_->frame(); }
bool SDLSession::backgrounded() const { return impl_->sdl.backgrounded; }

void SDLSession::setBackgrounded(bool paused) {
  setLifecyclePaused(impl_->sdl, impl_->shell, paused);
  impl_->last = SDL_GetPerformanceCounter();
}

void SDLSession::Impl::initialize() {
  SDL_SetMainReady();
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(__IPHONEOS__)
  SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
#endif
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER) != 0) {
    throw std::runtime_error(std::string("SDL_Init failed: ") + SDL_GetError());
  }

  selectController(sdl);
#if GLYPH_HAS_SDL_IMAGE
  const int imageFlags = IMG_INIT_PNG | IMG_INIT_JPG;
  if ((IMG_Init(imageFlags) & IMG_INIT_PNG) == 0) {
    std::cerr << "warning: SDL_image PNG initialization failed: " << IMG_GetError() << '\n';
  }
#endif
#if GLYPH_HAS_SDL_TTF
  if (TTF_Init() != 0) {
    std::cerr << "warning: SDL_ttf initialization failed; using built-in bitmap text: " << TTF_GetError()
              << '\n';
  }
#endif
#if GLYPH_HAS_SDL_MIXER
  if (Mix_OpenAudioDevice(48000, AUDIO_S16SYS, 2, options.lowLatencyAudio ? 1024 : 2048, nullptr, 0) != 0) {
    std::cerr << "warning: SDL_mixer initialization failed; using queued WAV/tone audio: " << Mix_GetError()
              << '\n';
  } else {
    sdl.mixerOpen = true;
    // Silence the output without changing channel gains or playback clocks.
    Mix_SetPostMix(filterOutput, &sdl);
    Mix_ReserveChannels(1); // Channel zero loops synthesized music.
  }
#endif

#ifdef __MACOSX__
  if (std::string_view(SDL_GetCurrentVideoDriver()) == "cocoa") {
    // Let AppKit consume the entire activating press, including a held click.
    SDL_SetHintWithPriority(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "0", SDL_HINT_OVERRIDE);
    SDL_AddEventWatch(recordMacFocus, &sdl.nativeFocusClicks.emplace());
  }
#endif
  const auto& initialHost = shell.host();
  images = std::make_unique<profile::ImageStore>(shell.profile().path(),
      std::string(shell.host().vm().interner().resolve(initialHost.definition().id)));
  sdl.window = createSceneWindow(initialHost.definition(), options);
  if (sdl.window) {
#ifdef __EMSCRIPTEN__
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
#endif
    sdl.renderer = SDL_CreateRenderer(sdl.window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!sdl.renderer) {
      sdl.renderer = SDL_CreateRenderer(sdl.window, -1, SDL_RENDERER_SOFTWARE);
#ifdef __EMSCRIPTEN__
      sdl.softwareSurface = true;
#endif
    }
  }
  if (!sdl.window || !sdl.renderer) {
    throw std::runtime_error(std::string("SDL window/renderer creation failed: ") + SDL_GetError());
  }
  applySceneWindow(sdl, initialHost);
  if (!options.titleSuffix.empty())
    SDL_SetWindowTitle(sdl.window, (initialHost.definition().title + options.titleSuffix).c_str());
  SDL_SetRenderDrawBlendMode(sdl.renderer, SDL_BLENDMODE_BLEND);

  SDL_AudioSpec desired {};
  desired.freq = 48000;
  desired.format = AUDIO_F32SYS;
  desired.channels = 2;
  desired.samples = options.lowLatencyAudio ? 1024 : 2048;
  sdl.audioSpec = desired;
#if GLYPH_HAS_SDL_MIXER
  if (!sdl.mixerOpen)
#endif
  {
    sdl.audioDevice = SDL_OpenAudioDevice(nullptr, 0, &desired, &sdl.audioSpec, 0);
  }
  if (sdl.audioDevice != 0) {
    sdl.pauseDevice(sdl.audioDevice, 0);
    sdl.nativeAudioPaused = false;
#if GLYPH_HAS_SDL_MIXER
  } else if (sdl.mixerOpen) {
    sdl.audioSpec = desired;
    sdl.nativeAudioPaused = false;
#endif
  } else {
    std::cerr << "warning: audio disabled: " << SDL_GetError() << '\n';
    sdl.audioSpec = desired;
  }

#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(__IPHONEOS__)
  // A window launched behind another application may never receive FOCUS_LOST.
  // Wait for queued launch events before applying the normal suspend policy.
  const std::string_view driver = SDL_GetCurrentVideoDriver();
  if (driver != "dummy" && driver != "offscreen" && SDL_GetKeyboardFocus() != sdl.window) {
    sdl.blurred = true;
    shell.input().setWindowFocused(false);
  }
#endif
  loadSDLAssets(sdl, shell);
  if (options.resizableWindow && !options.fullscreen)
    resize.emplace(sdl, [this] { if (!commands.empty()) present(); });
  last = SDL_GetPerformanceCounter();
  frequency = static_cast<double>(SDL_GetPerformanceFrequency());
}

void pollReload(SDLState& sdl, runtime::RuntimeShell& shell, double dt) {
  if (!sdl.reload) return;
  auto& reload = *sdl.reload;
  const bool reset = std::exchange(reload.resetRequested, false);
  reload.elapsed += dt;
  if (!reset && reload.elapsed < 0.25) return;
  reload.elapsed = 0;
  try {
    const auto result = reset ? shell.reload(game::ReloadMode::Reset) : shell.reloadIfChanged();
    if (!result) return;
    if (!result->success) throw script::RuntimeError(result->error);
    if (reset) clearDeviceControls(sdl, shell);
    else stopHaptics(sdl);
    shell.clearStatusError();
    clearLoadedAssets(sdl);
    loadSDLAssets(sdl, shell);
    SDL_SetWindowTitle(sdl.window, (shell.host().definition().title + reload.titleSuffix).c_str());
    SDL_RenderSetLogicalSize(sdl.renderer, static_cast<int>(shell.host().definition().logicalSize.x),
                             static_cast<int>(shell.host().definition().logicalSize.y));
    std::cerr << "reloaded " << shell.currentSceneFile().string() << '\n';
  } catch (const script::ScriptError& error) {
    shell.setStatusError(error.what());
    std::cerr << "reload failed: " << shell.statusError() << '\n';
  }
}

void advanceSimulation(SDLState& sdl, runtime::RuntimeShell& shell, profile::ImageStore& images,
                       const SDLAppOptions& options, double dt) {
  if (sdl.backgrounded) return;
  pollReload(sdl, shell, dt);
  const auto bindScene = [&] {
    auto& vm = shell.host().vm();
    vm.capture->supported = SDL_RenderTargetSupported(sdl.renderer);
    bindImages(sdl, vm, images);
  };
  bindScene();
  advancePNG(sdl, shell);
  deliverPendingSuspend(sdl, shell);
  if (sdl.userPaused) shell.input().clear();

  const auto drain = [&] {
    processHaptics(sdl, shell);
    processAudio(sdl, shell.host());
  };
  const auto activate = [&] {
    clearControls(sdl, shell);
    bindScene();
    try {
      activateScene(sdl, shell);
    } catch (const script::ScriptError& error) {
      // The stack already changed. Stop catch-up until resources are ready.
      if (!sdl.activationPending) std::cerr << "scene activation failed: " << error.what() << '\n';
      shell.setStatusError(error.what());
      sdl.activationPending = true;
      updatePause(sdl, shell);
      return;
    }
    if (std::exchange(sdl.activationPending, false)) {
      shell.clearStatusError();
      updatePause(sdl, shell);
    }
    syncWindow(sdl, shell, options.runUnfocused);
    if (!options.titleSuffix.empty())
      SDL_SetWindowTitle(sdl.window, (shell.host().definition().title + options.titleSuffix).c_str());
    std::cerr << "activated scene " << shell.currentScenePath() << '\n';
  };
  if (sdl.activationPending && shell.host().navigation().commands().empty()) {
    activate();
    if (sdl.activationPending) return;
  }
  // Manual navigation can replace the current host even on a zero-tick frame.
  if (!shell.host().navigation().commands().empty()) drain();
  shell.advance(std::min(dt, 0.25), {
      .afterUpdate = [&] {
        if (sdl.blurred) syncWindow(sdl, shell, options.runUnfocused);
        if (!shell.host().navigation().commands().empty()) drain();
      },
      .onSceneActivated = activate,
      .onNavigationDiagnostic = [](const std::string& message) {
        std::cerr << "navigation: " << message << '\n';
      }});
  // Keep the normal per-frame coalescing of feedback and drain initial music
  // even when a transition lands on the last fixed step.
  if (!sdl.activationPending) drain();
}

bool SDLSession::Impl::frame() {
  presented = false;
#ifdef __EMSCRIPTEN__
  const auto logical = shell.host().definition().logicalSize;
  fitWebSurface(sdl, static_cast<int>(logical.x), static_cast<int>(logical.y));
#endif
  bool running = true;
  const Uint64 now = SDL_GetPerformanceCounter();
  const double dt = static_cast<double>(now - last) / frequency;
  last = now;

  shell.beginFrame();
  SDL_Event event;
  while (resize ? resize->poll(&event) : SDL_PollEvent(&event)) {
    consumeEvent(sdl, shell, event, running, options.runUnfocused);
  }

  if (sdl.blurred && !sdl.backgrounded) syncWindow(sdl, shell, options.runUnfocused);
  if (sdl.backgrounded) {
    shell.endFrame();
    return running;
  }

  advanceSimulation(sdl, shell, *images, options, dt);
  if (sdl.activationPending || sdl.backgrounded || !presentationDue(sdl, now / static_cast<double>(frequency))) {
    shell.endFrame();
    // Skipping vsync must not turn the event loop into a busy spin.
    SDL_Delay(1);
    return running;
  }
  commands = shell.renderView();
  present();
  publishPNG(sdl, shell);
  presented = true;
  if (resize) resize->presented();
  shell.endFrame();
  return running;
}

void SDLSession::Impl::drawScene() {
  const auto& game = shell.host().definition();
  const int width = static_cast<int>(game.logicalSize.x);
  // Reload and navigation failures are already logged at their source.
  if (!game.consoleDiagnostics) drawReloadErrorOverlay(sdl.renderer, width, shell.statusError());
  if(sdl.userPaused) {
    SDL_SetRenderDrawColor(sdl.renderer,9,18,31,230);
    SDL_FRect panel{75,75,330,224}; SDL_RenderFillRectF(sdl.renderer,&panel);
    const auto label=[&](const char* value,float x,float y,int size){
      render::DrawCommand cmd{}; cmd.type=render::DrawCommandType::Text; cmd.font=shell.host().vm().interner().intern(":main");
      cmd.text=value; cmd.x=x; cmd.y=y; cmd.scale=size; cmd.color="#f3f4ef";
      renderCommands(sdl,shell.host().vm().interner(),{cmd});
    };
    label("PAUSED",170,99,24);
    label("Resume   /   A or Enter",111,159,16);
    label("Arcade   /   B or Backspace",111,201,16);
    label("Quit       /   Y or Q",111,243,16);
  }
  const auto& error = shell.profile().error();
  if (game.consoleDiagnostics || game.profileSchema) {
    if (!error.empty() && error != lastProfileError) std::cerr << "profile: " << error << '\n';
    lastProfileError = error;
  } else if (!error.empty()) {
    drawReloadErrorOverlay(sdl.renderer, width, error);
  }
}

// Render the opted-in world once. Only publish its slot after presenting the
// complete frame. A pinned slot is never reused, even during live resize.
void presentScene(SDLState& sdl, script::VM& vm, const std::vector<render::DrawCommand>& commands,
                  bool logicalSoftware, bool blackBars, const std::function<void()>& overlay) {
  using Type = render::DrawCommandType;
  auto& targets = sdl.capture;
  auto& state = *vm.capture;
  if (targets.owner && targets.owner != vm.capture) targets.reset();
  auto* renderer = sdl.renderer;
  auto boundary = std::find_if(commands.begin(), commands.end(),
                               [](const auto& c) { return c.type == Type::CaptureBoundary; });
  targets.owner = vm.capture;
  std::erase_if(targets.uploaded, [&](const auto& entry) {
    if (entry.first == state.loaded || state.previews.contains(entry.first)) return false;
    SDL_DestroyTexture(entry.second);
    return true;
  });
  const bool playback = boundary == commands.end() && !commands.empty() && commands.front().type == Type::DrawImage;
  int next = -1;
  state.supported = SDL_RenderTargetSupported(renderer);
  state.unavailable = ":no-frame";
  if (boundary == commands.end() && !playback) {
    drawFrameImpl(sdl, logicalSoftware, blackBars, commands, [&] {
      renderCommands(sdl, vm.interner(), commands);
      overlay();
    });
  } else {
    int w, h, width, height;
    SDL_RenderGetLogicalSize(renderer, &w, &h);
    if (SDL_GetRendererOutputSize(renderer, &width, &height) || width <= 0 || height <= 0) return;
    const auto fit = fittedViewport(width, height, w, h, SDL_RenderGetIntegerScale(renderer));
    auto ui = commands.end();
    if (playback) {
      sdl.clearColor = {0, 0, 0, 255};
      SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
      SDL_RenderClear(renderer);
      if (SDL_RenderSetLogicalSize(renderer, 0, 0)) throw std::runtime_error(SDL_GetError());
      ui = commands.begin();
      for (; ui != commands.end() && ui->type == Type::DrawImage; ++ui) {
        auto* texture = imageTexture(sdl, ui->handle);
        if (!texture) continue;
        if (ui->handle == state.live) sdl.clearColor = targets.margins[state.pinned];
        int tw, th;
        if (!texture || SDL_QueryTexture(texture, nullptr, nullptr, &tw, &th)) {
          state.error = ":unavailable";
          continue;
        }
        SDL_FRect dst{float(fit.x + ui->x * fit.w / w), float(fit.y + ui->y * fit.h / h),
                      float(tw * ui->scale * fit.w / w), float(th * ui->scale * fit.h / h)};
        if (SDL_RenderCopyF(renderer, texture, nullptr, &dst)) state.error = ":unavailable";
      }
      if (SDL_RenderSetLogicalSize(renderer, w, h)) throw std::runtime_error(SDL_GetError());
    } else {
      const int candidate = state.pinned == 0 ? 1 : 0;
      auto& texture = targets.slots[candidate];
      if (!texture) {
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
        if (texture && (SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE) ||
                        SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest))) {
          SDL_DestroyTexture(texture);
          texture = nullptr;
        }
      }
      if (texture && !SDL_SetRenderTarget(renderer, texture)) {
        renderCommands(sdl, vm.interner(), {commands.begin(), boundary}, SceneViewport(renderer));
        if (SDL_SetRenderTarget(renderer, nullptr)) throw std::runtime_error(SDL_GetError());
        targets.margins[candidate] = sdl.clearColor;
        if (!SDL_RenderSetLogicalSize(renderer, 0, 0)) {
          if (!SDL_RenderCopy(renderer, texture, nullptr, &fit)) next = candidate;
          if (SDL_RenderSetLogicalSize(renderer, w, h)) throw std::runtime_error(SDL_GetError());
        }
      }
      if (next < 0) {
        state.unavailable = ":unavailable";
        renderCommands(sdl, vm.interner(), commands);
      } else ui = boundary + 1;
    }
    if (ui != commands.end()) renderCommands(sdl, vm.interner(), {ui, commands.end()}, SceneViewport(renderer));
    overlay();
    if (blackBars) sdl.clearColor = {0, 0, 0, 255};
    finishLetterbox(sdl);
  }
  SDL_RenderPresent(renderer);
  state.presented = next;
}

void SDLSession::Impl::present() {
  presentScene(sdl, shell.host().vm(), commands, shell.host().definition().logicalSoftwareFrame,
               options.blackLetterbox, [&] { drawScene(); });
}

#ifndef __EMSCRIPTEN__
int runSDLAppWithShell(runtime::RuntimeShell shell, int maxFrames, const SDLAppOptions& options) {
  if(const char* overridePath=std::getenv("GLYPH_PROFILE_PATH")) {
    shell.openProfile(overridePath);
  } else if(char* pref=SDL_GetPrefPath("Glyph","Arcade")) {
    shell.openProfile(std::filesystem::path(pref)/"profile.glyphdata");
    SDL_free(pref);
  } else {
    shell.openProfile({});
  }
  return SDLSession(std::move(shell), options).run(maxFrames);
}

int SDLSession::run(int maxFrames) {
  initialize();
  int frames = 0;
  while (frame()) {
    if (backgrounded()) SDL_Delay(50);
    else if (impl_->presented && maxFrames >= 0 && ++frames >= maxFrames) break;
  }
  return 0;
}

int runSDLApp(const std::string& gameFileString, int maxFrames, const SDLAppOptions& options) {
  return runSDLAppWithShell(runtime::RuntimeShell(std::filesystem::path(gameFileString)), maxFrames, options);
}

int runSDLApp(std::shared_ptr<assets::IAssetSource> assetSource, const std::string& entryPath, int maxFrames,
              const SDLAppOptions& options) {
  return runSDLAppWithShell(runtime::RuntimeShell(std::move(assetSource), entryPath), maxFrames, options);
}

std::string bundledDemoPath() {
  std::filesystem::path base;
  if(char* value=SDL_GetBasePath()) { base=value; SDL_free(value); }
  for(const auto& path : {base/"arcade/demo.glyph", base/"../Resources/arcade/demo.glyph", std::filesystem::path("examples/arcade/demo.glyph")}) {
    if(std::filesystem::exists(path)) return path.string();
  }
  throw script::RuntimeError("Demo assets missing. Install the arcade directory beside the executable.");
}

int runSDLDesktop(const std::string& gameFile, int maxFrames) {
  SDLAppOptions options;
  options.hotReload = true;
  options.resizableWindow = true;
  return runSDLApp(gameFile, maxFrames, options);
}

#endif

} // namespace glyph::platform
