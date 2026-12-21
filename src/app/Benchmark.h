#pragma once

#include "runtime/RuntimeShell.h"

namespace glyph {

struct BenchmarkFrame {
  std::string window;
  std::uint64_t startTick, audio = 0;
  runtime::FrameProfile stages;
  double elapsed = 0;
};

class BenchmarkDisplay {
public:
  virtual ~BenchmarkDisplay() = default;
  virtual std::string backend() const = 0;
  virtual void activate(runtime::RuntimeShell&) = 0;
  virtual void present(runtime::RuntimeShell&, const std::vector<render::DrawCommand>&,
                       runtime::FrameProfile&) = 0;
};

std::unique_ptr<BenchmarkDisplay> openBenchmarkDisplay(runtime::RuntimeShell&);

} // namespace glyph
