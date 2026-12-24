#include "platform/SDLInternal.h"
#include "script/Error.h"

#if GLYPH_HAS_SDL_IMAGE
#include <SDL_image.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <stdexcept>
#include <fstream>
#include <iostream>
#include <utility>

namespace glyph::platform {

void initializeGraphicsLibraries() {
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
}

void closeGraphicsLibraries() {
#if GLYPH_HAS_SDL_TTF
  TTF_Quit();
#endif
#if GLYPH_HAS_SDL_IMAGE
  IMG_Quit();
#endif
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

static Texture upload(SDL_Renderer* renderer, const std::vector<Uint32>& pixels, int width, int height) {
  Texture texture(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, width, height));
  if (!texture || SDL_UpdateTexture(texture.get(), nullptr, pixels.data(), width * sizeof(Uint32)) < 0)
    throw script::RuntimeError(std::string("unable to upload sprite texture: ") + SDL_GetError());
  SDL_SetTextureBlendMode(texture.get(), SDL_BLENDMODE_BLEND);
  return texture;
}

TextureAsset textureFromPixels(SDL_Renderer* renderer, std::vector<Uint32> pixels, int width, int height) {
  auto start = runtime::ResourceUse::Clock::now();
  TextureAsset result{upload(renderer, pixels, width, height), width, height, std::move(pixels)};
  result.base.uploadMs = runtime::ResourceUse::elapsed(start);
  return result;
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

static TextureAsset decodeTexture(SDL_Renderer* renderer, const std::filesystem::path& path, StringId name) {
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

  if (std::getenv("GLYPH_SMOKE_FRAMES"))
    throw std::runtime_error("Could not decode texture: " + path.string());
  std::cerr << "warning: using fallback texture for " << path << '\n';
  return makeFallbackTexture(renderer, name);
}

TextureAsset loadTexture(SDL_Renderer* renderer, const std::filesystem::path& path, StringId name) {
  auto start = runtime::ResourceUse::Clock::now();
  auto result = decodeTexture(renderer, path, name);
  result.base.decodeMs = runtime::ResourceUse::elapsed(start) - result.base.uploadMs.value_or(0);
  return result;
}

SDL_Texture* TextureAsset::forFilter(SDL_Renderer* renderer, const render::ColorFilter& filter,
                                     std::uint64_t frame, std::uint64_t& filteredBytes) {
  base.access(bool(texture), frame);
  if (!texture) {
    auto start = runtime::ResourceUse::Clock::now();
    texture = upload(renderer, pixels, w, h);
    base.uploadMs = runtime::ResourceUse::elapsed(start);
  }
  if (filter.isTint()) {
    const auto rgb = filter.apply(255, 255, 255);
    SDL_SetTextureColorMod(texture.get(), rgb[0], rgb[1], rgb[2]);
    return texture.get();
  }
  bool hit = filtered && cachedFilter == filter;
  variant.access(hit, frame);
  if (hit) return filtered.get();
  auto start = runtime::ResourceUse::Clock::now();
  std::vector<Uint32> shifted(pixels.size());
  std::transform(pixels.begin(), pixels.end(), shifted.begin(), [&](Uint32 pixel) {
    const auto rgb = filter.apply((pixel >> 16) & 255, (pixel >> 8) & 255, pixel & 255);
    return (pixel & 0xff000000u) | (Uint32(rgb[0]) << 16) | (Uint32(rgb[1]) << 8) | rgb[2];
  });
  variant.decodeMs = runtime::ResourceUse::elapsed(start);
  start = runtime::ResourceUse::Clock::now();
  bool replacing = bool(filtered);
  filtered = upload(renderer, shifted, w, h);
  variant.uploadMs = runtime::ResourceUse::elapsed(start);
  if (replacing) ++variant.evictions;
  else filteredBytes += pixels.size() * sizeof(Uint32);
  cachedFilter = filter;
  return filtered.get();
}

#if GLYPH_HAS_SDL_TTF
TTF_Font* FontAsset::atSize(int size) {
  if (path.empty()) {
    return nullptr;
  }
  size = std::max(8, size);
  auto found = fonts.find(size);
  if (found != fonts.end()) {
    return found->second.get();
  }
  // Android assets live inside the APK, so filesystem::exists is not a valid check.
  SDL_RWops* stream = SDL_RWFromFile(path.c_str(), "rb");
  TTF_Font* loaded = stream ? TTF_OpenFontRW(stream, 1, size) : nullptr;
  if (!loaded && std::getenv("GLYPH_SMOKE_FRAMES"))
    throw std::runtime_error("Could not decode font: " + path.string());
  if (!loaded) std::cerr << "warning: could not load font " << path << ": " << TTF_GetError() << '\n';
  if (fonts.size() >= capacity) {
    fonts.erase(insertionOrder.front());
    insertionOrder.pop_front();
  }
  insertionOrder.push_back(size);
  fonts.emplace(size, std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)>(loaded, TTF_CloseFont));
  return loaded;
}

#endif

bool LightingCache::prepare(SDL_Renderer* renderer, int w, int h, bool aligned) {
  radialUse.access(bool(radial), frame);
  if (!radial) {
    auto start = runtime::ResourceUse::Clock::now();
    std::array<Uint32, 64 * 64> pixels{};
    for (int y = 0; y < 64; ++y) {
      for (int x = 0; x < 64; ++x) {
        const double t = std::max(0., 1 - std::hypot(x - 31.5, y - 31.5) / 31.5);
        pixels[y * 64 + x] = (Uint32(255 * t * t) << 24) | 0xffffff;
      }
    }
    radialUse.decodeMs = runtime::ResourceUse::elapsed(start);
    start = runtime::ResourceUse::Clock::now();
    radial.reset(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 64, 64));
    if (!radial || SDL_UpdateTexture(radial.get(), nullptr, pixels.data(), 64 * sizeof(Uint32)) < 0) {
      radial.reset();
      return false;
    }
    radialUse.uploadMs = runtime::ResourceUse::elapsed(start);
    SDL_RendererInfo info{};
    fallback = SDL_GetRendererInfo(renderer, &info) < 0 || !(info.flags & SDL_RENDERER_ACCELERATED)
               || !SDL_RenderTargetSupported(renderer);
    if (SDL_SetTextureBlendMode(radial.get(), SDL_BLENDMODE_ADD) < 0) {
      SDL_SetTextureBlendMode(radial.get(), SDL_BLENDMODE_BLEND);
      fallback = true;
    }
  }
  if (fallback || w <= 0 || h <= 0) return false;
  bool hit = map && width == w && height == h && alignedMap == aligned;
  mapUse.access(hit, frame);
  if (hit) return true;
  if (map) ++mapUse.evictions;
  alignedMap = aligned;
  width = w;
  height = h;
  ambient.clear();
  map.reset(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET,
                          aligned ? w : (w + 1) / 2, aligned ? h : (h + 1) / 2));
  if (!map || SDL_SetTextureBlendMode(map.get(), SDL_BLENDMODE_MOD) < 0 ||
      SDL_SetTextureScaleMode(map.get(), aligned ? SDL_ScaleModeNearest : SDL_ScaleModeLinear) < 0) fallback = true;
  return !fallback;
}

