#include "script/Native.h"

#include "audio/AudioSystem.h"
#include "game/NavigationSystem.h"
#include "script/Error.h"
#include "input/InputSystem.h"
#include "script/VM.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <limits>
#include <random>
#include "profile/ProfileStore.h"
#include <sstream>
#include <string>

namespace glyph::script {
namespace {

constexpr double pi = 3.14159265358979323846;

double numberArg(const Value& value) {
  if (value.kind != ValueKind::Number) {
    throw RuntimeError("expected number");
  }
  return value.number;
}

StringId keywordArg(const Value& value) {
  if (value.kind != ValueKind::Keyword) {
    throw RuntimeError("expected keyword");
  }
  return value.id;
}

const std::vector<Value>& vectorArg(const Value& value) {
  if (value.kind != ValueKind::Vector) {
    throw RuntimeError("expected vector");
  }
  return *value.vector();
}

const std::map<StringId, Value>& mapArg(const Value& value) {
  if (value.kind != ValueKind::Map) {
    throw RuntimeError("expected map");
  }
  return *value.map();
}

std::size_t indexArg(const Value& value) {
  const double raw = numberArg(value);
  if (raw < 0.0 || raw >= static_cast<double>(std::numeric_limits<std::size_t>::max()) || std::floor(raw) != raw) {
    throw RuntimeError("expected non-negative integer index");
  }
  return static_cast<std::size_t>(raw);
}

std::string displayString(const Value& value, const StringInterner& interner) {
  if (value.kind == ValueKind::String) {
    return value.text;
  }
  return valueToString(value, interner);
}

std::vector<StringId> pathArg(const Value& value) {
  const auto& pathValues = vectorArg(value);
  if (pathValues.size() > 128) throw RuntimeError("map path depth limit exceeded");
  std::vector<StringId> path;
  path.reserve(pathValues.size());
  for (const auto& item : pathValues) {
    path.push_back(keywordArg(item));
  }
  return path;
}

Value getFromMap(const Value& map, StringId key, Value fallback = Value::nil()) {
  if (map.kind != ValueKind::Map) {
    return fallback;
  }
  auto found = map.map()->find(key);
  return found == map.map()->end() ? fallback : found->second;
}

Value getIn(const Value& root, const std::vector<StringId>& path, Value fallback = Value::nil()) {
  Value current = root;
  for (StringId key : path) {
    if (current.kind != ValueKind::Map) {
      return fallback;
    }
    auto found = current.map()->find(key);
    if (found == current.map()->end()) {
      return fallback;
    }
    current = found->second;
  }
  return current;
}

Value assocIn(VM& vm, const Value& root, const std::vector<StringId>& path, std::size_t index,
              const Value& replacement) {
  if (index >= path.size()) {
    return replacement;
  }

  vm.chargeCollection(root.map() ? root.map()->size() + !root.map()->contains(path[index]) : 1);
  std::map<StringId, Value> entries;
  if (root.kind == ValueKind::Map) {
    entries = *root.map();
  } else if (root.kind != ValueKind::Nil) {
    throw RuntimeError("assoc-in can only descend through maps or nil");
  }

  const StringId key = path[index];
  Value child = Value::nil();
  auto found = entries.find(key);
  if (found != entries.end()) {
    child = found->second;
  }
  entries[key] = assocIn(vm, child, path, index + 1, replacement);
  return Value::mapValue(std::move(entries));
}

Value callFunction(VM& vm, const Value& fn, std::vector<Value> args) { return vm.call(fn, args); }

double requiredNumberField(VM& vm, const Value& map, std::string_view key) {
  const Value value = getFromMap(map, vm.interner().intern(key));
  if (value.kind != ValueKind::Number) {
    throw RuntimeError("expected numeric field " + std::string(key));
  }
  return value.number;
}

std::map<StringId, Value> makeMap(VM& vm,
                                  std::initializer_list<std::pair<std::string_view, Value>> entries) {
  std::map<StringId, Value> map;
  for (const auto& [key, value] : entries) {
    map[vm.interner().intern(key)] = value;
  }
  return map;
}


Value arithmeticAdd(VM&, const std::vector<Value>& args) {
  double result = 0.0;
  for (const auto& arg : args) {
    result += numberArg(arg);
  }
  return Value::numberValue(result);
}

Value arithmeticSub(VM&, const std::vector<Value>& args) {
  if (args.empty()) {
    throw RuntimeError("- expects at least one number");
  }
  double result = numberArg(args[0]);
  if (args.size() == 1) {
    return Value::numberValue(-result);
  }
  for (std::size_t i = 1; i < args.size(); ++i) {
    result -= numberArg(args[i]);
  }
  return Value::numberValue(result);
}

Value arithmeticMul(VM&, const std::vector<Value>& args) {
  double result = 1.0;
  for (const auto& arg : args) {
    result *= numberArg(arg);
  }
  return Value::numberValue(result);
}

Value arithmeticDiv(VM&, const std::vector<Value>& args) {
  if (args.empty()) {
    throw RuntimeError("/ expects at least one number");
  }
  double result = numberArg(args[0]);
  for (std::size_t i = 1; i < args.size(); ++i) {
    const double divisor = numberArg(args[i]);
    if (divisor == 0.0) {
      throw RuntimeError("division by zero");
    }
    result /= divisor;
  }
  return Value::numberValue(result);
}

Value equal(VM&, const std::vector<Value>& args) {
  if (args.size() < 2) {
    return Value::booleanValue(true);
  }
  for (std::size_t i = 1; i < args.size(); ++i) {
    if (!valueEquals(args[i - 1], args[i])) {
      return Value::booleanValue(false);
    }
  }
  return Value::booleanValue(true);
}

Value notEqual(VM& vm, const std::vector<Value>& args) {
  return Value::booleanValue(!equal(vm, args).boolean);
}

template <typename Compare>
Value compareNumbers(const std::vector<Value>& args, Compare compare) {
  if (args.size() < 2) {
    return Value::booleanValue(true);
  }
  for (std::size_t i = 1; i < args.size(); ++i) {
    if (!compare(numberArg(args[i - 1]), numberArg(args[i]))) {
      return Value::booleanValue(false);
    }
  }
  return Value::booleanValue(true);
}

Value logicalNot(VM&, const std::vector<Value>& args) {
  return Value::booleanValue(!isTruthy(args[0]));
}

Value makeString(VM& vm, const std::vector<Value>& args) {
  std::ostringstream out;
  for (const auto& arg : args) {
    out << displayString(arg, vm.interner());
  }
  return Value::stringValue(out.str());
}

Value nativeGet(VM&, const std::vector<Value>& args) {
  return getFromMap(args[0], keywordArg(args[1]), args.size() == 3 ? args[2] : Value::nil());
}

Value nativeGetIn(VM&, const std::vector<Value>& args) {
  return getIn(args[0], pathArg(args[1]), args.size() == 3 ? args[2] : Value::nil());
}

Value nativeAssoc(VM& vm, const std::vector<Value>& args) {
  vm.chargeCollection(mapArg(args[0]).size());
  std::map<StringId, Value> entries = mapArg(args[0]);
  if ((args.size() - 1) % 2 != 0) {
    throw RuntimeError("assoc expects key/value pairs");
  }
  for (std::size_t i = 1; i < args.size(); i += 2) {
    const auto key = keywordArg(args[i]);
    if (!entries.contains(key)) {
      if (entries.size() >= vm.limits.collection) throw RuntimeError("collection size limit exceeded");
      vm.chargeCollection(1);
    }
    entries.insert_or_assign(key, args[i + 1]);
  }
  return Value::mapValue(std::move(entries));
}

Value nativeAssocIn(VM& vm, const std::vector<Value>& args) {
  const auto path = pathArg(args[1]);
  if (path.empty()) {
    return args[2];
  }
  return assocIn(vm, args[0], path, 0, args[2]);
}

Value nativeUpdate(VM& vm, const std::vector<Value>& args) {
  std::vector<Value> callArgs;
  callArgs.reserve(args.size() - 2);
  callArgs.push_back(getFromMap(args[0], keywordArg(args[1])));
  for (std::size_t i = 3; i < args.size(); ++i) {
    callArgs.push_back(args[i]);
  }
  return nativeAssoc(vm, {args[0], args[1], callFunction(vm, args[2], std::move(callArgs))});
}

Value nativeUpdateIn(VM& vm, const std::vector<Value>& args) {
  const auto path = pathArg(args[1]);
  std::vector<Value> callArgs;
  callArgs.reserve(args.size() - 2);
  callArgs.push_back(getIn(args[0], path));
  for (std::size_t i = 3; i < args.size(); ++i) {
    callArgs.push_back(args[i]);
  }
  const Value replacement = callFunction(vm, args[2], std::move(callArgs));
  return path.empty() ? replacement : assocIn(vm, args[0], path, 0, replacement);
}

Value nativeKeys(VM& vm, const std::vector<Value>& args) {
  vm.chargeCollection(mapArg(args[0]).size());
  std::vector<Value> keys;
  for (const auto& [key, _] : mapArg(args[0])) {
    keys.push_back(Value::keywordValue(key));
  }
  return Value::vectorValue(std::move(keys));
}

Value nativeValues(VM& vm, const std::vector<Value>& args) {
  vm.chargeCollection(mapArg(args[0]).size());
  std::vector<Value> values;
  for (const auto& [_, value] : mapArg(args[0])) {
    values.push_back(value);
  }
  return Value::vectorValue(std::move(values));
}

Value nativeHas(VM&, const std::vector<Value>& args) {
  const auto& map = mapArg(args[0]);
  return Value::booleanValue(map.find(keywordArg(args[1])) != map.end());
}

Value nativeMerge(VM& vm, const std::vector<Value>& args) {
  std::map<StringId, Value> result;
  for (const auto& arg : args) {
    vm.chargeCollection(mapArg(arg).size());
    for (const auto& [key, value] : mapArg(arg)) {
      result[key] = value;
      if (result.size() > vm.limits.collection) throw RuntimeError("collection size limit exceeded");
    }
  }
  return Value::mapValue(std::move(result));
}

Value nativeCount(VM&, const std::vector<Value>& args) {
  const Value& value = args[0];
  if (value.kind == ValueKind::Vector) {
    return Value::numberValue(static_cast<double>(value.vector()->size()));
  }
  if (value.kind == ValueKind::Map) {
    return Value::numberValue(static_cast<double>(value.map()->size()));
  }
  if (value.kind == ValueKind::String) {
    return Value::numberValue(static_cast<double>(value.text.size()));
  }
  if (value.kind == ValueKind::Nil) {
    return Value::numberValue(0.0);
  }
  throw RuntimeError("count expects vector, map, string, or nil");
}

Value nativeEmpty(VM& vm, const std::vector<Value>& args) {
  return Value::booleanValue(nativeCount(vm, args).number == 0.0);
}

Value nativeFirst(VM&, const std::vector<Value>& args) {
  const auto& values = vectorArg(args[0]);
  return values.empty() ? Value::nil() : values.front();
}

Value nativeLast(VM&, const std::vector<Value>& args) {
  const auto& values = vectorArg(args[0]);
  return values.empty() ? Value::nil() : values.back();
}

Value nativeNth(VM&, const std::vector<Value>& args) {
  const auto& values = vectorArg(args[0]);
  const std::size_t index = indexArg(args[1]);
  if (index >= values.size()) {
    return args.size() == 3 ? args[2] : Value::nil();
  }
  return values[index];
}

Value nativeConj(VM& vm, const std::vector<Value>& args) {
  vm.chargeCollection(vectorArg(args[0]).size() + args.size() - 1);
  std::vector<Value> values = vectorArg(args[0]);
  values.insert(values.end(), args.begin() + 1, args.end());
  return Value::vectorValue(std::move(values));
}

Value nativePop(VM& vm, const std::vector<Value>& args) {
  vm.chargeCollection(vectorArg(args[0]).size());
  std::vector<Value> values = vectorArg(args[0]);
  if (!values.empty()) {
    values.pop_back();
  }
  return Value::vectorValue(std::move(values));
}

Value nativeSlice(VM& vm, const std::vector<Value>& args) {
  const auto& values = vectorArg(args[0]);
  std::size_t start = indexArg(args[1]);
  std::size_t end = indexArg(args[2]);
  start = std::min(start, values.size());
  end = std::min(end, values.size());
  if (end < start) {
    end = start;
  }
  vm.chargeCollection(end - start);
  return Value::vectorValue(std::vector<Value>(values.begin() + static_cast<std::ptrdiff_t>(start),
                                               values.begin() + static_cast<std::ptrdiff_t>(end)));
}

Value nativeMap(VM& vm, const std::vector<Value>& args) {
  const auto& values = vectorArg(args[0]);
  vm.chargeCollection(values.size());
  std::vector<Value> results;
  results.reserve(values.size());
  std::vector<Value> argument(1);
  for (const auto& value : values) {
    argument.front() = value;
    results.push_back(vm.call(args[1], argument));
  }
  return Value::vectorValue(std::move(results));
}

template<bool keepTruthy>
Value selectItems(VM& vm, const std::vector<Value>& args) {
  const auto& values = vectorArg(args[0]);
  vm.chargeCollection(values.size());
  std::vector<Value> results;
  std::vector<Value> argument(1);
  for (const auto& value : values) {
    argument.front() = value;
    if (isTruthy(vm.call(args[1], argument)) == keepTruthy) {
      // Avoid retaining the entire input capacity for a sparse selection.
      if (results.empty() && values.size() <= 256) results.reserve(values.size());
      results.push_back(value);
    }
  }
  if (results.size() < results.capacity() / 4) results.shrink_to_fit();
  return Value::vectorValue(std::move(results));
}

Value nativeAny(VM& vm, const std::vector<Value>& args) {
  std::vector<Value> argument(1);
  for (const auto& value : vectorArg(args[0])) {
    argument.front() = value;
    if (isTruthy(vm.call(args[1], argument))) {
      return Value::booleanValue(true);
    }
  }
  return Value::booleanValue(false);
}

Value nativeAll(VM& vm, const std::vector<Value>& args) {
  std::vector<Value> argument(1);
  for (const auto& value : vectorArg(args[0])) {
    argument.front() = value;
    if (!isTruthy(vm.call(args[1], argument))) {
      return Value::booleanValue(false);
    }
  }
  return Value::booleanValue(true);
}

Value nativeFind(VM& vm, const std::vector<Value>& args) {
  std::vector<Value> argument(1);
  for (const auto& value : vectorArg(args[0])) {
    argument.front() = value;
    if (isTruthy(vm.call(args[1], argument))) {
      return value;
    }
  }
  return Value::nil();
}

Value nativeRange(VM& vm, const std::vector<Value>& args) {
  double start = 0.0;
  double end = numberArg(args[0]);
  if (args.size() == 2) {
    start = end;
    end = numberArg(args[1]);
  }

  if (!std::isfinite(start) || !std::isfinite(end))
    throw RuntimeError("range requires finite bounds");
  if (start >= end) return Value::vectorValue({});
  if (start < -0x1p53 || end > 0x1p53)
    throw RuntimeError("range cannot advance by one beyond exact integers");
  const auto count = std::ceil(end - start);
  if (count > vm.limits.collection) throw RuntimeError("range size limit exceeded");
  vm.chargeCollection(static_cast<std::size_t>(count));
  std::vector<Value> values;
  values.reserve(static_cast<std::size_t>(count));
  for (double i = start; i < end; i += 1.0) {
    if (values.size() >= vm.limits.collection) throw RuntimeError("range size limit exceeded");
    values.push_back(Value::numberValue(i));
  }
  return Value::vectorValue(std::move(values));
}

Value nativeSubstr(VM&, const std::vector<Value>& args) {
  if (args[0].kind != ValueKind::String) {
    throw RuntimeError("substr expects a string");
  }
  std::size_t start = indexArg(args[1]);
  std::size_t length = indexArg(args[2]);
  start = std::min(start, args[0].text.size());
  return Value::stringValue(args[0].text.substr(start, length));
}

Value nativeStringLength(VM&, const std::vector<Value>& args) {
  if (args[0].kind != ValueKind::String) {
    throw RuntimeError("string-length expects a string");
  }
  return Value::numberValue(static_cast<double>(args[0].text.size()));
}

Value nativeProfileStatus(VM& vm, const std::vector<Value>&) {
  const char* status = ":unavailable";
  if (vm.profile()) {
    switch (vm.profile()->status()) {
      case profile::Status::Ready: status = ":ready"; break;
      case profile::Status::Recovered: status = ":recovered"; break;
      case profile::Status::Future: status = ":future"; break;
      case profile::Status::Damaged: status = ":damaged"; break;
      case profile::Status::Unavailable: break;
    }
  }
  return Value::keywordValue(vm.interner().intern(status));
}
Value nativeProfileGet(VM& vm, const std::vector<Value>& args) {
  if (args[0].kind != ValueKind::Keyword) throw RuntimeError("profile/get expects a keyword");
  return vm.profile() ? vm.profile()->get(std::string(vm.interner().resolve(args[0].id)), args[1], vm.interner()) : args[1];
}
Value nativeProfileSet(VM& vm, const std::vector<Value>& args) {
  if (args[0].kind != ValueKind::Keyword) throw RuntimeError("profile/set expects a keyword");
  return Value::booleanValue(vm.profile() && vm.profile()->set(std::string(vm.interner().resolve(args[0].id)), args[1], vm.interner()));
}
Value nativeArcadeContext(VM& vm, const std::vector<Value>&) {
  const auto fallback = profile::decode("{:mode :practice :challenge 0 :seed 1 :content-version 1}", vm.interner());
  return vm.profile() ? vm.profile()->get(":run-context", fallback, vm.interner()) : fallback;
}
Value nativeArcadeComplete(VM& vm, const std::vector<Value>& args) {
  return Value::booleanValue(vm.profile() && vm.profile()->complete(args[0], vm.interner()));
}
Value nativeSeed(VM& vm, const std::vector<Value>& args) {
  const double seed = numberArg(args[0]);
  if (!std::isfinite(seed) || seed < 0 || seed > 4294967295.0) throw RuntimeError("seed must be a uint32");
  vm.seedRandom(static_cast<std::uint32_t>(seed)); return Value::nil();
}

Value nativeRand(VM& vm, const std::vector<Value>&) {
  return Value::numberValue(vm.randomUnit());
}

Value nativeRandInt(VM& vm, const std::vector<Value>& args) {
  const int max = static_cast<int>(numberArg(args[0]));
  if (max <= 0) {
    throw RuntimeError("rand-int max must be positive");
  }
  return Value::numberValue(static_cast<double>(vm.randomIndex(static_cast<std::uint32_t>(max))));
}

Value nativeRandRange(VM& vm, const std::vector<Value>& args) {
  const double min = numberArg(args[0]);
  const double max = numberArg(args[1]);
  if (max < min) {
    throw RuntimeError("rand-range max must be >= min");
  }
  return Value::numberValue((min + (max - min) * vm.randomUnit()));
}

Value nativeChoose(VM& vm, const std::vector<Value>& args) {
  const auto& values = vectorArg(args[0]);
  if (values.empty()) {
    return Value::nil();
  }
  const auto index = static_cast<std::size_t>(
      vm.randomIndex(static_cast<std::uint32_t>(values.size())));
  return values[index];
}

Value nativeChance(VM& vm, const std::vector<Value>& args) {
  const double p = numberArg(args[0]);
  return Value::booleanValue(vm.randomUnit() < p);
}

Value nativeRectBox(VM& vm, const std::vector<Value>& args) {
  return Value::mapValue(makeMap(vm, {{":x", Value::numberValue(numberArg(args[0]))},
                                      {":y", Value::numberValue(numberArg(args[1]))},
                                      {":w", Value::numberValue(numberArg(args[2]))},
                                      {":h", Value::numberValue(numberArg(args[3]))}}));
}

Value nativeOverlap(VM& vm, const std::vector<Value>& args) {
  const double ax = requiredNumberField(vm, args[0], ":x");
  const double ay = requiredNumberField(vm, args[0], ":y");
  const double aw = requiredNumberField(vm, args[0], ":w");
  const double ah = requiredNumberField(vm, args[0], ":h");
  const double bx = requiredNumberField(vm, args[1], ":x");
  const double by = requiredNumberField(vm, args[1], ":y");
  const double bw = requiredNumberField(vm, args[1], ":w");
  const double bh = requiredNumberField(vm, args[1], ":h");
  return Value::booleanValue(ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by);
}

Value nativePointInRect(VM& vm, const std::vector<Value>& args) {
  const double x = numberArg(args[0]);
  const double y = numberArg(args[1]);
  const double rx = requiredNumberField(vm, args[2], ":x");
  const double ry = requiredNumberField(vm, args[2], ":y");
  const double rw = requiredNumberField(vm, args[2], ":w");
  const double rh = requiredNumberField(vm, args[2], ":h");
  return Value::booleanValue(x >= rx && x <= rx + rw && y >= ry && y <= ry + rh);
}

Value nativeRectCenter(VM& vm, const std::vector<Value>& args) {
  const double x = requiredNumberField(vm, args[0], ":x");
  const double y = requiredNumberField(vm, args[0], ":y");
  const double w = requiredNumberField(vm, args[0], ":w");
  const double h = requiredNumberField(vm, args[0], ":h");
  return Value::mapValue(makeMap(vm, {{":x", Value::numberValue(x + w / 2.0)},
                                      {":y", Value::numberValue(y + h / 2.0)}}));
}

Value nativeCircleBox(VM& vm, const std::vector<Value>& args) {
  return Value::mapValue(makeMap(vm, {{":x", Value::numberValue(numberArg(args[0]))},
                                      {":y", Value::numberValue(numberArg(args[1]))},
                                      {":r", Value::numberValue(numberArg(args[2]))}}));
}

Value nativeCircleOverlap(VM& vm, const std::vector<Value>& args) {
  const double ax = requiredNumberField(vm, args[0], ":x");
  const double ay = requiredNumberField(vm, args[0], ":y");
  const double ar = requiredNumberField(vm, args[0], ":r");
  const double bx = requiredNumberField(vm, args[1], ":x");
  const double by = requiredNumberField(vm, args[1], ":y");
  const double br = requiredNumberField(vm, args[1], ":r");
  const double dx = ax - bx;
  const double dy = ay - by;
  const double radius = ar + br;
  return Value::booleanValue(dx * dx + dy * dy <= radius * radius);
}

Value nativePointInCircle(VM& vm, const std::vector<Value>& args) {
  const double x = numberArg(args[0]);
  const double y = numberArg(args[1]);
  const double cx = requiredNumberField(vm, args[2], ":x");
  const double cy = requiredNumberField(vm, args[2], ":y");
  const double r = requiredNumberField(vm, args[2], ":r");
  const double dx = x - cx;
  const double dy = y - cy;
  return Value::booleanValue(dx * dx + dy * dy <= r * r);
}

const glyph::input::InputSystem* inputOrNull(const VM& vm) { return vm.input(); }

glyph::input::SwipeDirection swipeDirection(VM& vm, const Value& value) {
  const StringId id = keywordArg(value);
  const auto name = vm.interner().resolve(id);
  if (name == ":left") {
    return glyph::input::SwipeDirection::Left;
  }
  if (name == ":right") {
    return glyph::input::SwipeDirection::Right;
  }
  if (name == ":up") {
    return glyph::input::SwipeDirection::Up;
  }
  if (name == ":down") {
    return glyph::input::SwipeDirection::Down;
  }
  return glyph::input::SwipeDirection::None;
}

Value nativePressed(VM& vm, const std::vector<Value>& args) {
  const auto* input = inputOrNull(vm);
  return Value::booleanValue(input && input->pressed(keywordArg(args[0])));
}

Value nativeHeld(VM& vm, const std::vector<Value>& args) {
  const auto* input = inputOrNull(vm);
  return Value::booleanValue(input && input->held(keywordArg(args[0])));
}

Value nativeReleased(VM& vm, const std::vector<Value>& args) {
  const auto* input = inputOrNull(vm);
  return Value::booleanValue(input && input->released(keywordArg(args[0])));
}

Value nativeAxis(VM& vm, const std::vector<Value>& args) {
  const auto* input = inputOrNull(vm);
  return Value::numberValue(input ? input->axis(keywordArg(args[0])) : 0.0);
}

Value nativeSwipe(VM& vm, const std::vector<Value>& args) {
  const auto* input = inputOrNull(vm);
  return Value::booleanValue(input && input->swipe(swipeDirection(vm, args[0])));
}

Value nativePointerX(VM& vm, const std::vector<Value>&) {
  const auto* input = inputOrNull(vm);
  return Value::numberValue(input ? input->pointerPosition().x : 0.0);
}

Value nativePointerY(VM& vm, const std::vector<Value>&) {
  const auto* input = inputOrNull(vm);
  return Value::numberValue(input ? input->pointerPosition().y : 0.0);
}

Value nativePointerPos(VM& vm, const std::vector<Value>&) {
  const auto* input = inputOrNull(vm);
  const Vec2 pos = input ? input->pointerPosition() : Vec2{};
  return Value::vectorValue({Value::numberValue(pos.x), Value::numberValue(pos.y)});
}

Value nativePointerHeld(VM& vm, const std::vector<Value>&) {
  const auto* input = inputOrNull(vm);
  return Value::booleanValue(input && input->pointerHeld());
}

Value nativePointerPressed(VM& vm, const std::vector<Value>&) {
  const auto* input = inputOrNull(vm);
  return Value::booleanValue(input && input->pointerPressed());
}

Value nativePointerReleased(VM& vm, const std::vector<Value>&) {
  const auto* input = inputOrNull(vm);
  return Value::booleanValue(input && input->pointerReleased());
}

float optionNumber(VM& vm, const std::vector<Value>& args, std::string_view key, float fallback) {
  const StringId keyId = vm.interner().intern(key);
  for (std::size_t i = 1; i + 1 < args.size(); i += 2) {
    if (args[i].kind != ValueKind::Keyword) {
      throw RuntimeError("audio options must be keyword/value pairs");
    }
    if (args[i].id == keyId) {
      return static_cast<float>(numberArg(args[i + 1]));
    }
  }
  return fallback;
}

Value nativeWindowFps(VM& vm, const std::vector<Value>& args) {
  const auto& rate = args.front();
  if (rate.kind == ValueKind::Keyword && vm.interner().resolve(rate.id) == ":auto")
    vm.foregroundFps = 0;
  else if (rate.kind == ValueKind::Number && (rate.number == 15 || rate.number == 30 || rate.number == 60))
    vm.foregroundFps = static_cast<int>(rate.number);
  else
    throw RuntimeError("window/fps expects 15, 30, 60 or :auto");
  return Value::nil();
}

Value nativeWindowUnfocused(VM& vm, const std::vector<Value>& args) {
  UnfocusedPolicy policy;
  const auto mode = vm.interner().resolve(keywordArg(args[0]));
  if (mode == ":continue") {
    policy.keepUpdating = true;
    if (args.size() % 2 == 0) throw RuntimeError("window/unfocused expects keyword/value pairs");
    for (std::size_t i = 1; i < args.size(); i += 2) {
      const auto option = vm.interner().resolve(keywordArg(args[i]));
      const auto& value = args[i + 1];
      if (option == ":mute" && value.kind == ValueKind::Bool) {
        policy.mute = value.boolean;
      } else if (option == ":fps") {
        const double fps = numberArg(value);
        if (!(fps >= 1 && fps <= 240 && fps == std::floor(fps)))
          throw RuntimeError("window/unfocused :fps expects an integer from 1 to 240");
        policy.fps = static_cast<int>(fps);
      } else {
        throw RuntimeError("window/unfocused expects :mute boolean or :fps integer");
      }
    }
  } else if (mode != ":suspend" || args.size() != 1) {
    throw RuntimeError("window/unfocused expects :suspend or :continue");
  }
  vm.unfocusedPolicy = policy;
  return Value::nil();
}

Value nativeHapticPlay(VM& vm, const std::vector<Value>& args) {
  HapticPulse pulse{0.6f, 50};
  if (!args.empty()) {
    if (args[0].kind == ValueKind::Keyword) {
      const auto preset = vm.interner().resolve(args[0].id);
      if (preset == ":light") pulse = {0.3f, 25};
      else if (preset == ":heavy") pulse = {1.0f, 100};
      else if (preset != ":medium")
        throw RuntimeError("haptic/play expects :light, :medium, :heavy or a strength from 0 to 1");
    } else {
      const double strength = numberArg(args[0]);
      if (!(strength >= 0 && strength <= 1))
        throw RuntimeError("haptic/play strength must be from 0 to 1");
      pulse.strength = static_cast<float>(strength);
    }
  }
  if (args.size() == 3) {
    if (vm.interner().resolve(keywordArg(args[1])) != ":duration")
      throw RuntimeError("haptic/play expects :duration in seconds");
    const double seconds = numberArg(args[2]);
    if (!(seconds >= 0.001 && seconds <= 5))
      throw RuntimeError("haptic/play :duration must be from 0.001 to 5 seconds");
    pulse.milliseconds = static_cast<std::uint32_t>(std::lround(seconds * 1000));
  } else if (args.size() == 2) {
    throw RuntimeError("haptic/play expects a strength or preset followed by :duration and seconds");
  }
  vm.pendingHaptic = pulse.strength > 0 ? pulse : HapticPulse{};
  return Value::nil();
}

Value nativeSoundPlay(VM& vm, const std::vector<Value>& args) {
  if ((args.size() - 1) % 2 != 0) {
    throw RuntimeError("sound/play expects asset and keyword/value options");
  }
  auto* audio = vm.audio();
  if (!audio) {
    return Value::nil();
  }

  audio::AudioCommand command;
  command.type = audio::AudioCommandType::PlaySound;
  command.asset = keywordArg(args[0]);
  command.volume = optionNumber(vm, args, ":volume", 1.0f);
  command.pitch = optionNumber(vm, args, ":pitch", 1.0f);
  audio->enqueue(command);
  return Value::nil();
}

Value nativeMusicPlay(VM& vm, const std::vector<Value>& args) {
  if ((args.size() - 1) % 2 != 0) {
    throw RuntimeError("music/play expects asset and keyword/value options");
  }
  auto* audio = vm.audio();
  if (!audio) {
    return Value::nil();
  }

  audio::AudioCommand command;
  command.type = audio::AudioCommandType::PlayMusic;
  command.asset = keywordArg(args[0]);
  command.volume = optionNumber(vm, args, ":volume", 1.0f);
  audio->enqueue(command);
  return Value::nil();
}

Value nativeMusicStop(VM& vm, const std::vector<Value>&) {
  auto* audio = vm.audio();
  if (audio) {
    audio::AudioCommand command;
    command.type = audio::AudioCommandType::StopMusic;
    audio->enqueue(command);
  }
  return Value::nil();
}

Value nativeMusicSetVolume(VM& vm, const std::vector<Value>& args) {
  auto* audio = vm.audio();
  if (audio) {
    audio::AudioCommand command;
    command.type = audio::AudioCommandType::SetMusicVolume;
    command.volume = static_cast<float>(numberArg(args[0]));
    audio->enqueue(command);
  }
  return Value::nil();
}

Value nativeNavigationPush(VM& vm, const std::vector<Value>& args) {
  auto* navigation = vm.navigation();
  if (!navigation) {
    return Value::nil();
  }
  if (args[0].kind != ValueKind::String) {
    throw RuntimeError("navigation/push expects a scene file string");
  }
  navigation->push(args[0].text);
  return Value::nil();
}

Value nativeNavigationPop(VM& vm, const std::vector<Value>&) {
  auto* navigation = vm.navigation();
  if (navigation) {
    navigation->pop();
  }
  return Value::nil();
}

Value renderNode(VM& vm, std::string_view type) {
  std::map<StringId, Value> entries;
  entries[vm.interner().intern(":node")] = Value::keywordValue(vm.interner().intern(type));
  return Value::mapValue(std::move(entries));
}

std::map<StringId, Value> renderOptionMap(VM& vm, std::string_view type,
                                           const std::vector<Value>& args, std::size_t start,
                                           std::size_t end) {
  if ((end - start) % 2 != 0) {
    throw RuntimeError("render function expects keyword/value option pairs");
  }

  vm.chargeCollection(1 + (end - start) / 2);
  std::map<StringId, Value> entries;
  entries[vm.interner().intern(":node")] = Value::keywordValue(vm.interner().intern(type));
  for (std::size_t i = start; i < end; i += 2) {
    entries.insert_or_assign(keywordArg(args[i]), args[i + 1]);
  }
  return entries;
}

Value nativeClear(VM& vm, const std::vector<Value>& args) {
  auto entries = renderOptionMap(vm, ":clear", {}, 0, 0);
  entries[vm.interner().intern(":color")] = args[0];
  return Value::mapValue(std::move(entries));
}

Value nativeRenderOptionsOnly(VM& vm, const std::vector<Value>& args, std::string_view type) {
  if (args.size() % 2) throw RuntimeError("render function expects keyword/value option pairs");
  vm.chargeCollection(1 + args.size() / 2);
  const auto tag = vm.interner().intern(":node");
  return Value::renderMap(tag, vm.interner().intern(type), args);
}

Value nativeGroup(VM& vm, const std::vector<Value>& args) {
  auto entries = renderOptionMap(vm, ":group", {}, 0, 0);
  vm.chargeCollection(args.size());
  entries[vm.interner().intern(":children")] = Value::vectorValue(args);
  return Value::mapValue(std::move(entries));
}

Value nativeLayer(VM& vm, const std::vector<Value>& args) {
  std::size_t childStart = 0;
  auto entries = renderOptionMap(vm, ":layer", {}, 0, 0);
  if (args.size() >= 2 && args[0].kind == ValueKind::Keyword) {
    entries[keywordArg(args[0])] = args[1];
    childStart = 2;
  }
  vm.chargeCollection(args.size() - childStart);
  std::vector<Value> children(args.begin() + static_cast<std::ptrdiff_t>(childStart), args.end());
  entries[vm.interner().intern(":children")] = Value::vectorValue(std::move(children));
  return Value::mapValue(std::move(entries));
}

Value nativeParentRenderNode(VM& vm, const std::vector<Value>& args, std::string_view type) {
  std::size_t childStart = 0;
  while (childStart < args.size()) {
    if (args[childStart].kind != ValueKind::Keyword) {
      break;
    }
    if (childStart + 1 >= args.size()) {
      throw RuntimeError("render parent option is missing a value");
    }
    childStart += 2;
  }

  auto entries = renderOptionMap(vm, type, args, 0, childStart);
  vm.chargeCollection(args.size() - childStart);
  std::vector<Value> children(args.begin() + static_cast<std::ptrdiff_t>(childStart), args.end());
  entries[vm.interner().intern(":children")] = Value::vectorValue(std::move(children));
  return Value::mapValue(std::move(entries));
}

void define(VM& vm, std::string_view name, NativeFn fn, int minArgs = 0, int maxArgs = -1) {
  vm.defineGlobal(name, Value::nativeValue(vm.interner().intern(name), std::move(fn), minArgs, maxArgs));
}

} // namespace

void installClock(VM& vm, std::function<std::time_t()> now, bool utc) {
  define(vm, "time/now", [now = std::move(now), utc](VM& vm, const std::vector<Value>&) {
    const auto epoch = now();
    std::tm local{};
#ifdef _WIN32
    if ((utc ? gmtime_s(&local, &epoch) : localtime_s(&local, &epoch)) != 0)
#else
    if (!(utc ? gmtime_r(&epoch, &local) : localtime_r(&epoch, &local)))
#endif
      throw RuntimeError("unable to read local calendar time");
    std::map<StringId, Value> fields;
    const auto put = [&](const char* key, double n) {
      fields.emplace(vm.interner().intern(key), Value::numberValue(n));
    };
    put(":epoch", static_cast<double>(epoch));
    put(":year", local.tm_year + 1900);
    put(":month", local.tm_mon + 1);
    put(":day", local.tm_mday);
    put(":day-of-year", local.tm_yday + 1);
    put(":hour", local.tm_hour);
    put(":minute", local.tm_min);
    put(":second", local.tm_sec);
    return Value::mapValue(std::move(fields));
  }, 0, 0);
}

void registerCoreNatives(VM& vm) {
  installClock(vm, [] { return std::time(nullptr); });
  define(vm, "color-filter", [](VM& vm, const std::vector<Value>& args) {
    return nativeParentRenderNode(vm, args, ":color-filter");
  });
  define(vm, "+", arithmeticAdd, 0, -1);
  define(vm, "-", arithmeticSub, 1, -1);
  define(vm, "*", arithmeticMul, 0, -1);
  define(vm, "/", arithmeticDiv, 1, -1);
  define(vm, "mod", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::fmod(numberArg(args[0]), numberArg(args[1])));
  }, 2, 2);
  define(vm, "abs", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::fabs(numberArg(args[0])));
  }, 1, 1);
  define(vm, "floor", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::floor(numberArg(args[0])));
  }, 1, 1);
  define(vm, "ceil", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::ceil(numberArg(args[0])));
  }, 1, 1);
  define(vm, "round", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::round(numberArg(args[0])));
  }, 1, 1);
  define(vm, "min", [](VM&, const std::vector<Value>& args) {
    double result = numberArg(args[0]);
    for (std::size_t i = 1; i < args.size(); ++i) {
      result = std::min(result, numberArg(args[i]));
    }
    return Value::numberValue(result);
  }, 1, -1);
  define(vm, "max", [](VM&, const std::vector<Value>& args) {
    double result = numberArg(args[0]);
    for (std::size_t i = 1; i < args.size(); ++i) {
      result = std::max(result, numberArg(args[i]));
    }
    return Value::numberValue(result);
  }, 1, -1);
  define(vm, "clamp", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::clamp(numberArg(args[0]), numberArg(args[1]), numberArg(args[2])));
  }, 3, 3);
  define(vm, "lerp", [](VM&, const std::vector<Value>& args) {
    const double a = numberArg(args[0]);
    const double b = numberArg(args[1]);
    const double t = numberArg(args[2]);
    return Value::numberValue(a + (b - a) * t);
  }, 3, 3);

  define(vm, "=", equal, 0, -1);
  define(vm, "not=", notEqual, 0, -1);
  define(vm, "<", [](VM&, const std::vector<Value>& args) {
    return compareNumbers(args, std::less<double>());
  }, 0, -1);
  define(vm, "<=", [](VM&, const std::vector<Value>& args) {
    return compareNumbers(args, std::less_equal<double>());
  }, 0, -1);
  define(vm, ">", [](VM&, const std::vector<Value>& args) {
    return compareNumbers(args, std::greater<double>());
  }, 0, -1);
  define(vm, ">=", [](VM&, const std::vector<Value>& args) {
    return compareNumbers(args, std::greater_equal<double>());
  }, 0, -1);

  define(vm, "not", logicalNot, 1, 1);

  define(vm, "sin", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::sin(numberArg(args[0])));
  }, 1, 1);
  define(vm, "cos", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::cos(numberArg(args[0])));
  }, 1, 1);
  define(vm, "tan", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::tan(numberArg(args[0])));
  }, 1, 1);
  define(vm, "sqrt", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::sqrt(numberArg(args[0])));
  }, 1, 1);
  define(vm, "deg->rad", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(numberArg(args[0]) * pi / 180.0);
  }, 1, 1);
  define(vm, "rad->deg", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(numberArg(args[0]) * 180.0 / pi);
  }, 1, 1);
  define(vm, "dist", [](VM&, const std::vector<Value>& args) {
    const double dx = numberArg(args[2]) - numberArg(args[0]);
    const double dy = numberArg(args[3]) - numberArg(args[1]);
    return Value::numberValue(std::sqrt(dx * dx + dy * dy));
  }, 4, 4);
  define(vm, "angle-to", [](VM&, const std::vector<Value>& args) {
    return Value::numberValue(std::atan2(numberArg(args[3]) - numberArg(args[1]),
                                         numberArg(args[2]) - numberArg(args[0])));
  }, 4, 4);

  define(vm, "str", makeString, 0, -1);
  define(vm, "substr", nativeSubstr, 3, 3);
  define(vm, "string-length", nativeStringLength, 1, 1);

  define(vm, "get", nativeGet, 2, 3);
  define(vm, "get-in", nativeGetIn, 2, 3);
  define(vm, "assoc", nativeAssoc, 3, -1);
  define(vm, "assoc-in", nativeAssocIn, 3, 3);
  define(vm, "update", nativeUpdate, 3, -1);
  define(vm, "core/update", nativeUpdate, 3, -1);
  define(vm, "update-in", nativeUpdateIn, 3, -1);
  define(vm, "keys", nativeKeys, 1, 1);
  define(vm, "values", nativeValues, 1, 1);
  define(vm, "has?", nativeHas, 2, 2);
  define(vm, "merge", nativeMerge, 0, -1);

  define(vm, "count", nativeCount, 1, 1);
  define(vm, "empty?", nativeEmpty, 1, 1);
  define(vm, "first", nativeFirst, 1, 1);
  define(vm, "last", nativeLast, 1, 1);
  define(vm, "nth", nativeNth, 2, 3);
  define(vm, "conj", nativeConj, 2, -1);
  define(vm, "push", nativeConj, 2, -1);
  define(vm, "pop", nativePop, 1, 1);
  define(vm, "slice", nativeSlice, 3, 3);
  define(vm, "map", nativeMap, 2, 2);
  define(vm, "filter", selectItems<true>, 2, 2);
  define(vm, "remove", selectItems<false>, 2, 2);
  define(vm, "any", nativeAny, 2, 2);
  define(vm, "all", nativeAll, 2, 2);
  define(vm, "find", nativeFind, 2, 2);
  define(vm, "range", nativeRange, 1, 2);

  define(vm, "profile/status", nativeProfileStatus, 0, 0);
  define(vm, "profile/get", nativeProfileGet, 2, 2);
  define(vm, "profile/set", nativeProfileSet, 2, 2);
  define(vm, "arcade/context", nativeArcadeContext, 0, 0);
  define(vm, "arcade/complete", nativeArcadeComplete, 1, 1);
  define(vm, "random/seed", nativeSeed, 1, 1);
  define(vm, "rand", nativeRand, 0, 0);
  define(vm, "rand-int", nativeRandInt, 1, 1);
  define(vm, "rand-range", nativeRandRange, 2, 2);
  define(vm, "choose", nativeChoose, 1, 1);
  define(vm, "chance", nativeChance, 1, 1);

  define(vm, "rect-box", nativeRectBox, 4, 4);
  define(vm, "overlap?", nativeOverlap, 2, 2);
  define(vm, "point-in-rect?", nativePointInRect, 3, 3);
  define(vm, "rect-center", nativeRectCenter, 1, 1);
  define(vm, "circle-box", nativeCircleBox, 3, 3);
  define(vm, "circle-overlap?", nativeCircleOverlap, 2, 2);
  define(vm, "point-in-circle?", nativePointInCircle, 3, 3);

  define(vm, "pressed?", nativePressed, 1, 1);
  define(vm, "held?", nativeHeld, 1, 1);
  define(vm, "released?", nativeReleased, 1, 1);
  define(vm, "axis", nativeAxis, 1, 1);
  define(vm, "swipe?", nativeSwipe, 1, 1);
  define(vm, "pointer-x", nativePointerX, 0, 0);
  define(vm, "pointer-y", nativePointerY, 0, 0);
  define(vm, "pointer-pos", nativePointerPos, 0, 0);
  define(vm, "pointer-held?", nativePointerHeld, 0, 0);
  define(vm, "pointer-pressed?", nativePointerPressed, 0, 0);
  define(vm, "pointer-released?", nativePointerReleased, 0, 0);

  define(vm, "window/focused?", [](VM& vm, const std::vector<Value>&) {
    return Value::booleanValue(!vm.input() || vm.input()->windowFocused());
  }, 0, 0);
  define(vm, "window/activation-click?", [](VM& vm, const std::vector<Value>&) {
    return Value::booleanValue(vm.input() && vm.input()->activationClick());
  }, 0, 0);
  define(vm, "window/fps", nativeWindowFps, 1, 1);
  define(vm, "window/unfocused", nativeWindowUnfocused, 1, 5);
  define(vm, "haptic/play", nativeHapticPlay, 0, 3);
  define(vm, "haptic/stop", [](VM& vm, const std::vector<Value>&) {
    vm.pendingHaptic = HapticPulse{};
    return Value::nil();
  }, 0, 0);
  define(vm, "sound/play", nativeSoundPlay, 1, -1);
  define(vm, "music/play", nativeMusicPlay, 1, -1);
  define(vm, "music/stop", nativeMusicStop, 0, 0);
  define(vm, "music/set-volume", nativeMusicSetVolume, 1, 1);
  define(vm, "navigation/push", nativeNavigationPush, 1, 1);
  define(vm, "navigation/pop", nativeNavigationPop, 0, 0);

  vm.defineGlobal("empty", renderNode(vm, ":empty"));
  define(vm, "clear", nativeClear, 1, 1);
  define(vm, "group", nativeGroup, 0, -1);
  define(vm, "layer", nativeLayer, 0, -1);
  define(vm, "rect", [](VM& vm, const std::vector<Value>& args) {
    return nativeRenderOptionsOnly(vm, args, ":rect");
  }, 0, -1);
  define(vm, "circle", [](VM& vm, const std::vector<Value>& args) {
    return nativeRenderOptionsOnly(vm, args, ":circle");
  }, 0, -1);
  define(vm, "line", [](VM& vm, const std::vector<Value>& args) {
    return nativeRenderOptionsOnly(vm, args, ":line");
  }, 0, -1);
  define(vm, "sprite", [](VM& vm, const std::vector<Value>& args) {
    return nativeRenderOptionsOnly(vm, args, ":sprite");
  }, 0, -1);
  define(vm, "text", [](VM& vm, const std::vector<Value>& args) {
    return nativeRenderOptionsOnly(vm, args, ":text");
  }, 0, -1);
  define(vm, "capture-boundary", [](VM& vm, const std::vector<Value>& args) {
    if (args.empty()) return renderNode(vm, ":capture-boundary");
    if (args.size() != 2 || keywordArg(args[0]) != vm.interner().intern(":tag"))
      throw RuntimeError("capture-boundary expects no arguments or :tag value");
    return nativeRenderOptionsOnly(vm, args, ":capture-boundary");
  }, 0, 2);
  define(vm, "capture-tag", [](VM& vm, const std::vector<Value>& args) {
    const auto& state = *vm.capture;
    if (state.loaded && state.loaded == args[0].image()) return state.loadedTag;
    return state.live && state.live == args[0].image() && state.pinnedTag
        ? *state.pinnedTag : Value::nil();
  }, 1, 1);
  define(vm, "capture-supported?", [](VM& vm, const std::vector<Value>&) {
    return Value::booleanValue(vm.capture->supported);
  }, 0, 0);
  define(vm, "capture-frame", [](VM& vm, const std::vector<Value>&) {
    auto& state = *vm.capture;
    state.error = state.live ? ":busy" : state.presented < 0 ? state.unavailable : nullptr;
    if (state.error) return Value::nil();
    state.pinned = state.presented;
    state.pinnedTag = state.presentedTag;
    return Value::imageValue(state.live = std::make_shared<ImageHandle>());
  }, 0, 0);
  define(vm, "capture-error", [](VM& vm, const std::vector<Value>&) {
    auto error = vm.capture->error;
    return error ? Value::keywordValue(vm.interner().intern(error)) : Value::nil();
  }, 0, 0);
  define(vm, "image-valid?", [](VM& vm, const std::vector<Value>& args) {
    return Value::booleanValue(args[0].image() && (args[0].image() == vm.capture->live ||
                                                  args[0].image() == vm.capture->loaded ||
                                                  vm.capture->previews.contains(args[0].image())));
  }, 1, 1);
  define(vm, "image-release!", [](VM& vm, const std::vector<Value>& args) {
    auto& state = *vm.capture;
    if (state.previews.erase(args[0].image())) return Value::booleanValue(true);
    if (args[0].image() && args[0].image() == state.loaded) {
      state.loaded.reset();
      state.loadedTag = {};
      state.pixels = {};
      return Value::booleanValue(true);
    }
    if (!args[0].image() || args[0].image() != state.live) return Value::booleanValue(false);
    state.live.reset();
    state.pinned = -1;
    state.pinnedTag.reset();
    return Value::booleanValue(true);
  }, 1, 1);
  auto token = [](const Value& v) -> unsigned {
    return v.kind == ValueKind::Number && v.number >= 0 && v.number < UINT32_MAX &&
           v.number == std::floor(v.number) ? unsigned(v.number) : UINT32_MAX;
  };
  auto route = [](VM& vm, const Value& v) {
    auto name = vm.interner().resolve(keywordArg(v));
    return name == ":file" ? media::File : name == ":share" ? media::Share : media::None;
  };
  define(vm, "png-prepare", [](VM& vm, const std::vector<Value>& args) {
    auto& state = *vm.capture;
    auto scale = numberArg(args[1]);
    profile::Pixels source;
    if (state.read && args[0].image()) {
      try { source = state.read(args[0].image()); }
      catch (const std::exception&) { source = {}; }
    }
    return Value::numberValue(state.png.prepare(std::move(source), scale));
  }, 2, 2);
  define(vm, "png-status", [token](VM& vm, const std::vector<Value>& args) {
    constexpr const char* names[] = {":preparing", ":ready", ":busy", ":cancelled", ":unsupported",
                                     ":failed", ":handed-off", ":exported", ":stale"};
    auto status = vm.capture->png.status(token(args[0]));
    return Value::keywordValue(vm.interner().intern(names[int(status)]));
  }, 1, 1);
  define(vm, "png-capable?", [token, route](VM& vm, const std::vector<Value>& args) {
    return Value::booleanValue(vm.capture->png.capable(token(args[0]), route(vm, args[1])));
  }, 2, 2);
  define(vm, "png-control!", [token, route](VM& vm, const std::vector<Value>& args) {
    return Value::booleanValue(vm.capture->png.arm(token(args[0]), {route(vm, args[1]),
        numberArg(args[2]), numberArg(args[3]), numberArg(args[4]), numberArg(args[5])}));
  }, 6, 6);
  define(vm, "png-release!", [token](VM& vm, const std::vector<Value>& args) {
    return Value::booleanValue(vm.capture->png.release(token(args[0])));
  }, 1, 1);
  define(vm, "draw-image", [](VM& vm, const std::vector<Value>& args) {
    auto entries = renderOptionMap(vm, ":draw-image", args, 1, args.size());
    entries[vm.interner().intern(":handle")] = args[0];
    return Value::mapValue(std::move(entries));
  }, 1, -1);
  auto operation = [&](const char* name, const char* op, int arity) {
    define(vm, name, [op](VM& vm, const std::vector<Value>& args) {
      auto& state = *vm.capture;
      if (!state.store) return Value::nil();
      return state.store->request(op, args, state.read);
    }, arity, arity);
  };
  define(vm, "image-save!", [](VM& vm, const std::vector<Value>& args) {
    if (args.size() != 1 && (args.size() != 3 || keywordArg(args[1]) != vm.interner().intern(":tag")))
      throw RuntimeError("image-save! expects a handle and optional :tag value");
    auto& state = *vm.capture;
    if (!state.store) return Value::nil();
    return state.store->request("save", args, state.read);
  }, 1, 3);
  operation("image-preview", "preview", 3);
  operation("image-load", "load", 1);
  operation("image-delete!", "delete", 1);
  operation("image-list", "list", 0);
  operation("image-manifest", "manifest", 0);
  operation("image-manifest-set!", "set", 1);
  operation("image-collect!", "collect", 0);
  define(vm, "image-result", [](VM& vm, const std::vector<Value>& args) {
    auto& state = *vm.capture;
    auto& names = vm.interner();
    if (!state.store || args[0].kind == ValueKind::Nil)
      return Value::mapValue(makeMap(vm, {{":status", Value::keywordValue(names.intern(":error"))},
                                          {":error", Value::keywordValue(names.intern(":unavailable"))}}));
    return state.store->result(args[0], names, [&](profile::Pixels pixels, Value tag) {
      if (state.loaded) return Value::nil();
      state.pixels = std::move(pixels);
      state.loadedTag = std::move(tag);
      return Value::imageValue(state.loaded = std::make_shared<ImageHandle>());
    }, [&](profile::Pixels pixels) {
      if (state.previews.size() >= 8) return Value::nil();
      Value result = Value::imageValue(std::make_shared<ImageHandle>());
      state.previews.emplace(result.image(), std::move(pixels));
      return result;
    });
  }, 1, 1);
  define(vm, "lighting", [](VM& vm, const std::vector<Value>& args) {
    return nativeParentRenderNode(vm, args, ":lighting");
  }, 0, -1);
  define(vm, "point-light", [](VM& vm, const std::vector<Value>& args) {
    return nativeRenderOptionsOnly(vm, args, ":point-light");
  }, 0, -1);
  define(vm, "glow", [](VM& vm, const std::vector<Value>& args) {
    return nativeRenderOptionsOnly(vm, args, ":glow");
  }, 0, -1);
  define(vm, "camera", [](VM& vm, const std::vector<Value>& args) {
    return nativeParentRenderNode(vm, args, ":camera");
  }, 0, -1);
  define(vm, "transform", [](VM& vm, const std::vector<Value>& args) {
    return nativeParentRenderNode(vm, args, ":transform");
  }, 0, -1);
}

} // namespace glyph::script
