#include "script/FunctionProfile.h"
#include "script/VM.h"

#include "script/Error.h"
#include "script/Lexer.h"
#include "script/Native.h"
#include "script/Parser.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <unordered_set>
#include <sstream>
#include <cstdlib>

namespace glyph::script {

VM::VM() : globals_(std::make_shared<Env>()) {
  const char* strict = std::getenv("GLYPH_STRICT_DISPATCH");
  if (strict && std::string_view(strict) == "1") dispatchMode_ = DispatchMode::Strict;
  const char* seed = std::getenv("GLYPH_RANDOM_SEED");
  seedRandom(seed ? static_cast<std::uint32_t>(std::strtoul(seed, nullptr, 10)) : std::random_device{}());
  registerCoreNatives(*this);
}
// Top-level functions capture globals, whose bindings own those functions.
// Break that ownership cycle when unloading a cabinet or replacing its VM.
void VM::unload() {
  if (!globals_) return;
  globals_->bindings.clear();
  for (const auto& weak : candidates_)
    if (auto env = weak.lock()) {
      env->names.clear();
      env->values.clear();
    }
}
VM::~VM() { unload(); }
VM& VM::operator=(VM&& other) noexcept {
  if (this == &other) return *this;
  unload();
  limits = other.limits;
  candidates_ = std::move(other.candidates_);
  programCache_ = other.programCache_;
  capture = std::move(other.capture);
  colorMaps = std::move(other.colorMaps);
  resourceFrame = other.resourceFrame;
  profile_=other.profile_;
  foregroundFps = other.foregroundFps;
  unfocusedPolicy = other.unfocusedPolicy;
  pendingHaptic = other.pendingHaptic;
  random_=std::move(other.random_);
  interner_=std::move(other.interner_);
  globals_=std::move(other.globals_);
  dispatchMode_ = other.dispatchMode_;
  nativeFallbacks_=std::move(other.nativeFallbacks_);
  warnedFallbacks_ = std::move(other.warnedFallbacks_);
  input_=other.input_; audio_=other.audio_; navigation_=other.navigation_;
  return *this;
}

void VM::seedRandom(std::uint32_t seed) { random_.seed(seed); }
double VM::randomUnit() { return static_cast<double>(random_()) / 4294967296.0; }
std::uint32_t VM::randomIndex(std::uint32_t bound) {
  if (!bound) throw RuntimeError("random bound must be positive");
  const std::uint32_t threshold = static_cast<std::uint32_t>(-bound) % bound;
  std::uint32_t value;
  do { value = random_(); } while (value < threshold);
  return value % bound;
}

namespace {

// Expand parsed top-level forms before evaluation. Each file keeps its own spans,
// while all forms share the same interner and global environment.
struct SourceLoader {
  StringInterner& interner;
  const VM::SourceReader& read;
  std::unordered_set<std::string> active;
  std::unordered_set<std::string> loaded;
  std::vector<AstPtr> program;

  VM::ParsedProgram* cache;

