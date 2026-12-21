#pragma once

#include "render/DrawCommand.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace glyph::render {

// Guard every conversion before entering integer lattice arithmetic.
struct GridLine {
  std::int64_t x, y, dx, dy, steps;

  bool prepare(const DrawCommand& line) {
    if (!(line.grid > 0 && std::isfinite(line.grid) &&
          line.width > 0 && std::isfinite(line.width))) return false;
    auto snap = [&](double value, std::int64_t& index) {
      double q = value / line.grid;
      if (!(std::abs(q) <= 1073741824)) return false;
      index = static_cast<std::int64_t>(std::floor(q + 0.5));
      return true;
    };
    if (!snap(line.x1, x) || !snap(line.y1, y) ||
        !snap(line.x2, dx) || !snap(line.y2, dy)) return false;
    dx -= x;
    dy -= y;
    steps = std::max(std::abs(dx), std::abs(dy));
    return steps < 65536;
  }

  template<class Stamp>
  void visit(double spacing, Stamp stamp) const {
    // Divide positive magnitudes, resolving exact halves toward +infinity
    // even on descending strokes. Products fit comfortably in int64_t.
    const auto n = std::max<std::int64_t>(1, steps);
    for (std::int64_t i = 0; i <= steps; ++i) {
      auto offset = [&](std::int64_t delta) {
        return (i * delta + (delta < 0 ? -(n - 1) / 2 : n / 2)) / n;
      };
      stamp((x + offset(dx)) * spacing, (y + offset(dy)) * spacing);
    }
  }
};

} // namespace glyph::render
