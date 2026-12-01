#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace glyph::assets {

struct ColorMap {
  int width;
  int height;
  std::vector<std::uint8_t> rgb;

  static ColorMap decode(const std::vector<std::uint8_t>& bytes, const std::string& path);
  std::string sample(double x, double y) const;
};

} // namespace glyph::assets
