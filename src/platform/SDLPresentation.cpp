#include "render/GridLine.h"
#include "platform/SDLInternal.h"
#include "script/Error.h"
#include "runtime/Diagnostics.h"
#include <sstream>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace glyph::platform {

constexpr float pi = 3.14159265358979323846f;

static Color parseColor(const std::string& value);

bool LightingCache::draw(SDL_Renderer* renderer, const Light& light, float sx, float sy, float gain, bool aligned) {
  if (!radial) return false;
  SDL_FRect dst{(light.x - light.radius) * sx, (light.y - light.radius) * sy,
                2 * light.radius * sx, 2 * light.radius * sy};
  auto* texture = radial.get();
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
    if (SDL_SetRenderTarget(renderer, map.get()) < 0) return false;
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
  return SDL_RenderCopy(renderer, map.get(), nullptr, nullptr) == 0;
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
  case '.':
    return {"000", "000", "000", "000", "000", "000", "010"};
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
static bool drawTTFText(SDLState& sdl, const Transform& transform, const render::DrawCommand& command) {
  auto found = sdl.resources.fonts.find(command.font);
  if (found == sdl.resources.fonts.end()) {
    return false;
  }

  const Color color = filteredColor(command.color.empty() ? "#fff" : command.color, command.filter);
  const int size = static_cast<int>(std::max(8.0, command.scale));
  const Uint32 rgba = (Uint32(color.r) << 24) | (Uint32(color.g) << 16) |
                      (Uint32(color.b) << 8) | color.a;
  auto& cache = sdl.resources.text;
  auto draw = [&](SDL_Texture* texture, int w, int h) {
    const auto p = apply(transform, static_cast<float>(command.x), static_cast<float>(command.y));
    SDL_FRect dst{p.x, p.y, static_cast<float>(w), static_cast<float>(h)};
    return SDL_RenderCopyF(sdl.renderer, texture, nullptr, &dst) == 0;
  };
  for (auto it = cache.labels.begin(); it != cache.labels.end(); ++it) {
    if (it->font != command.font || it->size != size || it->rgba != rgba || it->text != command.text)
      continue;
    it->usage.access(true, sdl.nextPresentation);
    ++cache.hits;
    cache.labels.splice(cache.labels.begin(), cache.labels, it);
    return draw(it->texture.get(), it->w, it->h);
  }

  ++cache.misses;
  auto start = runtime::ResourceUse::Clock::now();
  TTF_Font* font = found->second.atSize(size);
  if (!font) return false;
  SDL_Color ink{color.r, color.g, color.b, color.a};
  SDL_Surface* surface = TTF_RenderUTF8_Blended(font, command.text.c_str(), ink);
  if (!surface) return false;
  const int w = surface->w, h = surface->h;
  runtime::ResourceUse usage;
  usage.access(false, sdl.nextPresentation);
  usage.decodeMs = runtime::ResourceUse::elapsed(start);
  start = runtime::ResourceUse::Clock::now();
  Texture texture(SDL_CreateTextureFromSurface(sdl.renderer, surface));
  usage.uploadMs = runtime::ResourceUse::elapsed(start);
  SDL_FreeSurface(surface);
  if (!texture) return false;
  SDL_SetTextureBlendMode(texture.get(), SDL_BLENDMODE_BLEND);
  if (!draw(texture.get(), w, h)) return false;

  // Budget RGBA pixels and key storage. Oversized labels draw once.
  const auto bytes = std::size_t(w) * h * 4 + command.text.size();
  if (bytes <= TextCache::maxBytes) {
    while (cache.labels.size() >= TextCache::maxEntries || cache.bytes + bytes > TextCache::maxBytes) {
      cache.bytes -= cache.labels.back().bytes;
      ++cache.evictions;
      cache.labels.pop_back();
    }
    cache.labels.push_front({command.font, size, rgba, command.text, std::move(texture), w, h, bytes, usage});
    cache.bytes += bytes;
  }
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

static void drawGridLine(SDL_Renderer* renderer, const Transform& t,
                         const render::DrawCommand& line, int w, int h) {
  render::GridLine grid;
  if (!grid.prepare(line)) return;
  if ((w <= 0 || h <= 0) && SDL_GetRendererOutputSize(renderer, &w, &h)) return;
  const double scale = std::hypot(t.a, t.b);
  if (!(scale > 0 && std::isfinite(scale))) return;
  const double size = std::max(1.0, std::floor(line.width * scale + 0.5));
  std::array<SDL_Rect, 256> spans;
  int count = 0;
  auto flush = [&] {
    if (count && SDL_RenderFillRects(renderer, spans.data(), count) < 0)
      throw script::RuntimeError(SDL_GetError());
    count = 0;
  };
  grid.visit(line.grid, [&](double x, double y) {
    double left = std::floor(t.a * x + t.c * y + t.tx + 0.5);
    double top = std::floor(t.b * x + t.d * y + t.ty + 0.5);
    double right = left + size, bottom = top + size;
    if (!(left < w && top < h && right > 0 && bottom > 0)) return;
    int px = int(std::max(0.0, left)), py = int(std::max(0.0, top));
    int pw = int(std::min(double(w), right)) - px;
    int ph = int(std::min(double(h), bottom)) - py;
    // Merge touching spans only. Overlaps must retain stamp multiplicity.
    if (count) {
      auto& prev = spans[count - 1];
      if (prev.y == py && prev.h == ph && (prev.x + prev.w == px || px + pw == prev.x)) {
        prev.x = std::min(prev.x, px);
        prev.w += pw;
        return;
      }
    }
    spans[count++] = {px, py, pw, ph};
    if (count == int(spans.size())) flush();
  });
  flush();
}

static void renderCommands(SDLState& sdl, const StringInterner& interner,
                    std::span<const render::DrawCommand> commands, const SceneViewport& viewport) {
  auto* destination = SDL_GetRenderTarget(sdl.renderer);
  auto& stack = sdl.transforms;
  stack.clear();
  stack.push_back(Transform{});

  auto& cache = sdl.resources.lighting;
  cache.frame = sdl.nextPresentation;
  int width = 0, height = 0;
  const render::DrawCommand* lighting = nullptr;
  auto& points = sdl.lightPoints;
  points.clear();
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
      sdl.presentation.clearColor = filteredColor(command.color.empty() ? "#000" : command.color, command.filter);
      SDL_SetRenderDrawColor(sdl.renderer, sdl.presentation.clearColor.r, sdl.presentation.clearColor.g, sdl.presentation.clearColor.b, sdl.presentation.clearColor.a);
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
      if (command.grid != 0) {
        drawGridLine(sdl.renderer, current, command, viewport.w, viewport.h);
        break;
      }
      const SDL_FPoint a = apply(current, static_cast<float>(command.x1), static_cast<float>(command.y1));
      const SDL_FPoint b = apply(current, static_cast<float>(command.x2), static_cast<float>(command.y2));
      drawLine(sdl.renderer, a, b, static_cast<float>(command.width * std::abs(current.a)));
      break;
    }
    case render::DrawCommandType::Sprite: {
      auto found = sdl.resources.textures.find(command.image);
      if (found != sdl.resources.textures.end()) {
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
        auto& sprite = found->second;
        auto* texture = sprite.forFilter(sdl.renderer, command.filter, sdl.nextPresentation,
                                         sdl.resources.filteredBytes);
        SDL_RenderCopyExF(sdl.renderer, texture, &src, &dst, command.rotation, &pivot, flip);
        sdl.resources.trimFilters(sdl.filterBudget);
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
  SDL_SetRenderDrawColor(renderer, sdl.presentation.clearColor.r, sdl.presentation.clearColor.g, sdl.presentation.clearColor.b, 255);
  const SDL_Rect margins[] = {
    {0, 0, scene.x, height}, {scene.x + scene.w, 0, width - scene.x - scene.w, height},
    {scene.x, 0, scene.w, scene.y}, {scene.x, scene.y + scene.h, scene.w, height - scene.y - scene.h},
  };
  for (const SDL_Rect& margin : margins)
    if (margin.w > 0 && margin.h > 0) SDL_RenderFillRect(renderer, &margin);
  SDL_RenderSetLogicalSize(renderer, logicalW, logicalH);
}

// A failed resize repaint is caught by the event watch. Restore the window
// even on that path so later frames cannot draw into a cached texture.
template<class Draw>
static bool drawInto(SDL_Renderer* renderer, SDL_Texture* target, Draw draw) {
  if (!target) return false;
  auto* previous = SDL_GetRenderTarget(renderer);
  if (SDL_SetRenderTarget(renderer, target)) return false;
  try {
    draw();
  } catch (...) {
    SDL_SetRenderTarget(renderer, previous);
    throw;
  }
  if (SDL_SetRenderTarget(renderer, previous)) throw std::runtime_error(SDL_GetError());
  return true;
}

// Reuse the logical target across physical window resizes.
// A frame without a clear may depend on the previous backbuffer, so keep it direct.
template<class Draw>
static bool drawFrameImpl(SDLState& sdl, bool logical, bool blackBars,
               const std::vector<render::DrawCommand>& commands, Draw draw) {
  auto* renderer = sdl.renderer;
  auto paint = [&] {
    draw();
    if (blackBars) sdl.presentation.clearColor = {0, 0, 0, 255};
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

  auto* frame = ensureFrameTarget(sdl.resources.softwareFrame, renderer, w, h,
                                  sdl.resources.softwareUse, sdl.nextPresentation);
  if (!drawInto(renderer, frame, paint)) return direct();

  // Copy in physical pixels so fractional fits cover the exact last row/column.
  // Restore SDL's logical event mapping before polling or presenting.
  if (SDL_RenderSetLogicalSize(renderer, 0, 0)) return direct();
  const auto color = sdl.presentation.clearColor;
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
  if (!game.consoleDiagnostics && !sdl.consoleProfiler) drawReloadErrorOverlay(sdl.renderer, width, shell.statusError());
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
  if (game.consoleDiagnostics || sdl.consoleProfiler || game.profileSchema) {
    if (!error.empty() && error != lastProfileError) std::cerr << "profile: " << error << '\n';
    lastProfileError = error;
  } else if (!error.empty()) {
    drawReloadErrorOverlay(sdl.renderer, width, error);
  }
}

// Display the last completed frame. Batch each row of bitmap glyphs so
// measuring a text-heavy game does not itself populate the label cache.
static void drawProfiler(SDL_Renderer* renderer, const runtime::FrameProfiler& profiler) {
  int w, h;
  SDL_RenderGetLogicalSize(renderer, &w, &h);
  const int scale = std::clamp(std::min(w / 212, h / 130), 1, 3);
  auto color = [&](Uint8 r, Uint8 g, Uint8 b, Uint8 a = 255) {
    SDL_SetRenderDrawColor(renderer, r, g, b, a);
  };
  SDL_BlendMode blend;
  SDL_GetRenderDrawBlendMode(renderer, &blend);
  Uint8 r, g, b, a;
  SDL_GetRenderDrawColor(renderer, &r, &g, &b, &a);
  SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
  SDL_Rect panel{4, 4, 204 * scale, 110 * scale};
  color(9, 17, 29, 238);
  SDL_RenderFillRect(renderer, &panel);

  auto row = [&](int y, const char* text) {
    SDL_Rect pixels[48 * 21];
    int count = 0;
    for (int i = 0; i < 48 && text[i]; ++i) {
      auto glyph = glyphFor(text[i]);
      for (int dy = 0; dy < 7; ++dy)
        for (int dx = 0; dx < 3; ++dx)
          if (glyph[dy][dx] == '1')
            pixels[count++] = {4 + (6 + i * 4 + dx) * scale, 4 + (y + dy) * scale, scale, scale};
    }
    SDL_RenderFillRects(renderer, pixels, count);
  };
  const auto& p = profiler.last;
  char line[128];
  const auto n = profiler.size();
  const double ms = n ? profiler.interval(n - 1) : 0;
  color(89, 234, 194);
  if (n) {
    std::snprintf(line, sizeof(line), "GLYPH   %.0F FPS   %.2F MS   P95 %.2F",
                  ms > 0 ? 1000 / ms : 0, ms, profiler.p95());
  } else std::snprintf(line, sizeof(line), "GLYPH   WAITING FOR INTERVAL");
  row(5, line);
  color(228, 236, 248);
  std::snprintf(line, sizeof(line), "UPDATE %.2F   VIEW %.2F   COMPILE %.2F", p.update, p.view, p.compile);
  row(16, line);
  std::snprintf(line, sizeof(line), "DRAW %.2F   PRESENT %.2F   COMMANDS %zu", p.draw, p.present, p.commands);
  row(26, line);
  std::snprintf(line, sizeof(line), "TICKS %zu   STEPS %zu   SLOTS %zu", p.ticks, p.steps, p.slots);
  row(36, line);
  if (p.textAvailable) {
    std::snprintf(line, sizeof(line), "TEXT %llu HIT  %llu MISS  %llu EVICT  %zu KIB",
                  static_cast<unsigned long long>(p.textHits), static_cast<unsigned long long>(p.textMisses),
                  static_cast<unsigned long long>(p.textEvictions), p.textBytes / 1024);
  }
  row(46, p.textAvailable ? line : "TEXT NA");
  std::snprintf(line, sizeof(line), "FRAME %llu   COMMAND BUFFER %zu KIB",
                static_cast<unsigned long long>(p.presentations), p.commandCapacityBytes / 1024);
  row(56, line);
  auto mib = [](auto bytes) {
    if (!bytes) return std::string("NA");
    return std::to_string(*bytes / (1024 * 1024));
  };
  const auto& memory = profiler.memory;
  std::snprintf(line, sizeof(line), "MIB   RSS %s   FOOTPRINT %s   WASM %s",
                mib(memory.rss).c_str(), mib(memory.footprint).c_str(), mib(memory.wasmCapacity).c_str());
  row(66, line);

  // The reference line marks the 60 Hz budget. Keep the newest sample at right.
  const int base = 4 + 104 * scale;
  for (std::size_t i = 0; i < n; ++i) {
    const double sample = profiler.interval(i);
    if (sample > 17.0) color(255, 142, 92);
    else color(89, 201, 188);
    const int height = std::clamp(int(std::min(sample, 40.0) * 0.6 * scale), 1, 24 * scale);
    SDL_Rect bar{4 + (126 - int(n - i)) * scale, base - height, scale, height};
    SDL_RenderFillRect(renderer, &bar);
  }
  color(164, 183, 210);
  SDL_RenderDrawLine(renderer, 4 + 6 * scale, base - 10 * scale, 4 + 126 * scale, base - 10 * scale);
  row(81, "                                60 HZ BUDGET");
  row(93, "                                F3 TO HIDE");
  SDL_SetRenderDrawColor(renderer, r, g, b, a);
  SDL_SetRenderDrawBlendMode(renderer, blend);
}

// Render the opted-in world once. Only publish its slot after presenting the
// complete frame. A pinned slot is never reused, even during live resize.
void presentScene(SDLState& sdl, script::VM& vm, const std::vector<render::DrawCommand>& commands,
                  bool logicalSoftware, bool blackBars, const std::function<void()>& overlay,
                  runtime::FrameProfiler* profiler, bool showProfiler) {
  using Clock = runtime::FrameProfile::Clock;
  const auto start = profiler ? Clock::now() : Clock::time_point{};
  const auto hits = sdl.resources.text.hits, misses = sdl.resources.text.misses;
  const auto evictions = sdl.resources.text.evictions;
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
      sdl.presentation.clearColor = {0, 0, 0, 255};
      SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
      SDL_RenderClear(renderer);
      if (SDL_RenderSetLogicalSize(renderer, 0, 0)) throw std::runtime_error(SDL_GetError());
      ui = commands.begin();
      for (; ui != commands.end() && ui->type == Type::DrawImage; ++ui) {
        auto* texture = imageTexture(sdl, ui->handle);
        if (!texture) continue;
        if (ui->handle == state.live) sdl.presentation.clearColor = targets.margins[state.pinned];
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
      auto* texture = ensureFrameTarget(targets.slots[candidate], renderer, w, h,
                                        targets.slotUse[candidate], sdl.nextPresentation);
      const bool captured = drawInto(renderer, texture, [&] {
        renderCommands(sdl, vm.interner(), {commands.begin(), boundary}, SceneViewport(renderer));
      });
      if (captured) {
        targets.margins[candidate] = sdl.presentation.clearColor;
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
    if (blackBars) sdl.presentation.clearColor = {0, 0, 0, 255};
    finishLetterbox(sdl);
  }
  if (profiler) {
    auto& p = profiler->pending;
    p.draw = runtime::FrameProfile::since(start);
#if GLYPH_HAS_SDL_TTF
    p.textAvailable = true;
#endif
    p.textHits = sdl.resources.text.hits - hits;
    p.textMisses = sdl.resources.text.misses - misses;
    p.textBytes = sdl.resources.text.bytes;
    p.textEvictions = sdl.resources.text.evictions - evictions;
    p.presentations = sdl.nextPresentation;
    if (showProfiler && !sdl.consoleProfiler && profiler->last.presentations) drawProfiler(renderer, *profiler);
  }
  const auto beforePresent = profiler ? Clock::now() : Clock::time_point{};
  SDL_RenderPresent(renderer);
  targets.trimPreviews(sdl.previewBudget);
  ++sdl.nextPresentation;
  if (profiler) {
    profiler->pending.present = runtime::FrameProfile::since(beforePresent);
    profiler->finish(Clock::now());
    if (showProfiler) profiler->memory = runtime::processMemory();
  }
  // Publish the command's value with its pixels, including resize replays.
  state.presented = next;
  state.presentedTag = next >= 0 ? boundary->captureTag : nullptr;
}

void SDLPresentation::present(SDLState& sdl, runtime::RuntimeShell& shell, bool blackBars, Uint64* viewEnd) {
  auto* profiler = sdl.profiler ? &*sdl.profiler : nullptr;
  shell.host().renderFrame(commands, profiler ? &profiler->pending : nullptr);
  if (viewEnd) *viewEnd = SDL_GetPerformanceCounter();
  draw(sdl, shell, blackBars, profiler);
}

bool SDLPresentation::redraw(SDLState& sdl, runtime::RuntimeShell& shell, bool blackBars) {
  if (commands.current().empty()) return false;
  draw(sdl, shell, blackBars, nullptr);
  return true;
}

void SDLPresentation::draw(SDLState& sdl, runtime::RuntimeShell& shell, bool blackBars,
                           runtime::FrameProfiler* profiler) {
  const auto& game = shell.host().definition();
  const bool console = sdl.consoleProfiler || game.consoleDiagnostics;
  const auto previous = sdl.nextPresentation;
  presentScene(sdl, shell.host().vm(), commands.current(), game.logicalSoftwareFrame,
               blackBars, [&] { drawOverlay(sdl, shell, lastProfileError); }, profiler, !console);
  if (profiler && console && previous != sdl.nextPresentation) {
    profiler->memory = runtime::processMemory();
    std::ostringstream line;
    runtime::writeFrame(line, *profiler, sdl.inventory(), shell.vmResources());
    std::cerr << line.str();
  }
}

int SDLCALL LiveResize::watch(void* data, SDL_Event* event) {
  auto& self = *static_cast<LiveResize*>(data);
  if (event->type != SDL_WINDOWEVENT || event->window.event != SDL_WINDOWEVENT_EXPOSED ||
      SDL_ThreadID() != self.thread || !self.polling || self.sdl.lifecycle.backgrounded ||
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

LiveResize::LiveResize(SDLState& state, std::function<void()> draw) : sdl(state), redraw(std::move(draw)) {
  SDL_AddEventWatch(watch, this);
}
LiveResize::~LiveResize() { SDL_DelEventWatch(watch, this); }

int LiveResize::poll(SDL_Event* event, int timeout) {
  polling = true;
  const int result = timeout ? SDL_WaitEventTimeout(event, timeout) : SDL_PollEvent(event);
  polling = false;
  return result;
}

void LiveResize::presented() { SDL_GetRendererOutputSize(sdl.renderer, &width, &height); }

} // namespace glyph::platform
