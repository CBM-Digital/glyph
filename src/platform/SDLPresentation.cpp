#include "platform/SDLInternal.h"
#include "script/Error.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

namespace glyph::platform {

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

static void drawOverlay(SDLState& sdl, runtime::RuntimeShell& shell, std::string& lastProfileError) {
  const auto& game = shell.host().definition();
  const int width = static_cast<int>(game.logicalSize.x);
  // Reload and navigation failures are already logged at their source.
  if (!game.consoleDiagnostics) drawReloadErrorOverlay(sdl.renderer, width, shell.statusError());
  if(sdl.lifecycle.userPaused) {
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
  targets.activate(vm.capture);
  auto* renderer = sdl.renderer;
  auto boundary = std::find_if(commands.begin(), commands.end(),
                               [](const auto& c) { return c.type == Type::CaptureBoundary; });
  targets.releaseUnusedImages();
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

void SDLPresentation::present(SDLState& sdl, runtime::RuntimeShell& shell, bool blackBars) {
  presentScene(sdl, shell.host().vm(), commands, shell.host().definition().logicalSoftwareFrame,
               blackBars, [&] { drawOverlay(sdl, shell, lastProfileError); });
}

} // namespace glyph::platform
