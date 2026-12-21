#include "runtime/AllocationProfile.h"
#include "script/Value.h"

#include "script/Error.h"

#include <unordered_map>
#include <array>
#include <span>
#include <cmath>
#include <mutex>
#include <sstream>

namespace glyph::script {

Value Value::imageValue(std::shared_ptr<ImageHandle> image) {
  Value out;
  out.kind = ValueKind::Image;
  out.object_ = std::move(image);
  return out;
}

Value Value::nil() { return {}; }

Value Value::booleanValue(bool value) {
  Value out;
  out.kind = ValueKind::Bool;
  out.boolean = value;
  return out;
}

Value Value::numberValue(double value) {
  Value out;
  out.kind = ValueKind::Number;
  out.number = value;
  return out;
}

Value Value::stringValue(std::string value) {
  Value out;
  out.kind = ValueKind::String;
  out.text = std::move(value);
  return out;
}

Value Value::keywordValue(StringId id) {
  Value out;
  out.kind = ValueKind::Keyword;
  out.id = id;
  return out;
}

Value Value::vectorValue(std::vector<Value> values) {
  runtime::StorageScope storage(runtime::Storage::Values);
  Value out;
  out.kind = ValueKind::Vector;
  for (const auto& item : values) {
    out.hasFunction_ |= item.hasFunction_;
    out.hasUnbound_ |= item.hasUnbound_;
  }
  out.object_ = std::make_shared<std::vector<Value>>(std::move(values));
  return out;
}

Value Value::mapValue(std::map<StringId, Value> values) {
  runtime::StorageScope storage(runtime::Storage::Values);
  Value out;
  out.kind = ValueKind::Map;
  for (const auto& [key, item] : values) {
    out.hasFunction_ |= item.hasFunction_;
    out.hasUnbound_ |= item.hasUnbound_;
  }
  out.object_ = std::make_shared<std::map<StringId, Value>>(std::move(values));
  return out;
}

namespace {
// Most render maps are only read by the compiler. Keep small records flat
// until script code asks for ordered iteration or a persistent edit.
struct RenderFields {
  using Field = std::pair<StringId, Value>;
  std::span<Field> fields;
  std::once_flag initialized;
  std::unique_ptr<Value::Map> ordered;
};

// Coallocate exactly the fields required with their shared owner. The span
// never leaves this nonmovable record, including when script retains a node.
template<std::size_t N>
struct InlineFields : RenderFields {
  std::array<Field, N> entries;
  InlineFields() { fields = entries; }
};

template<std::size_t... I>
auto recordFactories(std::index_sequence<I...>) {
  using Factory = std::shared_ptr<RenderFields>(*)();
  return std::array<Factory, sizeof...(I)>{
      []() -> std::shared_ptr<RenderFields> { return std::make_shared<InlineFields<I + 1>>(); }...};
}
constexpr std::size_t maxOptions = 12;
} // namespace

Value Value::renderMap(StringId tag, StringId type, const Vector& options) {
  runtime::StorageScope storage(runtime::Storage::Values);
  if (options.size() % 2) throw RuntimeError("render function expects keyword/value option pairs");
  bool compact = options.size() <= 2 * maxOptions;
  for (std::size_t i = 0; i < options.size(); i += 2) {
    if (options[i].kind != ValueKind::Keyword) throw RuntimeError("expected keyword");
    // Closure rebinding and cycle accounting require a single owning graph.
    if (options[i + 1].hasFunction_) compact = false;
    // Overwritten fields must release handles and large values immediately.
    if (options[i].id == tag) compact = false;
    if (compact) {
      for (std::size_t j = 0; j < i; j += 2)
        if (options[j].id == options[i].id) compact = false;
    }
  }
  if (!compact) {
    Map entries;
    entries.emplace(tag, keywordValue(type));
    for (std::size_t i = 0; i < options.size(); i += 2)
      entries.insert_or_assign(options[i].id, options[i + 1]);
    return mapValue(std::move(entries));
  }
  static const auto factories = recordFactories(std::make_index_sequence<maxOptions + 1>{});
  auto record = factories[options.size() / 2]();
  record->fields[0] = {tag, keywordValue(type)};
  for (std::size_t i = 0; i < options.size(); i += 2)
    record->fields[1 + i / 2] = {options[i].id, options[i + 1]};
  Value out;
  out.kind = ValueKind::Map;
  out.compact_ = true;
  out.object_ = std::move(record);
  return out;
}

const Value::Map* Value::materializeMap() const {
  runtime::StorageScope storage(runtime::Storage::Values);
  auto& record = *static_cast<RenderFields*>(object_.get());
  std::call_once(record.initialized, [&] {
    record.ordered = std::make_unique<Map>(record.fields.begin(), record.fields.end());
  });
  return record.ordered.get();
}

const Value* Value::field(StringId key) const {
  if (compact_) {
    const auto& fields = static_cast<const RenderFields*>(object_.get())->fields;
    for (auto it = fields.rbegin(); it != fields.rend(); ++it)
      if (it->first == key) return &it->second;
  } else if (const auto* entries = map()) {
    if (auto it = entries->find(key); it != entries->end()) return &it->second;
  }
  return nullptr;
}

Value Value::functionValue(std::vector<StringId> params, std::vector<AstPtr> body,
                           std::shared_ptr<Env> closure, SourceSpan span, StringId name) {
  runtime::StorageScope storage(runtime::Storage::Values);
  Value out;
  out.kind = ValueKind::Function;
  out.hasFunction_ = true;
  out.hasUnbound_ = !closure;
  auto code = std::make_shared<FunctionCode>(std::move(span), name, std::move(params), std::move(body));
  out.object_ = std::make_shared<FunctionObject>(std::move(code), std::move(closure));
  return out;
}

Value Value::withClosure(std::shared_ptr<Env> closure) const {
  runtime::StorageScope storage(runtime::Storage::Values);
  Value out;
  out.kind = ValueKind::Function;
  out.hasFunction_ = true;
  out.hasUnbound_ = !closure;
  out.object_ = std::make_shared<FunctionObject>(function()->code, std::move(closure));
  return out;
}

// Replace only captures of the binding frame. A null capture is internal to
// that frame and is restored before the value can escape through lookup.
Value Value::rebind(const Env* from, const std::shared_ptr<Env>& to) const {
  if (function()) return function()->closure.get() == from ? withClosure(to) : *this;
  std::unordered_map<const void*, Value> seen;
  auto visit = [&](auto& self, const Value& value) -> Value {
    if (!(from ? value.hasFunction_ : value.hasUnbound_)) return value;
    if (auto it = seen.find(value.object_.get()); it != seen.end()) return it->second;
    Value result = value;
    if (const auto* fn = value.function()) {
      if (fn->closure.get() == from) result = value.withClosure(to);
    } else if (auto items = value.vector()) {
      Vector copy;
      for (std::size_t i = 0; i < items->size(); ++i) {
        const auto& child = (*items)[i];
        if (!child.hasFunction_) continue;
        auto next = self(self, child);
        if (next.object_ == child.object_) continue;
        if (copy.empty()) copy = *items;
        copy[i] = std::move(next);
      }
      if (!copy.empty()) result = vectorValue(std::move(copy));
    } else if (auto items = value.map()) {
      Map copy;
      for (const auto& [key, child] : *items) {
        if (!child.hasFunction_) continue;
        auto next = self(self, child);
        if (next.object_ == child.object_) continue;
        if (copy.empty()) copy = *items;
        copy.at(key) = std::move(next);
      }
      if (!copy.empty()) result = mapValue(std::move(copy));
    }
    seen.emplace(value.object_.get(), result);
    return result;
  };
  return visit(visit, *this);
}

Value Value::nativeValue(StringId name, NativeFn fn, int minArgs, int maxArgs) {
  runtime::StorageScope storage(runtime::Storage::Values);
  Value out;
  out.kind = ValueKind::NativeFunction;
  auto object = std::make_shared<NativeFunctionObject>();
  object->name = name;
  object->fn = std::move(fn);
  object->minArgs = minArgs;
  object->maxArgs = maxArgs;
  out.object_ = std::move(object);
  return out;
}

Value remapValue(const Value& value, const StringInterner& source, StringInterner& destination,
                 Transfer mode) {
  switch (value.kind) {
  case ValueKind::Nil:
  case ValueKind::Bool:
  case ValueKind::Number:
  case ValueKind::String:
    return value;
  case ValueKind::Keyword:
    return Value::keywordValue(destination.intern(source.resolve(value.id)));
  case ValueKind::Vector: {
    std::vector<Value> values;
    values.reserve(value.vector()->size());
    for (const auto& item : *value.vector()) {
      values.push_back(remapValue(item, source, destination, mode));
    }
    return Value::vectorValue(std::move(values));
  }
  case ValueKind::Map: {
    std::map<StringId, Value> entries;
    for (const auto& [key, item] : *value.map()) {
      entries[destination.intern(source.resolve(key))] =
          remapValue(item, source, destination, mode);
    }
    return Value::mapValue(std::move(entries));
  }
  case ValueKind::Function:
  case ValueKind::Image:
    if (mode == Transfer::Reload) return Value::nil();
    throw RuntimeError("only plain data can cross VMs");
  case ValueKind::NativeFunction:
    if (mode == Transfer::PlainData) throw RuntimeError("only plain data can cross VMs");
    throw RuntimeError("cannot preserve non-serializable function value in game state during reload");
  }
}

bool isTruthy(const Value& value) {
  return value.kind != ValueKind::Nil && !(value.kind == ValueKind::Bool && !value.boolean);
}

bool valueEquals(const Value& lhs, const Value& rhs) {
  if (lhs.kind != rhs.kind) {
    return false;
  }

  switch (lhs.kind) {
  case ValueKind::Nil:
    return true;
  case ValueKind::Bool:
    return lhs.boolean == rhs.boolean;
  case ValueKind::Number:
    return std::fabs(lhs.number - rhs.number) < 0.0000001;
  case ValueKind::String:
    return lhs.text == rhs.text;
  case ValueKind::Keyword:
    return lhs.id == rhs.id;
  case ValueKind::Vector:
    if (lhs.vector()->size() != rhs.vector()->size()) {
      return false;
    }
    for (std::size_t i = 0; i < lhs.vector()->size(); ++i) {
      if (!valueEquals((*lhs.vector())[i], (*rhs.vector())[i])) {
        return false;
      }
    }
    return true;
  case ValueKind::Map:
    if (lhs.map()->size() != rhs.map()->size()) {
      return false;
    }
    for (const auto& [key, value] : *lhs.map()) {
      auto found = rhs.map()->find(key);
      if (found == rhs.map()->end() || !valueEquals(value, found->second)) {
        return false;
      }
    }
    return true;
  case ValueKind::Image:
    return lhs.image() == rhs.image();
  case ValueKind::Function:
  case ValueKind::NativeFunction:
    return false;
  }

  return false;
}

std::string valueToString(const Value& value, const StringInterner& interner) {
  std::ostringstream out;

  switch (value.kind) {
  case ValueKind::Nil:
    return "nil";
  case ValueKind::Bool:
    return value.boolean ? "true" : "false";
  case ValueKind::Number:
    out << value.number;
    return out.str();
  case ValueKind::String:
    out << '"' << value.text << '"';
    return out.str();
  case ValueKind::Keyword:
    return std::string(interner.resolve(value.id));
  case ValueKind::Vector:
    out << '[';
    for (std::size_t i = 0; i < value.vector()->size(); ++i) {
      if (i > 0) {
        out << ' ';
      }
      out << valueToString((*value.vector())[i], interner);
    }
    out << ']';
    return out.str();
  case ValueKind::Map: {
    out << '{';
    bool first = true;
    for (const auto& [key, item] : *value.map()) {
      if (!first) {
        out << ' ';
      }
      first = false;
      out << interner.resolve(key) << ' ' << valueToString(item, interner);
    }
    out << '}';
    return out.str();
  }
  case ValueKind::Function:
    return "<function>";
  case ValueKind::NativeFunction:
    return "<native>";
  case ValueKind::Image:
    return "<image>";
  }

  return "<unknown>";
}

} // namespace glyph::script
