#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace glyph::render {

// Affine transform on RGB channels in [0,255]. Alpha is always preserved.
struct ColorFilter {
  std::array<std::array<double, 4>, 3> rows {{{1,0,0,0}, {0,1,0,0}, {0,0,1,0}}};
  bool operator==(const ColorFilter&) const = default;
  static ColorFilter fromOptions(const std::string& tint, double hue, double contrast, double brightness);
  ColorFilter after(const ColorFilter& inner) const;
  std::array<std::uint8_t, 3> apply(int r, int g, int b) const;
  bool isTint() const;
};

} // namespace glyph::render
