#pragma once

#include "core/Types.h"
#include "render/ColorFilter.h"
#include <SDL.h>
#if GLYPH_HAS_SDL_TTF
#include <SDL_ttf.h>
#endif
#include <filesystem>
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

  SDL_Texture* forFilter(SDL_Renderer* renderer, const render::ColorFilter& filter);
};

struct FontAsset {
#if GLYPH_HAS_SDL_TTF
  std::string path;
  std::map<int, std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)>> fonts;
  TTF_Font* atSize(int size);
#endif
};

struct SDLResources {
  std::unordered_map<StringId, TextureAsset> textures;
  std::unordered_map<StringId, FontAsset> fonts;

  void invalidateTextures();
  void release();
};

void initializeGraphicsLibraries();
void closeGraphicsLibraries();
TextureAsset textureFromPixels(SDL_Renderer* renderer, std::vector<Uint32> pixels, int width, int height);
TextureAsset loadTexture(SDL_Renderer* renderer, const std::filesystem::path& path, StringId name);
void loadSceneAssets(SDLState& sdl, runtime::RuntimeShell& shell, bool keepPlayingSounds = false);
void clearLoadedAssets(SDLState& sdl, bool keepPlayingSounds = false);

} // namespace glyph::platform
