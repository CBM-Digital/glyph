#pragma once

#include <array>
#include <cstdint>

namespace glyph::runtime {

// Classify at the request site. A moved buffer keeps its original category.
enum class Storage { Temporary, Values, Environments, Program, Commands, Ignore };
inline constexpr std::array storageNames{"temporary", "values", "environments", "program", "commands"};
inline thread_local Storage storage = Storage::Temporary;

struct StorageScope {
  Storage previous = storage;
  explicit StorageScope(Storage kind) { storage = kind; }
  ~StorageScope() { storage = previous; }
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
