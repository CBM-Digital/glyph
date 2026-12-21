#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace glyph::runtime {

struct ResourceUse {
  using Clock = std::chrono::steady_clock;
  std::optional<double> decodeMs, uploadMs;
  bool cacheAvailable = true;
  std::optional<std::uint64_t> lastUse;
  std::uint64_t hits = 0, misses = 0, evictions = 0;
  void access(bool hit, std::uint64_t frame) {
    lastUse = frame;
    ++(hit ? hits : misses);
  }
  static double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
  }
};

struct Resource {
  std::string kind, id;
  int width = 0, height = 0;
  std::optional<std::uint64_t> decodedBytes, textureBytes, pcmBytes;
  std::optional<ResourceUse> usage;
};
using Inventory = std::vector<Resource>;

struct ProcessMemory {
  std::optional<std::uint64_t> rss, footprint, wasmCapacity;
};
ProcessMemory processMemory();

} // namespace glyph::runtime
