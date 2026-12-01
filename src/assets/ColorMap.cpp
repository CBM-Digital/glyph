#include "assets/ColorMap.h"
#include "script/Error.h"

// stb_image v2.30, vendored with its license. Decode from the bundle on every platform.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_BMP
#define STBI_ONLY_PNG
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

namespace glyph::assets {

ColorMap ColorMap::decode(const std::vector<std::uint8_t>& bytes, const std::string& path) {
  ColorMap map{};
  int channels;
  if (bytes.empty() || bytes.size() > std::numeric_limits<int>::max())
    throw script::RuntimeError("invalid color map: " + path);
  std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
      stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &map.width, &map.height,
                            &channels, 3), stbi_image_free);
  if (!pixels) throw script::RuntimeError("unable to decode color map (expected PNG or BMP): " + path);
  map.rgb.assign(pixels.get(), pixels.get() + static_cast<std::size_t>(map.width) * map.height * 3);
  return map;
}

std::string ColorMap::sample(double x, double y) const {
  if (!std::isfinite(x) || !std::isfinite(y))
    throw script::RuntimeError("color/sample coordinates must be finite");
  const auto column = static_cast<std::size_t>(std::clamp(x, 0.0, double(width - 1)));
  const auto row = static_cast<std::size_t>(std::clamp(y, 0.0, double(height - 1)));
  const auto i = (row * width + column) * 3;
  char hex[8];
  std::snprintf(hex, sizeof(hex), "#%02x%02x%02x", rgb[i], rgb[i + 1], rgb[i + 2]);
  return hex;
}

} // namespace glyph::assets
