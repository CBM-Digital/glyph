#include "script/Env.h"

namespace glyph::script {

Env::Env(std::shared_ptr<Env> parentEnv) : parent(std::move(parentEnv)) {}

void Env::define(StringId name, Value value) {
  if (!parent) {
    bindings[name] = std::move(value);
    return;
  }
  names.push_back(name);
  values.push_back(std::move(value));
}

const Value* Env::find(StringId name) const {
  auto scope = this;
  while (scope->parent) {
    for (auto i = scope->names.size(); i > 0; --i) {
      if (scope->names[i - 1] == name) return &scope->values[i - 1];
    }
    scope = scope->parent.get();
  }
  auto found = scope->bindings.find(name);
  return found == scope->bindings.end() ? nullptr : &found->second;
}

std::optional<Value> Env::lookup(StringId name) const {
  if (auto value = find(name)) return *value;
  return std::nullopt;
}

} // namespace glyph::script
