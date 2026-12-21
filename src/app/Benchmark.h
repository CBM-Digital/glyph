#pragma once

#include "runtime/RuntimeShell.h"
#include "runtime/Diagnostics.h"
#include "script/FunctionProfile.h"
#include <map>

namespace glyph {

struct BenchmarkFrame {
  std::string window;
  std::uint64_t startTick, audio = 0;
  runtime::FrameProfile stages;
  double elapsed = 0;
};

struct BenchmarkReport {
  bool sdl = false, counters = false, trace = false;
  runtime::AllocationStats allocations;
  runtime::ProcessMemory memory;
  runtime::Inventory inventory, vmResources;
  script::FunctionProfile functions;
  std::string backend = "headless";
  std::vector<BenchmarkFrame> frames;
  std::uint64_t setupTicks = 0, endTick = 0;
  std::uint32_t seed = 0, epoch = 0;
  Vec2 size;

  std::string json, csv;
  std::map<std::string, std::uint64_t> limits;
  std::string id, state;
  std::uint64_t audio = 0, commands = 0, ticks = 0;

  void options(int argc, char** argv);
  int publish() const;
};

class BenchmarkDisplay {
public:
  virtual ~BenchmarkDisplay() = default;
  virtual runtime::Inventory inventory() const = 0;
  virtual std::string backend() const = 0;
  virtual void audio(game::GameHost&) = 0;
  virtual void activate(runtime::RuntimeShell&) = 0;
  virtual void present(runtime::RuntimeShell&, const std::vector<render::DrawCommand>&,
                       runtime::FrameProfile&) = 0;
};

std::unique_ptr<BenchmarkDisplay> openBenchmarkDisplay(runtime::RuntimeShell&);

} // namespace glyph
