#include "app/TestRunner.h"
#include "app/Benchmark.h"
#include <csignal>

#include "runtime/RuntimeShell.h"
#include "script/Error.h"
#include "script/Native.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <future>
#include <thread>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <random>
#include <set>
#include <sstream>

namespace glyph {
namespace {
namespace fs = std::filesystem;
using script::RuntimeError;
using script::Value;
using script::ValueKind;
using script::VM;
using Args = std::vector<Value>;

const std::string& stringArg(const Value& value) {
  if (value.kind != ValueKind::String || value.text.empty()) throw RuntimeError("expected nonempty string");
  return value.text;
}

const Args& vectorArg(const Value& value) {
  if (!value.vector()) throw RuntimeError("expected vector");
  return *value.vector();
}

std::string keyword(const Value& value, const StringInterner& names) {
  if (value.kind != ValueKind::Keyword) throw RuntimeError("expected keyword");
  return std::string(names.resolve(value.id));
}

std::uint32_t countArg(const Value& value) {
  if (value.kind != ValueKind::Number || value.number < 0 ||
      value.number > UINT32_MAX || std::floor(value.number) != value.number)
    throw RuntimeError("expected unsigned 32-bit integer");
  return static_cast<std::uint32_t>(value.number);
}

float numberArg(const Value& value) {
  if (value.kind != ValueKind::Number || !std::isfinite(value.number) ||
      std::abs(value.number) > std::numeric_limits<float>::max())
    throw RuntimeError("expected finite number in float range");
  return static_cast<float>(value.number);
}

// Each step advances one simulation tick unless it explicitly specifies a duration.
void event(runtime::RuntimeShell& game, const Args& step, const StringInterner& names) {
  if (step.empty()) throw RuntimeError("empty input step");
  const auto op = keyword(step.front(), names);
  if ((op == ":press" || op == ":release") && step.size() == 2) {
    game.setActionDown(keyword(step[1], names), op == ":press");
  } else if (op == ":axis" && step.size() == 3) {
    game.setAxis(keyword(step[1], names), numberArg(step[2]));
  } else if ((op == ":down" || op == ":move" || op == ":up") && step.size() == 3) {
    Vec2 position{numberArg(step[1]), numberArg(step[2])};
    if (op == ":move") game.setPointerPosition(position);
    else game.setPointerDown(op == ":down", position);
  } else if (op == ":cancel" && step.size() == 1) {
    game.input().cancelPointer();
  } else {
    throw RuntimeError("invalid input event " + op);
  }
}

volatile std::sig_atomic_t cancelled = 0;
void interruptBenchmark(int) { cancelled = 1; }

struct Benchmark : BenchmarkReport {
  fs::path directory;
  Benchmark() {
    std::random_device random;
    for (int i = 0; i < 16; ++i) {
      auto candidate = fs::temp_directory_path() / ("glyph-benchmark-" + std::to_string(random()));
      if (fs::create_directory(candidate)) {
        directory = candidate;
        return;
      }
    }
    throw RuntimeError("cannot create temporary benchmark profile");
  }
  ~Benchmark() {
    std::error_code ignored;
    fs::remove_all(directory, ignored);
  }
};

struct Session {
  Benchmark* benchmark = nullptr;
  void drain(BenchmarkDisplay* display = nullptr) {
    auto& audio = game.host().audio();
    if (benchmark) {
      benchmark->audio += audio.commands().size();
      game.host().vm().pendingHaptic.reset();
    }
    if (display && !audio.commands().empty()) display->audio(game.host());
    audio.flush();
  }

  explicit Session(VM::ProgramCache& cache) : cache(cache) {}
  VM::ProgramCache& cache;
  std::uint64_t tick = 0;
  std::uint32_t seed = 1;
  static constexpr std::uint32_t defaultEpoch = 946684800;
  std::uint32_t epoch = defaultEpoch; // 2000-01-01 UTC
  runtime::RuntimeShell game;
  render::FrameCommands frameCommands;

  std::time_t now() const { return static_cast<std::time_t>(epoch + tick / 60); }

  void configure(VM& vm) {
    vm.setProgramCache(&cache);
    vm.seedRandom(seed);
    script::installClock(vm, [this] { return now(); }, true);
  }