  void append(std::string_view source, const std::string& file) {
    if (cache) cache->sources.emplace_back(file, source);
    active.insert(file);
    std::vector<Token> tokens;
    try {
      tokens = Lexer(source).lex();
    } catch (const ParseError& error) {
      throw ParseError(file + ": " + error.what());
    }
    auto forms = Parser(std::move(tokens), interner, file).parseProgram();
    for (const auto& form : forms) {
      const auto& args = form->children;
      if (form->kind != AstKind::List || args.empty() || args[0]->kind != AstKind::Symbol ||
          interner.resolve(args[0]->id) != "include") {
        program.push_back(form);
        continue;
      }
      const auto where = file + ":" + std::to_string(form->span.line) + ": ";
      if (args.size() != 2 || args[1]->kind != AstKind::String)
        throw ParseError(where + "include expects one literal .glyph path");
      const auto& name = args[1]->text;
      const std::filesystem::path target(name);
      const auto path = (std::filesystem::path(file).parent_path() / target).lexically_normal();
      if (name.find_first_of("\\:") != std::string::npos || name.find(char(0)) != std::string::npos ||
          target.has_root_path() || path.extension() != ".glyph" || *path.begin() == "..")
        throw ParseError(where + "invalid include path: " + name);
      const auto key = path.generic_string();
      if (active.contains(key)) throw ParseError(where + "include cycle through " + key);
      if (loaded.contains(key)) continue;
      if (!read) throw ParseError(where + "include requires a file source");
      if (active.size() >= 128) throw ParseError(where + "include nesting too deep");
      const auto text = read(key);
      if (!text) throw ParseError(where + "unable to open " + key);
      append(*text, key);
    }
    active.erase(file);
    loaded.insert(file);
  }
};

} // namespace

Value VM::evalSource(std::string_view source, std::string file, const SourceReader& read) {
  runtime::StorageScope storage(runtime::Storage::Program);
  auto* cache = programCache_;
  if (cache) {
    // Parsed symbol IDs depend on the exact order of native registrations.
    // Check the whole include graph too, even when the entry is unchanged.
    std::unique_lock lock(cache->mutex);
    auto entry = cache->entry;
    if (entry) {
      // Validate and execute hits independently on each worker. Keep the
      // snapshot alive even if another worker loads a different game.
      lock.unlock();
      const auto& files = entry->sources;
      if (files.front().first == file && files.front().second == source &&
          interner_.sameIds(entry->before) &&
          std::all_of(files.begin() + 1, files.end(), [&](const auto& sourceFile) {
            return read && read(sourceFile.first) == sourceFile.second;
          })) {
        interner_ = entry->after;
        return evalProgram(entry->program);
      }
      lock.lock();
    }
    auto next = std::make_shared<ParsedProgram>();
    next->before = interner_;
    SourceLoader loader{interner_, read, {}, {}, {}, next.get()};
    loader.append(source, file);
    next->after = interner_;
    next->program = std::move(loader.program);
    cache->entry = next;
    lock.unlock();
    return evalProgram(next->program);
  }
  SourceLoader loader{interner_, read, {}, {}, {}, nullptr};
  loader.append(source, file);
  return evalProgram(loader.program);
}

Value VM::evalProgram(const std::vector<AstPtr>& program) {
  runtime::StorageScope storage(runtime::Storage::Values);
  Value result = Value::nil();
  for (const auto& expr : program) {
    try {
      result = eval(expr, globals_);
      collectCycles();
    } catch (const RuntimeError& error) {
      collectCycles();
      throw RuntimeError(*expr->span.file + ":" + std::to_string(expr->span.line) + ": " + error.what());
    }
  }
  return result;
}

Value VM::resolveSymbol(StringId id, const Env& env) const {
  if (auto value = env.lookup(id)) return std::move(*value);
  throw RuntimeError("undefined symbol: " + std::string(interner_.resolve(id)));
}

// Nested callbacks must share the caller's budget, including calls from natives.
VM::Evaluation::Evaluation(VM& owner) : vm(owner), depth(vm.depth_), calls(vm.calls_) {
  if (!depth) {
    vm.stepsLeft_ = vm.limits.steps;
    vm.slotsLeft_ = vm.limits.slots;
  }
  vm.enterStep();
}

void VM::enterStep() {
  if (depth_ >= limits.depth) throw RuntimeError("evaluation depth limit exceeded");
  if (!stepsLeft_) throw RuntimeError("evaluation step limit exceeded");
  --stepsLeft_;
  ++depth_;
}

void VM::chargeCollection(std::size_t count) {
  if (count > limits.collection) throw RuntimeError("collection size limit exceeded");
  if (count > slotsLeft_) throw RuntimeError("collection allocation budget exceeded");
  slotsLeft_ -= count;
}

Value VM::eval(const AstPtr& node, const std::shared_ptr<Env>& env) {
  Evaluation evaluation(*this);
  return evalBody(node, env);
}

// All exceptions propagate to a public eval/call boundary, which restores
// both depths even if a native catches and resumes. Avoid a cleanup landing
// pad per expression on Emscripten's JS-based exception path.
Value VM::evalStep(const AstPtr& node, const std::shared_ptr<Env>& env) {
  enterStep();
  auto result = evalBody(node, env);
  --depth_;
  return result;
}

Value VM::evalBody(const AstPtr& node, const std::shared_ptr<Env>& env) {
  switch (node->kind) {
  case AstKind::Constant:
    return *node->constant;
  case AstKind::Nil:
    return Value::nil();
  case AstKind::Bool:
    return Value::booleanValue(node->boolean);
  case AstKind::Number:
    return Value::numberValue(node->number);
  case AstKind::String:
    return Value::stringValue(node->text);
  case AstKind::Keyword:
    return Value::keywordValue(node->id);
  case AstKind::Symbol:
    return resolveSymbol(node->id, *env);
  case AstKind::Vector: {
    chargeCollection(node->children.size());
    std::vector<Value> values;
    values.reserve(node->children.size());
    for (const auto& child : node->children) {
      values.push_back(evalStep(child, env));
    }
    return Value::vectorValue(std::move(values));
  }
  case AstKind::Map: {
    chargeCollection(node->entries.size());
    std::map<StringId, Value> values;
    for (const auto& [keyNode, valueNode] : node->entries) {
      const Value key = evalStep(keyNode, env);
      if (key.kind != ValueKind::Keyword) {
        throw RuntimeError("map keys must be keywords in v0.1");
      }
      values[key.id] = evalStep(valueNode, env);
    }
    return Value::mapValue(std::move(values));
  }
  case AstKind::List:
    return evalList(node, env);
  }

  return Value::nil();
}

void VM::defineGlobal(std::string_view name, Value value) {
  const StringId id = interner_.intern(name);
  if (value.kind == ValueKind::NativeFunction) {
    nativeFallbacks_[id] = value;
  }
  globals_->define(id, std::move(value));
}

void VM::defineGlobal(StringId name, Value value) {
  if (value.kind == ValueKind::NativeFunction) {
    nativeFallbacks_[name] = value;
  }
  globals_->define(name, std::move(value));
}

StringInterner& VM::interner() { return interner_; }

const StringInterner& VM::interner() const { return interner_; }

std::shared_ptr<Env> VM::globals() const { return globals_; }

void VM::setInputSystem(const glyph::input::InputSystem* input) { input_ = input; }

const glyph::input::InputSystem* VM::input() const { return input_; }

void VM::setAudioSystem(glyph::audio::AudioSystem* audio) { audio_ = audio; }

glyph::audio::AudioSystem* VM::audio() const { return audio_; }

void VM::setNavigationSystem(glyph::game::NavigationSystem* navigation) { navigation_ = navigation; }

glyph::game::NavigationSystem* VM::navigation() const { return navigation_; }

Value VM::evalList(const AstPtr& node, const std::shared_ptr<Env>& env) {
  if (node->children.empty()) {
    return Value::nil();
  }

  const AstPtr& head = node->children[0];
  switch (node->form) {
  case Form::Def: return evalDef(node, env);
  case Form::Defn: return evalDefn(node, env);
  case Form::Fn: return evalFn(node, env);
  case Form::Let: return evalLet(node, env);
  case Form::If: return evalIf(node, env);
  case Form::Cond: return evalCond(node, env);
  case Form::Case: return evalCase(node, env);
  case Form::Do: return evalDo(node, env);
  case Form::For: return evalFor(node, env);
  case Form::And: return evalAnd(node, env);
  case Form::Or: return evalOr(node, env);
  case Form::Game: return evalGame(node, env);
  case Form::Call: break;
  }

  if (head->kind == AstKind::Keyword && node->children.size() == 2) {
    const auto& argument = node->children[1];
    auto lookup = [&](const Value& target) {
      if (target.kind != ValueKind::Map) throw RuntimeError("keyword call expects a map and optional fallback");
      const auto* found = target.field(head->id);
      return found ? *found : Value::nil();
    };
    if (argument->kind == AstKind::Symbol) return lookup(resolveSymbol(argument->id, *env));
    return lookup(evalStep(argument, env));
  }

  // Take an owning copy before argument evaluation can redefine the callee.
  Value callee = head->kind == AstKind::Symbol ? resolveSymbol(head->id, *env) : evalStep(head, env);
  std::vector<Value> args;
  if (!arguments_.empty()) {
    args = std::move(arguments_.back());
    arguments_.pop_back();
  }
  if (args.capacity() < node->children.size() - 1) {
    runtime::StorageScope buffers(runtime::Storage::Temporary);
    args.reserve(node->children.size() - 1);
  }
  for (std::size_t i = 1; i < node->children.size(); ++i) {
    const auto& argument = node->children[i];
    switch (argument->kind) {
    case AstKind::Symbol: args.push_back(resolveSymbol(argument->id, *env)); break;
    case AstKind::Keyword: args.push_back(Value::keywordValue(argument->id)); break;
    case AstKind::Number: args.push_back(Value::numberValue(argument->number)); break;
    default: args.push_back(evalStep(argument, env)); break;
    }
  }

  if (dispatchMode_ == DispatchMode::Legacy && head->kind == AstKind::Symbol &&
      callee.kind == ValueKind::Function &&
      callee.function()->code->params.size() != args.size()) {
    auto fallback = nativeFallbacks_.find(head->id);
    if (fallback != nativeFallbacks_.end()) {
      if (warnedFallbacks_.insert(head->id).second) {
        const auto name = interner_.resolve(head->id);
        std::ostringstream warning;
        warning << *head->span.file << ':' << head->span.line
                << ": legacy dispatch retried native " << name << " after an argument count mismatch. ";
        if (name == "update") warning << "Use core/update for map updates.";
        else warning << "Rename the script binding or alias the native before shadowing it.";
        std::cerr << warning.str() + '\n';
      }
      callee = fallback->second;
    }
  }

  Value result = invoke(callee, args);
  if (args.capacity() <= 64 && arguments_.size() < 128) {
    args.clear();
    arguments_.push_back(std::move(args));
  }
  return result;
}

// Only definitions and sequential let bindings can close a back edge.
// Arguments and loop items are evaluated before their fresh frame exists.
void VM::bind(const std::shared_ptr<Env>& env, StringId name, Value value) {
  if (env->parent && value.hasFunction_ &&
      (!value.function() || value.function()->closure != env)) {
    candidates_.push_back(env);
  }
  env->define(name, std::move(value));
}

Value VM::evalDef(const AstPtr& node, const std::shared_ptr<Env>& env) {
  if (node->children.size() != 3 || node->children[1]->kind != AstKind::Symbol) {
    throw RuntimeError("def expects a symbol and a value");
  }

  Value value = evalStep(node->children[2], env);
  bind(env, node->children[1]->id, value);
  return value;
}

Value VM::evalDefn(const AstPtr& node, const std::shared_ptr<Env>& env) {
  if (node->children.size() < 4 || node->children[1]->kind != AstKind::Symbol) {
    throw RuntimeError("defn expects a name, parameter vector, and body");
  }

  auto params = readParamList(node->children[2], "defn");
  std::vector<AstPtr> body(node->children.begin() + 3, node->children.end());
  Value function = Value::functionValue(std::move(params), std::move(body), env, node->span, node->children[1]->id);
  env->define(node->children[1]->id, function);
  return function;
}

Value VM::evalFn(const AstPtr& node, const std::shared_ptr<Env>& env) {
  if (node->children.size() < 3) {
    throw RuntimeError("fn expects a parameter vector and body");
  }

  auto params = readParamList(node->children[1], "fn");
  std::vector<AstPtr> body(node->children.begin() + 2, node->children.end());
  return Value::functionValue(std::move(params), std::move(body), env, node->span);
}

std::shared_ptr<Env> VM::acquireScope(const std::shared_ptr<Env>& parent) {
  if (scopes_.empty()) {
    runtime::StorageScope storage(runtime::Storage::Environments);
    return std::make_shared<Env>(parent);
  }
  auto scope = std::move(scopes_.back());
  scopes_.pop_back();
  scope->parent = parent;
  return scope;
}

void VM::releaseScope(std::shared_ptr<Env>& scope) {
  if (scope.use_count() != 1) return;
  scope->parent.reset();
  scope->localMask = 0;
  scope->names.clear();
  scope->values.clear();
  if (scopes_.size() < 128 && scope->values.capacity() <= 64)
    scopes_.push_back(std::move(scope));
}

Value VM::evalLet(const AstPtr& node, const std::shared_ptr<Env>& env) {
  if (node->children.size() < 3 || node->children[1]->kind != AstKind::Vector) {
    throw RuntimeError("let expects a binding vector and body");
  }

  const auto& bindings = node->children[1]->children;
  if (bindings.size() % 2 != 0) {
    throw RuntimeError("let binding vector must contain symbol/value pairs");
  }

  auto local = acquireScope(env);
  for (std::size_t i = 0; i < bindings.size(); i += 2) {
    if (bindings[i]->kind != AstKind::Symbol) {
      throw RuntimeError("let binding names must be symbols");
    }
    bind(local, bindings[i]->id, evalStep(bindings[i + 1], local));
  }

  Value result = Value::nil();
  for (std::size_t i = 2; i < node->children.size(); ++i) {
    result = evalStep(node->children[i], local);
  }
  releaseScope(local);
  return result;
}

Value VM::evalIf(const AstPtr& node, const std::shared_ptr<Env>& env) {
  if (node->children.size() < 3 || node->children.size() > 4) {
    throw RuntimeError("if expects condition, then branch, and optional else branch");
  }

  if (isTruthy(evalStep(node->children[1], env))) {
    return evalStep(node->children[2], env);
  }
  if (node->children.size() == 4) {
    return evalStep(node->children[3], env);
  }
  return Value::nil();
}

Value VM::evalCond(const AstPtr& node, const std::shared_ptr<Env>& env) {
  if ((node->children.size() - 1) % 2 != 0) {
    throw RuntimeError("cond expects test/expression pairs");
  }

  for (std::size_t i = 1; i < node->children.size(); i += 2) {
    if (isSymbolNamed(node->children[i], "else") || isTruthy(evalStep(node->children[i], env))) {
      return evalStep(node->children[i + 1], env);
    }
  }
  return Value::nil();
}

Value VM::evalCase(const AstPtr& node, const std::shared_ptr<Env>& env) {
  if (node->children.size() < 4 || (node->children.size() - 2) % 2 != 0) {
    throw RuntimeError("case expects a value followed by match/expression pairs");
  }

  const Value target = evalStep(node->children[1], env);
  for (std::size_t i = 2; i < node->children.size(); i += 2) {
    if (isSymbolNamed(node->children[i], "else")) {
      return evalStep(node->children[i + 1], env);
    }
    if (valueEquals(target, evalStep(node->children[i], env))) {
      return evalStep(node->children[i + 1], env);
    }
  }
  return Value::nil();
}

Value VM::evalDo(const AstPtr& node, const std::shared_ptr<Env>& env) {
  Value result = Value::nil();
  for (std::size_t i = 1; i < node->children.size(); ++i) {
    result = evalStep(node->children[i], env);
  }
  return result;
}

Value VM::evalFor(const AstPtr& node, const std::shared_ptr<Env>& env) {
  if (node->children.size() < 3 || node->children[1]->kind != AstKind::Vector ||
      node->children[1]->children.size() != 2 ||
      node->children[1]->children[0]->kind != AstKind::Symbol) {
    throw RuntimeError("for expects [name collection] and body");
  }

  const StringId itemName = node->children[1]->children[0]->id;
  const Value collection = evalStep(node->children[1]->children[1], env);
  if (collection.kind != ValueKind::Vector) {
    throw RuntimeError("for collection must be a vector");
  }

  std::vector<Value> results;
  chargeCollection(collection.vector()->size());
  results.reserve(collection.vector()->size());
  for (const auto& item : *collection.vector()) {
    auto local = acquireScope(env);
    local->define(itemName, item);
    Value result = Value::nil();
    for (std::size_t i = 2; i < node->children.size(); ++i) {
      result = evalStep(node->children[i], local);
    }
    releaseScope(local);
    results.push_back(std::move(result));
  }
  return Value::vectorValue(std::move(results));
}

Value VM::evalAnd(const AstPtr& node, const std::shared_ptr<Env>& env) {
  Value result = Value::booleanValue(true);
  for (std::size_t i = 1; i < node->children.size(); ++i) {
    result = evalStep(node->children[i], env);
    if (!isTruthy(result)) {
      return result;
    }
  }
  return result;
}

Value VM::evalOr(const AstPtr& node, const std::shared_ptr<Env>& env) {
  for (std::size_t i = 1; i < node->children.size(); ++i) {
    Value result = evalStep(node->children[i], env);
    if (isTruthy(result)) {
      return result;
    }
  }
  return Value::nil();
}

Value VM::evalGame(const AstPtr& node, const std::shared_ptr<Env>& env) {
  if (node->children.size() < 2 || node->children[1]->kind != AstKind::Symbol) {
    throw RuntimeError("game expects a symbolic game id");
  }
  if ((node->children.size() - 2) % 2 != 0) {
    throw RuntimeError("game expects keyword/value metadata pairs");
  }

  std::map<StringId, Value> metadata;
  const std::string id = symbolName(node->children[1]);
  metadata[interner_.intern(":id")] = Value::keywordValue(interner_.intern(":" + id));

  for (std::size_t i = 2; i < node->children.size(); i += 2) {
    const AstPtr& key = node->children[i];
    const AstPtr& valueNode = node->children[i + 1];
    if (key->kind != AstKind::Keyword) {
      throw RuntimeError("game metadata keys must be keywords");
    }

    if (valueNode->kind == AstKind::Symbol) {
      metadata[key->id] =
          Value::keywordValue(interner_.intern(":" + std::string(interner_.resolve(valueNode->id))));
    } else {
      metadata[key->id] = evalStep(valueNode, env);
    }
  }

  Value game = Value::mapValue(std::move(metadata));
  defineGlobal("__game__", game);
  return game;
}

Value VM::call(Value callee, const std::vector<Value>& args) {
  runtime::StorageScope storage(runtime::Storage::Values);
  Evaluation evaluation(*this);
  if (depth_ > 1) return invoke(callee, args);
  try {
    auto result = invoke(callee, args);
    collectCycles();
    return result;
  } catch (const RuntimeError&) {
    collectCycles();
    throw;
  }
}

Value VM::invoke(const Value& callee, const std::vector<Value>& args) {
  if (FunctionProfile::sessions.load(std::memory_order_relaxed) && FunctionProfile::active &&
      (callee.function() || callee.native())) {
    FunctionProfile::Call call(*FunctionProfile::active, callee, interner_);
    return dispatch(callee, args);
  }
  return dispatch(callee, args);
}

Value VM::dispatch(const Value& callee, const std::vector<Value>& args) {
  if (callee.kind == ValueKind::Keyword) {
    if (args.empty() || args.size() > 2 || args[0].kind != ValueKind::Map) {
      throw RuntimeError("keyword call expects a map and optional fallback");
    }
    if (const auto* found = args[0].field(callee.id)) return *found;
    return args.size() == 2 ? args[1] : Value::nil();
  }

  if (callee.kind == ValueKind::NativeFunction) {
    const auto& native = *callee.native();
    if (static_cast<int>(args.size()) < native.minArgs ||
        (native.maxArgs >= 0 && static_cast<int>(args.size()) > native.maxArgs)) {
      throw RuntimeError("native function received the wrong number of arguments");
    }
    return native.fn(*this, args);
  }

  if (callee.kind == ValueKind::Function) {
    const auto& function = *callee.function();
    if (function.code->params.size() != args.size()) {
      throw RuntimeError("function received the wrong number of arguments");
    }

    if (calls_ >= limits.calls) throw RuntimeError("script call depth limit exceeded");
    ++calls_;
    auto local = acquireScope(function.closure);
    for (std::size_t i = 0; i < args.size(); ++i) {
      local->define(function.code->params[i], args[i]);
    }

    Value result = Value::nil();
    for (const auto& expr : function.code->body) {
      result = evalStep(expr, local);
    }
    --calls_;
    releaseScope(local);
    return result;
  }

  throw RuntimeError("value is not callable");
}

std::vector<StringId> VM::readParamList(const AstPtr& node, std::string_view formName) {
  if (node->kind != AstKind::Vector) {
    throw RuntimeError(std::string(formName) + " expects a parameter vector");
  }

  std::vector<StringId> params;
  params.reserve(node->children.size());
  for (const auto& param : node->children) {
    if (param->kind != AstKind::Symbol) {
      throw RuntimeError(std::string(formName) + " parameters must be symbols");
    }
    params.push_back(param->id);
  }
  return params;
}

bool VM::isSymbolNamed(const AstPtr& node, std::string_view name) const {
  return node->kind == AstKind::Symbol && interner_.resolve(node->id) == name;
}

std::string VM::symbolName(const AstPtr& node) const {
  return std::string(interner_.resolve(node->id));
}

} // namespace glyph::script
