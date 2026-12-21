#pragma once

#include "runtime/AllocationProfile.h"
#include "script/Value.h"

#include <chrono>
#include <tuple>

namespace glyph::script {

struct FunctionCost {
  std::uint64_t ns = 0, requests = 0, bytes = 0;
  void add(FunctionCost cost) {
    ns += cost.ns;
    requests += cost.requests;
    bytes += cost.bytes;
  }
  FunctionCost operator-(FunctionCost cost) const {
    return {ns - cost.ns, requests - cost.requests, bytes - cost.bytes};
  }
};

struct FunctionStats {
  std::uint64_t calls = 0;
  FunctionCost inclusive, self;
};

// The interpreter stack owns active calls. Only aggregate costs survive return.
class FunctionProfile {
public:
  using Key = std::tuple<std::string, std::string, int, int>;
  static constexpr std::size_t capacity = 512;
  std::map<Key, FunctionStats> functions;
  FunctionStats overflow;
  static inline std::atomic<unsigned> sessions{0};
  static inline thread_local FunctionProfile* active = nullptr;

  class Call {
    FunctionProfile& profile;
    Call* parent;
    FunctionStats& stats;
    FunctionCost start, children;

    static FunctionCost now() {
      using namespace std::chrono;
      auto ns = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
      auto* counter = runtime::allocations;
      return {std::uint64_t(ns), counter ? counter->total.requests : 0, counter ? counter->total.requested : 0};
    }

  public:
    Call(FunctionProfile& owner, const Value& value, const StringInterner& names)
        : profile(owner), parent(owner.current), stats(owner.lookup(value, names)), start(now()) {
      profile.current = this;
    }
    ~Call() {
      auto elapsed = now() - start;
      ++stats.calls;
      stats.inclusive.add(elapsed);
      stats.self.add(elapsed - children);
      if (parent) parent->children.add(elapsed);
      profile.current = parent;
    }
  };

  struct Session {
    FunctionProfile* previous = active;
    explicit Session(FunctionProfile& profile) {
      ++sessions;
      active = &profile;
    }
    Session(const Session&) = delete;
    ~Session() {
      active = previous;
      --sessions;
    }
  };

private:
  Call* current = nullptr;
  FunctionStats& lookup(const Value& value, const StringInterner& names) {
    runtime::StorageScope ignore(runtime::Storage::Ignore);
    auto* code = value.function() ? value.function()->code.get() : nullptr;
    auto id = code ? code->name : value.native()->name;
    auto name = id ? names.resolve(id) : std::string_view("<fn>");
    std::string_view file = code ? "<input>" : "<native>";
    if (code && code->span.file) file = *code->span.file;
    if (file.size() > 1024 || name.size() > 256) return overflow;
    Key key{name, file, code ? code->span.line : 0, code ? code->span.column : 0};
    if (functions.size() == capacity) {
      auto found = functions.find(key);
      return found == functions.end() ? overflow : found->second;
    }
    return functions[std::move(key)];
  }
};
} // namespace glyph::script
