#include "script/Env.h"

namespace glyph::script {

Env::Env(std::shared_ptr<Env> parentEnv) : parent(std::move(parentEnv)) {}

void Env::define(StringId name, Value value) {
  if (!parent) {
    if (name >= bindings.size()) bindings.resize(std::size_t(name) + 1);
    if (!bindings[name]) bindings[name] = std::make_unique<Value>(std::move(value));
    else *bindings[name] = std::move(value);
    return;
  }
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

const Value* Env::find(StringId name) const {
  const auto bit = std::uint64_t{1} << (name % 64);
  auto scope = this;
  while (scope->parent) {
    if (scope->localMask & bit) {
      for (auto i = scope->names.size(); i > 0; --i) {
        if (scope->names[i - 1] == name) return &scope->values[i - 1];
      }
    }
    scope = scope->parent.get();
  }
  return name < scope->bindings.size() ? scope->bindings[name].get() : nullptr;
}

std::optional<Value> Env::lookup(StringId name) const {
  if (auto value = find(name)) return *value;
  return std::nullopt;
}

} // namespace glyph::script
