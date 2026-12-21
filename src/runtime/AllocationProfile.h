#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace glyph::runtime {

// Classify at the request site. A moved buffer keeps its original category.
enum class Storage { Temporary, Values, Environments, Program, Commands, Ignore };
inline constexpr std::array storageNames{"temporary", "values", "environments", "program", "commands"};
inline thread_local Storage storage = Storage::Temporary;

// Skip thread-local lookups entirely in normal playback.
inline std::atomic<bool> counting{false};
struct StorageScope {
  Storage* slot = nullptr;
  Storage previous{};
  explicit StorageScope(Storage kind) {
    if (counting.load(std::memory_order_relaxed)) {
      slot = &storage;
      previous = *slot;
      *slot = kind;
    }
  }
  ~StorageScope() { if (slot) *slot = previous; }
};

struct Bytes {
  std::uint64_t requests = 0, requested = 0, live = 0, peak = 0;
  void add(std::size_t size) {
    ++requests;
    requested += size;
    live += size;
    if (live > peak) peak = live;
  }
};

struct AllocationStats {
  Bytes total;
  std::array<Bytes, storageNames.size()> groups;
};

struct AllocationProfile : AllocationStats {
  AllocationStats snapshot() const;
  AllocationProfile();
  ~AllocationProfile();
  AllocationProfile(const AllocationProfile&) = delete;
};
inline thread_local AllocationProfile* allocations = nullptr;

} // namespace glyph::runtime