  void start(const fs::path& file, const Value& options, StringInterner& names) {
    if (!options.map()) throw RuntimeError("test/start options must be a map");
    fs::path fixture;
    Value initial;
    auto save = std::make_shared<profile::ProfileStore>();
    for (const auto& [key, value] : *options.map()) {
      const auto option = names.resolve(key);
      if (option == ":seed") seed = countArg(value);
      else if (option == ":epoch") epoch = countArg(value);
      else if (option == ":profile" && value.map()) {
        initial = value;
      } else if (benchmark && option == ":fixture") {
        fixture = file.parent_path() / stringArg(value);
      } else {
        throw RuntimeError("invalid test/start option " + std::string(option));
      }
    }
    game.setVMInitializer([this](VM& vm) { configure(vm); });
    if (benchmark) {
      const auto path = benchmark->directory / "profile.glyphdata";
      if (!fixture.empty()) {
        if (initial.map()) throw RuntimeError("choose either :profile or :fixture");
        fs::copy_file(fixture, path);
        if (fs::exists(fixture.string() + ".bak"))
          fs::copy_file(fixture.string() + ".bak", path.string() + ".bak");
      }
      // Discover identity in memory before evaluating initial state against the copy.
      runtime::RuntimeShell probe;
      probe.setVMInitializer([this](VM& vm) { configure(vm); });
      probe.loadGameBundle(file);
      const auto& def = probe.host().definition();
      if (def.profileSchema)
        save = std::make_shared<profile::ProfileStore>(
            path, std::string(probe.host().vm().interner().resolve(def.id)), def.profileSchema);
      else save = std::make_shared<profile::ProfileStore>(path);
      if (save->status() == profile::Status::Unavailable) throw RuntimeError("profile unavailable");
    }
    if (initial.map()) {
      for (const auto& [id, item] : *initial.map()) {
        if (!save->set(std::string(names.resolve(id)), item, names))
          throw RuntimeError("could not initialize test profile: " + save->error());
      }
    }
    game.setProfile(std::move(save));
    game.loadGameBundle(file);
    if (benchmark) drain();
  }

  // Glyph collections are immutable. Keep one snapshot alive so unchanged
  // fields can share their translated values without relying on raw addresses.
  Value previousState;
  Value previousResult;

  Value state(StringInterner& names) {
    auto& host = game.host();
    const auto& current = host.state();
    const auto& source = host.vm().interner();
    if (!current.map()) return script::remapValue(current, source, names);
    if (current.map() == previousState.map()) return previousResult;

    std::map<StringId, Value> fields;
    for (const auto& [key, item] : *current.map()) {
      if (previousState.map() && (item.map() || item.vector())) {
        auto old = previousState.map()->find(key);
        if (old != previousState.map()->end() && old->second.map() == item.map() &&
            old->second.vector() == item.vector()) {
          const auto id = names.intern(source.resolve(key));
          fields.emplace(id, previousResult.map()->at(id));
          continue;
        }
      }
      // Preserve remapValue's child-before-key interning order.
      auto translated = script::remapValue(item, source, names);
      fields.emplace(names.intern(source.resolve(key)), std::move(translated));
    }
    previousState = current;
    previousResult = Value::mapValue(std::move(fields));
    return previousResult;
  }

  void activated(BenchmarkDisplay* display) {
    previousState = Value::nil();
    previousResult = Value::nil();
    if (display) display->activate(game);
    if (benchmark) drain(display);
  }

  void frame(std::uint32_t updates, BenchmarkFrame* row = nullptr, BenchmarkDisplay* display = nullptr) {
    bool transitioned = false;
    const runtime::StepHooks hooks{
        .afterUpdate = [this, display] { drain(display); },
        .onSceneActivated = [&] {
          transitioned = true;
          activated(display);
        },
        .onNavigationDiagnostic = [](const std::string& message) { throw RuntimeError(message); },
        .profile = row ? &row->stages : nullptr};
    game.beginFrame();
    if (!updates) game.advance(0, hooks);
    // Keep a single input frame across catch-up ticks. Each VM call observes
    // its own simulated time, independent of host speed and presentation.
    while (updates--) {
      if (benchmark && cancelled) throw RuntimeError("benchmark cancelled");
      ++tick;
      game.advance(game::GameHost::fixedDt, hooks);
    }
    if (row) {
      if (transitioned && row->window != "transition")
        throw RuntimeError("scene changed outside transition window");
      game.host().renderFrame(frameCommands, &row->stages);
      drain(display);
      if (display) display->present(game, frameCommands.current(), row->stages);
    }
    game.endFrame();
    if (!game.statusError().empty()) throw RuntimeError(game.statusError());
  }

