#include "platform/SDLInternal.h"
#include "script/Error.h"

#if GLYPH_HAS_SDL_IMAGE
#include <SDL_image.h>
#endif
#include <algorithm>
#include <cstring>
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
  return TextureAsset{upload(renderer, pixels, width, height), width, height, std::move(pixels)};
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

SDL_Texture* TextureAsset::forFilter(SDL_Renderer* renderer, const render::ColorFilter& filter) {
  if (!texture) texture = upload(renderer, pixels, w, h);
  if (filter.isTint()) {
    const auto rgb = filter.apply(255, 255, 255);
    SDL_SetTextureColorMod(texture.get(), rgb[0], rgb[1], rgb[2]);
    return texture.get();
  }
  if (filtered && cachedFilter == filter) return filtered.get();
  std::vector<Uint32> shifted(pixels.size());
  std::transform(pixels.begin(), pixels.end(), shifted.begin(), [&](Uint32 pixel) {
    const auto rgb = filter.apply((pixel >> 16) & 255, (pixel >> 8) & 255, pixel & 255);
    return (pixel & 0xff000000u) | (Uint32(rgb[0]) << 16) | (Uint32(rgb[1]) << 8) | rgb[2];
  });
  filtered = upload(renderer, shifted, w, h);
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
  if (!loaded) std::cerr << "warning: could not load font " << path << ": " << TTF_GetError() << '\n';
  fonts.emplace(size, std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)>(loaded, TTF_CloseFont));
  return loaded;
}

#endif

void SDLResources::invalidateTextures() {
  // A device reset invalidates both uploads. Keep the CPU source for lazy recovery.
  for (auto& [_, asset] : textures) {
    asset.filtered.reset();
    asset.texture.reset();
  }
}

void SDLResources::release() {
  textures.clear();
  fonts.clear();
}

void clearLoadedAssets(SDLState& sdl, bool keepPlayingSounds) {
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