SDL_Texture* LightingCache::pixelMask(SDL_Renderer* renderer, int size) {
  for (auto& mask : masks) {
    if (mask.size != size) continue;
    mask.usage.access(true, frame);
    return mask.texture.get();
  }
  auto start = runtime::ResourceUse::Clock::now();
  std::vector<Uint32> pixels(size * size);
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      const double t = std::max(0., 1 - std::hypot(2.0 * x + 1 - size, 2.0 * y + 1 - size) / size);
      pixels[y * size + x] = (Uint32(255 * t * t) << 24) | 0xffffff;
    }
  }
  auto decoded = runtime::ResourceUse::elapsed(start);
  start = runtime::ResourceUse::Clock::now();
  SDL_BlendMode blend;
  auto* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, size, size);
  if (!texture || SDL_UpdateTexture(texture, nullptr, pixels.data(), size * sizeof(Uint32)) < 0 ||
      SDL_GetTextureBlendMode(radial.get(), &blend) < 0 || SDL_SetTextureBlendMode(texture, blend) < 0 ||
      SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest) < 0) {
    SDL_DestroyTexture(texture);
    return nullptr;
  }
  auto& slot = masks[nextMask++ % masks.size()];
  if (slot.texture) ++slot.usage.evictions;
  slot.size = size;
  slot.texture.reset(texture);
  slot.usage.access(false, frame);
  slot.usage.decodeMs = decoded;
  slot.usage.uploadMs = runtime::ResourceUse::elapsed(start);
  return texture;
}

