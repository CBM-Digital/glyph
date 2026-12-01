#include "render/ColorFilter.h"
#include "script/Error.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace glyph::render {

ColorFilter ColorFilter::fromOptions(const std::string& tint, double hue, double contrast, double brightness) {
  if (!std::isfinite(hue) || !std::isfinite(contrast) || contrast < 0 ||
      !std::isfinite(brightness) || std::abs(brightness) > 1)
    throw script::RuntimeError("color-filter expects finite hue, nonnegative contrast and brightness in [-1,1]");
  if ((tint.size() != 4 && tint.size() != 7) || tint[0] != '#')
    throw script::RuntimeError("color-filter tint must be #rgb or #rrggbb");

  const auto digits = (tint.size() - 1) / 3;
  const double angle = std::remainder(hue, 360.0) * std::acos(-1.0) / 180;
  const double c = std::cos(angle), s = std::sin(angle);
  // Hue rotation around the luminance axis (CSS hue-rotate coefficients).
  constexpr double luma[] = {0.213, 0.715, 0.072};
  constexpr double skew[3][3] = {{-.213,-.715,.928},{.143,.140,-.283},{-.787,.715,.072}};
  ColorFilter result;
  for (int i = 0; i < 3; ++i) {
    unsigned channel = 0;
    const auto* start = tint.data() + 1 + i * digits;
    const auto parsed = std::from_chars(start, start + digits, channel, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != start + digits)
      throw script::RuntimeError("invalid color-filter tint");
    const double scale = channel / (digits == 1 ? 15.0 : 255.0);
    for (int j = 0; j < 3; ++j) {
      const double rotation = (1 - c) * luma[j] + (i == j ? c : 0) + s * skew[i][j];
      result.rows[i][j] = rotation * contrast * scale;
    }
    result.rows[i][3] = ((1 - contrast) * 127.5 + brightness * 255) * scale;
  }
  return result;
}

ColorFilter ColorFilter::after(const ColorFilter& inner) const {
  ColorFilter combined;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 4; ++j) {
      double value = j == 3 ? rows[i][3] : 0;
      for (int k = 0; k < 3; ++k) value += rows[i][k] * inner.rows[k][j];
      if (!std::isfinite(value)) throw script::RuntimeError("color-filter coefficients overflow");
      combined.rows[i][j] = value;
    }
  }
  return combined;
}

std::array<std::uint8_t, 3> ColorFilter::apply(int r, int g, int b) const {
  std::array<std::uint8_t, 3> result;
  for (int i = 0; i < 3; ++i) {
    const auto& row = rows[i];
    const double value = row[0] * r + row[1] * g + row[2] * b + row[3];
    result[i] = static_cast<std::uint8_t>(std::round(std::clamp(value, 0.0, 255.0)));
  }
  return result;
}

bool ColorFilter::isTint() const {
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 4; ++j)
      if (i == j ? rows[i][j] < 0 || rows[i][j] > 1 : rows[i][j] != 0) return false;
  return true;
}

} // namespace glyph::render
