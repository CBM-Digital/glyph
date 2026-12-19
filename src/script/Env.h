#pragma once

#include "core/Types.h"
#include "script/Value.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace glyph::script {

struct Env : std::enable_shared_from_this<Env> {
  explicit Env(std::shared_ptr<Env> parent = nullptr);

  void define(StringId name, Value value);
  const Value* find(StringId name) const;
  std::optional<Value> lookup(StringId name) const;

  // Local scopes are usually just a handful of bindings. Keep the keys
  // together so a miss doesn't touch the (much larger) values.
  // A set bit is only a hint. Collisions still compare full IDs.
  std::uint64_t localMask = 0;
  std::vector<StringId> names;
  std::vector<Value> values;
  std::shared_ptr<Env> parent;
  // Global symbol IDs are dense. Indirection keeps references stable on growth.
  std::vector<std::unique_ptr<Value>> bindings;
};

} // namespace glyph::script