  void advance(std::uint32_t ticks = 1) {
    while (ticks--) frame(1);
  }

  void measure(const Args* plan, const StringInterner& names) {
    runtime::StorageScope buffers(runtime::Storage::Temporary);
    auto& run = *benchmark;
    run.setupTicks = tick;
    run.seed = seed;
    run.epoch = epoch;
    run.size = game.host().definition().logicalSize;
    auto display = run.sdl ? openBenchmarkDisplay(game) : nullptr;
    if (display) run.backend = display->backend();
    std::optional<script::FunctionProfile::Session> tracing;
    if (run.trace) tracing.emplace(run.functions);
    bool sampled = false;
    auto window = [&](std::string phase, unsigned count, unsigned updates, const Args& step) {
      if (!count || count > 1000000 - run.frames.size() || updates > 10000)
        throw RuntimeError("invalid benchmark frame or update count");
      if (phase == "sample") sampled = true;
      while (count--) {
        if (cancelled) throw RuntimeError("benchmark cancelled");
        BenchmarkFrame row{phase, tick};
        auto audio = run.audio;
        runtime::Bytes before;
        if (run.counters) before = runtime::allocations->snapshot().total;
        const auto start = runtime::FrameProfile::Clock::now();
        if (phase == "reload") {
          const auto result = game.reload();
          if (!result.success) throw RuntimeError(result.error);
          activated(display.get());
        }
        for (size_t i = 3; i < step.size(); ++i) event(game, vectorArg(step[i]), names);
        frame(updates, &row, display.get());
        row.elapsed = runtime::FrameProfile::since(start);
        if (row.stages.ticks != tick - row.startTick) throw RuntimeError("missed simulation tick");
        row.audio = run.audio - audio;
        run.commands += row.stages.commands;
        if (run.counters) {
          auto after = runtime::allocations->snapshot().total;
          row.stages.requests = after.requests - before.requests;
          row.stages.requestedBytes = after.requested - before.requested;
          row.stages.liveBytes = after.live;
        }
        runtime::StorageScope ignore(runtime::Storage::Ignore);
        run.frames.push_back(std::move(row));
      }
    };
    if (!plan) {
      window("warmup", 120, 1, {});
      window("sample", 1200, 1, {});
    } else {
      for (const auto& value : *plan) {
        const auto& step = vectorArg(value);
        if (step.empty()) throw RuntimeError("empty benchmark window");
        auto op = keyword(step[0], names);
        if (op == ":reload" && step.size() == 1) window("reload", 1, 0, step);
        else if ((op == ":warmup" || op == ":sample" || op == ":transition") && step.size() >= 2)
          window(op.substr(1), countArg(step[1]), step.size() > 2 ? countArg(step[2]) : 1, step);
        else throw RuntimeError("invalid benchmark window " + op);
      }
    }
    if (!sampled) throw RuntimeError("no samples selected");
    run.endTick = tick;
    if (run.counters) run.allocations = runtime::allocations->snapshot();
    runtime::StorageScope ignore(runtime::Storage::Ignore);
    run.memory = runtime::processMemory();
    run.vmResources = game.vmResources();
    if (display) run.inventory = display->inventory();
  }