// Both logical software frames and capture slots use exact-size nearest sampling.
SDL_Texture* ensureFrameTarget(Texture& target, SDL_Renderer* renderer, int width, int height,
                               runtime::ResourceUse& usage, std::uint64_t frame) {
  int w, h;
  bool hit = target && !SDL_QueryTexture(target.get(), nullptr, nullptr, &w, &h) && w == width && h == height;
  usage.access(hit, frame);
  if (hit) return target.get();
  if (target) ++usage.evictions;
  target.reset(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, width, height));
  if (target && (SDL_SetTextureBlendMode(target.get(), SDL_BLENDMODE_NONE) ||
                 SDL_SetTextureScaleMode(target.get(), SDL_ScaleModeNearest)))
    target.reset();
  return target.get();
}

void SDLResources::resetTargets() {
  text = {};
  softwareFrame.reset();
  softwareUse = {};
  lighting = {};
}

void SDLResources::trimFilters(std::uint64_t limit) {
  while (filteredBytes > limit) {
    TextureAsset* oldest = nullptr;
    for (auto& [_, sprite] : textures)
      if (sprite.filtered && (!oldest || sprite.variant.lastUse < oldest->variant.lastUse))
        oldest = &sprite;
    filteredBytes -= oldest->pixels.size() * sizeof(Uint32);
    oldest->filtered.reset();
    ++oldest->variant.evictions;
  }
}

void SDLResources::invalidateTextures() {
  filteredBytes = 0;
  resetTargets();
  // A device reset invalidates both uploads. Keep the CPU source for lazy recovery.
  for (auto& [_, asset] : textures) {
    if (asset.filtered) ++asset.variant.evictions;
    if (asset.texture) ++asset.base.evictions;
    asset.filtered.reset();
    asset.texture.reset();
  }
}

void SDLResources::release() {
  resetTargets();
  filteredBytes = 0;
  textures.clear();
  fonts.clear();
}

void clearLoadedAssets(SDLState& sdl, bool keepPlayingSounds) {
  // Resize events must never replay commands against a different asset table.
  sdl.presentation.discard();
  sdl.resources.release();
  sdl.output.clearAssets(keepPlayingSounds);
}

void loadSceneAssets(SDLState& sdl, runtime::RuntimeShell& shell, bool keepPlayingSounds) {
  clearLoadedAssets(sdl, keepPlayingSounds);
  try {
    for (const auto& asset : shell.host().assets().assets()) {
      const auto path = shell.assetPath(asset.path);
      switch (asset.type) {
      case assets::AssetType::Texture:
        sdl.resources.textures.emplace(asset.name, loadTexture(sdl.renderer, path, asset.name));
        break;
      case assets::AssetType::Font:
#if GLYPH_HAS_SDL_TTF
        sdl.resources.fonts[asset.name].path = path.string();
#endif
        break;
      case assets::AssetType::Sound:
      case assets::AssetType::Music:
        sdl.output.load(asset, path);
        break;
      default:
        break;
      }
    }
  } catch (...) {
    clearLoadedAssets(sdl, keepPlayingSounds);
    throw;
  }
}

} // namespace glyph::platform
