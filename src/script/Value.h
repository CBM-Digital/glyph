#pragma once

#include "core/StringInterner.h"
#include "script/Ast.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace glyph::render { class RenderCompiler; }

namespace glyph::script {

class VM;
struct Env;
struct Value;

using NativeFn = std::function<Value(VM&, const std::vector<Value>&)>;

enum class ValueKind : unsigned char {
  Nil,
  Bool,
  Number,
  String,
  Keyword,
  Vector,
  Map,
  Function,
  Image,
  NativeFunction
};

struct FunctionCode {
  SourceSpan span;
  StringId name;
  std::vector<StringId> params;
  std::vector<AstPtr> body;
};

struct FunctionObject {
  std::shared_ptr<const FunctionCode> code;
  std::shared_ptr<Env> closure;
};

struct NativeFunctionObject {
  StringId name = 0;
  NativeFn fn;
  int minArgs = 0;
  int maxArgs = -1;
};

// Identity only. Pixel storage belongs to the presenting session.
struct ImageHandle {};

struct Value {
  ValueKind kind = ValueKind::Nil;
  bool boolean = false;
private:
  // Aggregate flags let ordinary data bypass closure rebinding entirely.
  bool hasFunction_ : 1 = false;
  bool hasUnbound_ : 1 = false;
  bool compact_ : 1 = false;
public:
  StringId id = 0;
  double number = 0.0;
  std::string text;

  using Vector = std::vector<Value>;
  using Map = std::map<StringId, Value>;
  const Vector* vector() const { return get<Vector>(ValueKind::Vector); }
  const Map* map() const { return compact_ ? materializeMap() : get<Map>(ValueKind::Map); }
  const Value* field(StringId key) const;
  static Value renderMap(StringId tag, StringId type, const Vector& options);
  const FunctionObject* function() const { return get<FunctionObject>(ValueKind::Function); }
  const NativeFunctionObject* native() const { return get<NativeFunctionObject>(ValueKind::NativeFunction); }
  std::shared_ptr<ImageHandle> image() const {
    return kind == ValueKind::Image ? std::static_pointer_cast<ImageHandle>(object_) : nullptr;
  }

  static Value imageValue(std::shared_ptr<ImageHandle> image);
  static Value nil();
  static Value booleanValue(bool value);
  static Value numberValue(double value);
  static Value stringValue(std::string value);
  static Value keywordValue(StringId id);
  static Value vectorValue(std::vector<Value> values);
  static Value mapValue(std::map<StringId, Value> values);
  static Value functionValue(std::vector<StringId> params, std::vector<AstPtr> body,
                             std::shared_ptr<Env> closure, SourceSpan span = {}, StringId name = 0);
  static Value nativeValue(StringId name, NativeFn fn, int minArgs = 0, int maxArgs = -1);

private:
  friend class render::RenderCompiler;
  friend struct Env;
  friend class VM;
  const Map* materializeMap() const;
  Value rebind(const Env* from, const std::shared_ptr<Env>& to) const;
  Value withClosure(std::shared_ptr<Env> closure) const;
  // Exactly one heap object can be active. Factories pair its type with
  // the tag, and shared_ptr retains the original typed deleter.
  std::shared_ptr<void> object_;
  template<class T> const T* get(ValueKind expected) const {
    return kind == expected ? static_cast<const T*>(object_.get()) : nullptr;
  }
};

enum class Transfer { PlainData, Reload };
Value remapValue(const Value& value, const StringInterner& source, StringInterner& destination,
                 Transfer mode = Transfer::PlainData);

bool isTruthy(const Value& value);
bool valueEquals(const Value& lhs, const Value& rhs);
std::string valueToString(const Value& value, const StringInterner& interner);

} // namespace glyph::script