  void play(const Args& steps, const StringInterner& names) {
    for (const auto& input : steps) {
      const auto& step = vectorArg(input);
      if (step.empty()) throw RuntimeError("empty input step");
      const auto op = keyword(step[0], names);
      if (op == ":wait" && step.size() == 2) {
        advance(countArg(step[1]));
        continue;
      }
      if (op == ":tap" && step.size() == 3) {
        Vec2 position{numberArg(step[1]), numberArg(step[2])};
        game.setPointerDown(true, position);
        advance();
        game.setPointerDown(false, position);
      } else if (op == ":key" && step.size() == 2) {
        const auto action = keyword(step[1], names);
        game.setActionDown(action, true);
        advance();
        game.setActionDown(action, false);
      } else if (op == ":frame" && step.size() > 1) {
        for (size_t i = 1; i < step.size(); ++i) event(game, vectorArg(step[i]), names);
      } else {
        event(game, step, names);
      }
      advance();
    }
  }
};

// Keep keys stable across test files and edits that change symbol interning order.
std::string fixtureText(const Value& value, const StringInterner& names, std::string indent = {}) {
  if (!value.map() && !value.vector()) return profile::encode(value, names);
  if (indent.size() > 128) throw RuntimeError("snapshot nesting exceeds limit");
  const auto child = indent + "  ";
  std::ostringstream out;
  if (value.map()) {
    std::map<std::string_view, const Value*> fields;
    for (const auto& [id, item] : *value.map()) fields.emplace(names.resolve(id), &item);
    if (fields.empty()) return "{}";
    out << "{\n";
    for (const auto& [key, item] : fields)
      out << child << key << ' ' << fixtureText(*item, names, child) << '\n';
    out << indent << '}';
  } else {
    if (value.vector()->empty()) return "[]";
    out << "[\n";
    for (const auto& item : *value.vector())
      out << child << fixtureText(item, names, child) << '\n';
    out << indent << ']';
  }
  return out.str();
}

std::string display(const Value& value, const StringInterner& names) {
  if (value.kind == ValueKind::Number && std::isfinite(value.number)) return profile::encode(value, names);
  auto text = script::valueToString(value, names);
  return text.size() > 160 ? text.substr(0, 157) + "..." : text;
}

void compare(const Value& actual, const Value& expected, const StringInterner& names,
             const std::string& path) {
  if (actual.map() && expected.map()) {
    for (const auto& [id, item] : *expected.map()) {
      const auto field = path + std::string(names.resolve(id));
      auto found = actual.map()->find(id);
      if (found == actual.map()->end()) throw RuntimeError(field + " is missing");
      compare(found->second, item, names, field);
    }
    for (const auto& [id, item] : *actual.map()) {
      if (!expected.map()->contains(id))
        throw RuntimeError(path + std::string(names.resolve(id)) + " is unexpected");
    }
  } else if (actual.vector() && expected.vector()) {
    for (size_t i = 0; i < std::min(actual.vector()->size(), expected.vector()->size()); ++i)
      compare(actual.vector()->at(i), expected.vector()->at(i), names, path + "[" + std::to_string(i) + "]");
    if (actual.vector()->size() != expected.vector()->size())
      throw RuntimeError(path + " expected length " + std::to_string(expected.vector()->size()) +
                         ", got " + std::to_string(actual.vector()->size()));
  } else if (!script::valueEquals(actual, expected)) {
    throw RuntimeError(path + " expected " + display(expected, names) + ", got " + display(actual, names));
  }
}

std::string readText(const fs::path& file) {
  std::ifstream input(file, std::ios::binary);
  if (!input) throw RuntimeError("cannot read " + file.string());
  std::ostringstream contents;
  contents << input.rdbuf();
  if (input.bad()) throw RuntimeError("error reading " + file.string());
  return contents.str();
}

void writeSnapshot(const fs::path& file, const std::string& text) {
  fs::create_directories(file.parent_path());
  auto temporary = file;
  temporary += ".tmp-" + std::to_string(std::random_device{}());
  try {
    std::ofstream output(temporary, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output << text;
    output.close();
    fs::rename(temporary, file);
  } catch (...) {
    std::error_code ignored;
    fs::remove(temporary, ignored);
    throw;
  }
}

void printResult(std::ostream& stream, const std::string& message) {
  static std::mutex output;
  std::lock_guard lock(output);
  stream << message << std::endl;
}

struct Results {
  int passed = 0;
  int failed = 0;
  bool update = false;
  std::map<fs::path, std::string> pending;
};

struct Suite {
  fs::path file;
  fs::path root;
  Results& results;
  VM vm;
  VM::ProgramCache& cache;
  std::unique_ptr<Session> session;
  std::set<std::string> tests;
  std::set<std::string> snapshots;
  int assertions = 0;
  Benchmark* benchmark = nullptr;

  Suite(fs::path path, Results& results, VM::ProgramCache& cache)
      : file(std::move(path)), root(file.parent_path()), results(results), cache(cache) {
    // Resolve includes and game paths consistently for directory and single-file runs.
    for (auto dir = root; dir != dir.parent_path(); dir = dir.parent_path()) {
      if (dir.filename() == "tests") {
        root = dir.parent_path();
        break;
      }
      if (fs::exists(dir / "game.glyph")) {
        root = dir;
        break;
      }
    }
  }

  void ensureStarted() {
    if (session->game.sceneDepth() == 0)
      session->start(root / "game.glyph", Value::mapValue({}), vm.interner());
  }

  void snapshot(const std::string& name, const Value& value) {
    if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_") != std::string::npos)
      throw RuntimeError("snapshot names use lowercase letters, digits, - and _");
    if (!snapshots.insert(name).second) throw RuntimeError("duplicate snapshot " + name);
    auto path = file.parent_path() / (file.stem().string() + ".snapshots") / (name + ".glyphdata");
    if (results.update) {
      auto text = fixtureText(value, vm.interner()) + "\n";
      compare(value, profile::decode(text, vm.interner()), vm.interner(), name);
      results.pending.emplace(path, std::move(text));
    } else {
      if (!fs::exists(path)) throw RuntimeError("missing " + path.string() + " (use --update-snapshots)");
      try {
        auto fixture = profile::decode(readText(path), vm.interner());
        compare(value, fixture, vm.interner(), "value");
      } catch (const script::ScriptError& error) {
        throw RuntimeError(path.string() + " " + error.what());
      }
    }
    ++assertions;
  }

  void runCase(const std::string& name, const Value& body) {
    if (session) throw RuntimeError("nested test");
    if (!tests.insert(name).second) throw RuntimeError("duplicate test " + name);
    session = std::make_unique<Session>(cache);
    session->benchmark = benchmark;
    if (benchmark) {
      if (!benchmark->id.empty()) throw RuntimeError("expected one scenario per file");
      benchmark->id = name;
    }
    assertions = 0;
    vm.seedRandom(1);
    try {
      vm.call(body, {});
      if (!assertions) throw RuntimeError("test ran no assertions");
      if (benchmark) {
        if (benchmark->state.empty()) throw RuntimeError("missing bench/run");
        benchmark->ticks = session->tick;
      }
      ++results.passed;
      if (!benchmark) printResult(std::cout, "PASS " + file.string() + " / " + name);
    } catch (const std::exception& error) {
      ++results.failed;
      printResult(std::cerr, "FAIL " + file.string() + " / " + name + " (tick " +
                             std::to_string(session->tick) + ")\n  " + error.what());
    }
    session.reset();
  }

  void bind(const char* name, int min, int max, std::function<Value(const Args&)> fn) {
    const auto id = vm.interner().intern(name);
    vm.defineGlobal(id, Value::nativeValue(id, [this, name, fn](VM&, const Args& args) {
      if (!session && std::string_view(name) != "test")
        throw RuntimeError(std::string(name) + " must run inside a test");
      return fn(args);
    }, min, max));
  }

  void run() {
    vm.seedRandom(1);
    script::installClock(vm, [this] {
      return session ? session->now() : static_cast<std::time_t>(Session::defaultEpoch);
    }, true);
    bind("test", 2, 2, [this](const Args& args) {
      runCase(stringArg(args[0]), args[1]);
      return Value::nil();
    });
    bind("test/start", 1, 2, [this](const Args& args) {
      if (session->game.sceneDepth()) throw RuntimeError("game already started");
      if (benchmark) assertions = 0;
      session->start(root / stringArg(args[0]), args.size() == 2 ? args[1] : Value::mapValue({}), vm.interner());
      return Value::nil();
    });
    bind("test/play", 1, 1, [this](const Args& args) {
      ensureStarted();
      if (benchmark && benchmark->state.empty()) assertions = 0;
      session->play(vectorArg(args[0]), vm.interner());
      return Value::nil();
    });
    if (benchmark) bind("bench/run", 0, 1, [this](const Args& args) {
      if (!benchmark->state.empty()) throw RuntimeError("duplicate bench/run");
      if (!assertions || !session->game.sceneDepth())
        throw RuntimeError("verify setup after test/start and test/play before bench/run");
      session->measure(args.empty() ? nullptr : &vectorArg(args[0]), vm.interner());
      benchmark->state = fixtureText(session->state(vm.interner()), vm.interner());
      return Value::nil();
    });
    bind("test/state", 0, 0, [this](const Args&) {
      ensureStarted();
      return session->state(vm.interner());
    });
    bind("test/view", 0, 0, [this](const Args&) {
      ensureStarted();
      auto& host = session->game.host();
      Value tree;
      host.renderView(&tree);
      if (benchmark) session->drain();
      return script::remapValue(tree, host.vm().interner(), vm.interner());
    });
    bind("test/scene", 0, 0, [this](const Args&) {
      ensureStarted();
      return Value::stringValue(session->game.currentScenePath());
    });
    bind("test/expect", 1, 2, [this](const Args& args) {
      if (!script::isTruthy(args[0]))
        throw RuntimeError(args.size() == 2 ? stringArg(args[1]) : "expected a truthy value");
      ++assertions;
      return Value::nil();
    });
    bind("test/eq", 2, 2, [this](const Args& args) {
      compare(args[0], args[1], vm.interner(), "value");
      ++assertions;
      return Value::nil();
    });
    bind("test/snapshot", 2, 2, [this](const Args& args) {
      snapshot(stringArg(args[0]), args[1]);
      return Value::nil();
    });

    assets::FilesystemAssetSource source(root);
    vm.evalSource(readText(file), file.lexically_relative(root).generic_string(),
                  [&](const std::string& path) { return source.readText(path); });
    if (tests.empty()) throw RuntimeError("no tests registered");
  }
};
} // namespace

int runBenchmark(int argc, char** argv) {
  std::signal(SIGINT, interruptBenchmark);
  Benchmark benchmark;
  benchmark.options(argc, argv);
  std::optional<runtime::AllocationProfile> counters;
  if (benchmark.counters) counters.emplace();
  VM::ProgramCache cache;
  Results results;
  Suite suite(fs::absolute(argv[2]).lexically_normal(), results, cache);
  suite.root = suite.file.parent_path();
  suite.benchmark = &benchmark;
  suite.run();
  if (results.failed || results.passed != 1 || cancelled) return 1;
  counters.reset();
  return benchmark.publish();
}

int runTests(int argc, char** argv) {
  const auto start = std::chrono::steady_clock::now();
  bool update = false;
  unsigned jobs = std::max(1u, std::thread::hardware_concurrency());
  fs::path target;
  for (int i = 2; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--update-snapshots") update = true;
    else if (arg == "--jobs") {
      if (++i == argc) throw RuntimeError("--jobs requires a positive integer");
      std::string_view value = argv[i];
      auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), jobs);
      if (error != std::errc{} || end != value.data() + value.size() || jobs == 0)
        throw RuntimeError("--jobs requires a positive integer");
    } else if (arg == "--help" || arg.starts_with("-") || !target.empty()) {
      std::cerr << "usage: glyph test [file.glyph | directory] [--jobs N] [--update-snapshots]\n"
                   "Defaults to tests/ and discovers *.test.glyph recursively.\n";
      return arg == "--help" ? 0 : 1;
    } else target = arg;
  }
  if (target.empty()) target = "tests";
  auto path = fs::absolute(target).lexically_normal();
  std::vector<fs::path> files;
  if (fs::is_directory(path)) {
    for (const auto& entry : fs::recursive_directory_iterator(path)) {
      if (entry.is_regular_file() && entry.path().filename().string().ends_with(".test.glyph"))
        files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
  } else if (fs::is_regular_file(path) && path.extension() == ".glyph") {
    files.push_back(path);
  }
  if (files.empty()) throw RuntimeError("no Glyph tests found at " + target.string());

  // A file owns its VM and runs its cases in declaration order.
  std::vector<Results> reports(files.size());
  VM::ProgramCache cache;
  std::atomic_size_t next{0};
  auto worker = [&] {
    for (;;) {
      const auto i = next.fetch_add(1);
      if (i >= files.size()) return;
      auto& report = reports[i];
      report.update = update;
      try {
        Suite(files[i], report, cache).run();
      } catch (const std::exception& error) {
        printResult(std::cerr, "FAIL " + files[i].string() + "\n  " + error.what());
        ++report.failed;
      }
    }
  };
  std::vector<std::future<void>> workers;
  for (size_t i = 1; i < std::min<size_t>(jobs, files.size()); ++i)
    workers.push_back(std::async(std::launch::async, worker));
  worker();
  for (auto& task : workers) task.get();

  // Commit snapshots only if every file passed.
  Results results;
  for (auto& report : reports) {
    results.passed += report.passed;
    results.failed += report.failed;
    results.pending.merge(report.pending);
  }
  if (!results.failed) {
    for (const auto& [file, text] : results.pending) {
      writeSnapshot(file, text);
      std::cout << "WROTE " << file.string() << '\n';
    }
  }
  const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
  std::cout << results.passed << " passed, " << results.failed << " failed in "
            << std::fixed << std::setprecision(3) << elapsed.count() << "s (real)\n";
  return results.failed ? 1 : 0;
}
} // namespace glyph
