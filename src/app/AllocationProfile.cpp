// Desktop only. Keep the independent ordinary-new benchmark separate.
#include "runtime/AllocationProfile.h"

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <new>
#include <stdexcept>

namespace {
using namespace glyph::runtime;
// No allocation headers on unprofiled objects. Only live requests need
// metadata. Deletion can run on a different thread from the requesting VM.
struct Record {
  void* ptr;
  std::size_t size;
  Storage group;
  Record* next;
};
struct Registry {
  AllocationProfile* owner;
  Record* buckets[16384]{};
  Record*& bucket(void* ptr) {
    return buckets[(reinterpret_cast<std::uintptr_t>(ptr) >> 4) % std::size(buckets)];
  }
};
std::atomic<Registry*> active{};
std::mutex guard;

void release(void* ptr) noexcept {
  if (active.load()) {
    std::lock_guard lock(guard);
    if (auto* registry = active.load()) {
      auto** link = &registry->bucket(ptr);
      while (auto* item = *link) {
        if (item->ptr == ptr) {
          *link = item->next;
          registry->owner->total.live -= item->size;
          registry->owner->groups[std::size_t(item->group)].live -= item->size;
          std::free(item);
          break;
        }
        link = &item->next;
      }
    }
  }
  std::free(ptr);
}
} // namespace

namespace glyph::runtime {
AllocationProfile::AllocationProfile() {
  auto* registry = new Registry{this};
  Registry* empty = nullptr;
  if (!active.compare_exchange_strong(empty, registry)) {
    delete registry;
    throw std::logic_error("allocation profiling already active");
  }
  allocations = this;
  counting = true;
}

AllocationStats AllocationProfile::snapshot() const {
  std::lock_guard lock(guard);
  return *this;
}

AllocationProfile::~AllocationProfile() {
  counting = false;
  allocations = nullptr;
  Registry* registry;
  {
    std::lock_guard lock(guard);
    registry = active.exchange(nullptr);
  }
  for (auto* item : registry->buckets) {
    while (item) {
      auto* next = item->next;
      std::free(item);
      item = next;
    }
  }
  delete registry;
}
} // namespace glyph::runtime

void* operator new(std::size_t size) {
  void* ptr;
  while (!(ptr = std::malloc(size ? size : 1))) {
    auto handler = std::get_new_handler();
    if (!handler) throw std::bad_alloc();
    handler();
  }
  if (active.load() && allocations && storage != Storage::Ignore) {
    auto* entry = static_cast<Record*>(std::malloc(sizeof(Record)));
    if (!entry) {
      std::free(ptr);
      throw std::bad_alloc();
    }
    std::lock_guard lock(guard);
    auto& head = active.load()->bucket(ptr);
    *entry = {ptr, size, storage, head};
    head = entry;
    allocations->total.add(size);
    allocations->groups[std::size_t(storage)].add(size);
  }
  return ptr;
}

void operator delete(void* ptr) noexcept { release(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { release(ptr); }
