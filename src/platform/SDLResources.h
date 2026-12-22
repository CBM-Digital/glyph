#pragma once
#include "runtime/Resources.h"

#include "core/Types.h"
#include "render/ColorFilter.h"
#include <SDL.h>
#if GLYPH_HAS_SDL_TTF
#include <SDL_ttf.h>
#endif
#include <array>
#include <deque>
#include <filesystem>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace glyph::runtime { class RuntimeShell; }

namespace glyph::platform {

struct SDLState;

struct DestroyTexture {
  void operator()(SDL_Texture* texture) const { SDL_DestroyTexture(texture); }
};
using Texture = std::unique_ptr<SDL_Texture, DestroyTexture>;

struct TextureAsset {
  Texture texture;
  int w = 0, h = 0;
  std::vector<Uint32> pixels;
  Texture filtered;
  render::ColorFilter cachedFilter;
  runtime::ResourceUse base, variant;

  SDL_Texture* forFilter(SDL_Renderer* renderer, const render::ColorFilter& filter,
                         std::uint64_t frame, std::uint64_t& filteredBytes);
};

struct FontAsset {
#if GLYPH_HAS_SDL_TTF
  std::string path;
  std::map<int, std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)>> fonts;
  static constexpr std::size_t capacity = 32;
  std::deque<int> insertionOrder;
  TTF_Font* atSize(int size);
#endif
};

struct Light {
  float x, y, radius;
  Uint8 red, green, blue, alpha;
  bool operator==(const Light&) const = default;
};

struct LightingCache {
  std::uint64_t frame = 0;
  runtime::ResourceUse radialUse, mapUse;
  Texture radial;
  Texture map;
  int width = 0, height = 0;
  bool fallback = false;
  bool alignedMap = false;
  // At most eight reusable white masks. Colour, intensity and position can
  // animate without regenerating or uploading a texture.
  struct Mask { int size = 0; Texture texture; runtime::ResourceUse usage; };
  std::array<Mask, 8> masks{};
  size_t nextMask = 0;
  std::string ambient;
  std::vector<Light> lights;

  bool prepare(SDL_Renderer* renderer, int w, int h, bool aligned = false);

  SDL_Texture* pixelMask(SDL_Renderer* renderer, int size);

  bool draw(SDL_Renderer* renderer, const Light& light, float sx, float sy, float gain, bool aligned = false);

  bool composite(SDL_Renderer* renderer, const std::string& tint, const std::vector<Light>& points);
};

// Scoped to a single renderer and asset table. Position and transforms
// affect the copy only, so animated labels share their uploaded pixels.
struct TextCache {
  static constexpr std::size_t maxBytes = 4 * 1024 * 1024;
  static constexpr std::size_t maxEntries = 128;
  struct Label {
    StringId font;
    int size;
    Uint32 rgba;
    std::string text;
    Texture texture;
    int w, h;
    std::size_t bytes;
    runtime::ResourceUse usage;
  };
  std::list<Label> labels;
  std::size_t bytes = 0;
  std::uint64_t hits = 0, misses = 0, evictions = 0;
};

struct SDLResources {
  TextCache text;
  LightingCache lighting;
  Texture softwareFrame;
  runtime::ResourceUse softwareUse;
  std::unordered_map<StringId, TextureAsset> textures;
  std::unordered_map<StringId, FontAsset> fonts;

  std::uint64_t filteredBytes = 0;
  void trimFilters(std::uint64_t limit);
  void invalidateTextures();
  void resetTargets();
  void release();
};

SDL_Texture* ensureFrameTarget(Texture& target, SDL_Renderer* renderer, int width, int height,
                               runtime::ResourceUse& usage, std::uint64_t frame);
void initializeGraphicsLibraries();
void closeGraphicsLibraries();
TextureAsset textureFromPixels(SDL_Renderer* renderer, std::vector<Uint32> pixels, int width, int height);
TextureAsset loadTexture(SDL_Renderer* renderer, const std::filesystem::path& path, StringId name);
void loadSceneAssets(SDLState& sdl, runtime::RuntimeShell& shell, bool keepPlayingSounds = false);
void clearLoadedAssets(SDLState& sdl, bool keepPlayingSounds = false);

} // namespace glyph::platform
