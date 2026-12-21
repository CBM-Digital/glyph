#include "runtime/AllocationProfile.h"
#include "script/Env.h"

namespace glyph::script {

Env::Env(std::shared_ptr<Env> parentEnv) : parent(std::move(parentEnv)) {}

void Env::define(StringId name, Value value) {
  runtime::StorageScope storage(runtime::Storage::Environments);
  if (!parent) {
    if (name >= bindings.size()) bindings.resize(std::size_t(name) + 1);
    if (!bindings[name]) bindings[name] = std::make_unique<Value>(std::move(value));
    else *bindings[name] = std::move(value);
    return;
  }
  // A local binding already lives in its capture frame. Store only the code
  // here and bind it on lookup, so even multiple aliases cannot own the frame.
  if (value.hasFunction_) value = value.rebind(this, nullptr);
  const auto bit = std::uint64_t{1} << (name % 64);
  if (localMask & bit) {
    for (std::size_t i = 0; i < names.size(); ++i) {
      if (names[i] == name) {
        values[i] = std::move(value);
        return;
      }
    }
  }
  localMask |= bit;
  names.push_back(name);
  values.push_back(std::move(value));
}

std::optional<Value> Env::lookup(StringId name) const {
  const auto bit = std::uint64_t{1} << (name % 64);
  auto scope = this;
  while (scope->parent) {
    if (scope->localMask & bit) {
      for (auto i = scope->names.size(); i > 0; --i) {
        if (scope->names[i - 1] != name) continue;
        const auto& value = scope->values[i - 1];
        if (value.hasUnbound_)
          return value.rebind(nullptr, std::const_pointer_cast<Env>(scope->shared_from_this()));
        return value;
      }
    }
    scope = scope->parent.get();
  }
  if (name < scope->bindings.size() && scope->bindings[name]) return *scope->bindings[name];
  return std::nullopt;
}

} // namespace glyph::script
