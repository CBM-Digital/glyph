#pragma once

#include "runtime/Resources.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace glyph::runtime {

// All times are elapsed milliseconds. Present can include waiting for vsync.
struct FrameProfile {
  using Clock = std::chrono::steady_clock;
  static double since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
  }

  double update = 0, view = 0, compile = 0, draw = 0, present = 0;
  std::size_t ticks = 0, steps = 0, slots = 0, commands = 0;
  bool commandReuse = false;
  bool textAvailable = false;
  std::uint64_t textHits = 0, textMisses = 0, textEvictions = 0;
  std::uint64_t presentations = 0, requests = 0, requestedBytes = 0, liveBytes = 0;
  double intervalMs = 0;
  std::size_t textBytes = 0, commandCapacityBytes = 0;
};

class FrameProfiler {
public:
  static constexpr std::size_t capacity = 120;
  FrameProfile pending, last;
  ProcessMemory memory;
  std::size_t size() const { return count_; }
  double interval(std::size_t i) const {
    return history_[(cursor_ + capacity - count_ + i) % capacity];
  }
  double p95() const {
    if (!count_) return 0;
    auto copy = history_;
    auto rank = copy.begin() + (95 * count_ - 1) / 100;
    std::nth_element(copy.begin(), rank, copy.begin() + count_);
    return *rank;
  }

  void finish(FrameProfile::Clock::time_point now) {
    if (started_) {
      history_[cursor_] = std::chrono::duration<double, std::milli>(now - previous_).count();
      pending.intervalMs = history_[cursor_];
      cursor_ = (cursor_ + 1) % capacity;
      count_ = std::min(capacity, count_ + 1);
    }
    started_ = true;
    previous_ = now;
    last = pending;
    pending = {};
  }

private:
  std::array<double, capacity> history_{};
  std::size_t cursor_ = 0, count_ = 0;
  bool started_ = false;
  FrameProfile::Clock::time_point previous_{};
};

} // namespace glyph::runtime
