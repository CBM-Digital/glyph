#include "runtime/RuntimeShell.h"
#include "SimulationTrace.h"
#include "script/Error.h"

#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void writeFile(const std::filesystem::path& path, const std::string& source) {
  std::ofstream output(path);
  require(static_cast<bool>(output), "open " + path.string());
  output << source;
}

std::filesystem::path runtimeTestRoot() {
  auto root = std::filesystem::temp_directory_path() / "glyph_runtime_shell_tests";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root / "assets");
  return root;
}

void writeRuntimeFixture(const std::filesystem::path& root) {
  writeFile(root / "index.glyph", R"(
    (game runtime-index
      :title "Runtime Index"
      :size [320 180]
      :assets {:hero "assets/hero.ppm"}
      :initial initial
      :update update
      :view view)

    (def initial {:taps 0 :px 0})

    (defn update [dt state]
      (if (pressed? :tap)
        (do
          (navigation/push "next.glyph")
          (assoc state :taps (+ (:taps state) 1) :px (pointer-x)))
        state))

    (defn view [state]
      (rect :x (:px state) :y 10 :w 16 :h 16 :color "#fff"))
  )");

  writeFile(root / "next.glyph", R"(
    (game runtime-next
      :title "Runtime Next"
      :size [320 180]
      :initial initial
      :update update
      :view view)

    (def initial {:ticks 0})

    (defn update [dt state]
      (core/update state :ticks + 1))

    (defn view [state]
      empty)
  )");

  writeFile(root / "assets/hero.ppm", "P3 1 1 255 255 255 255\n");
}

class MemoryAssetSource final : public glyph::assets::IAssetSource {
public:
  explicit MemoryAssetSource(std::unordered_map<std::string, std::string> files) : files_(std::move(files)) {}

  std::optional<std::vector<std::uint8_t>> readBytes(std::string_view path) const override {
    auto found = files_.find(std::string(path));
    if (found == files_.end()) {
      return std::nullopt;
    }
    return std::vector<std::uint8_t>(found->second.begin(), found->second.end());
  }

  bool exists(std::string_view path) const override {
    return files_.find(std::string(path)) != files_.end();
  }

private:
  std::unordered_map<std::string, std::string> files_;
};

glyph::testing::SimulationTrace runFrames(const std::vector<double>& frames, bool input) {
  using namespace glyph;
  testing::SimulationTrace trace;
  runtime::RuntimeShell shell;
  testing::installTrace(shell, trace);
  using Files = std::unordered_map<std::string, std::string>;
  shell.loadGameBundle(std::make_shared<MemoryAssetSource>(Files{{"trace.glyph", testing::traceGame}}),
                       "trace.glyph");
  for (std::size_t i = 0; i < frames.size(); ++i) {
    shell.beginFrame();
    // Queue the complete contact before the first update in every schedule.
    // Tick 1 takes the press, tick 2 the release. Movement stays held.
    if (i == 0 && input) {
      shell.setActionDown(":move", true);
      shell.setActionDown(":tap", true);
      shell.setActionDown(":tap", false);
    }
    shell.advance(frames[i]);
    shell.endFrame();
    require(shell.host().state().number == trace.size(), "state matches completed updates");
  }
  return trace;
}

void testFixedStepClocks() {
  using namespace glyph;
  constexpr double dt = game::GameHost::fixedDt;
  const std::string source = R"(
    (game counter :title "Clock" :size [32 32] :initial 0 :update step :view view)
    (defn step [dt n] (+ n 1))
    (defn view [n] empty)
  )";
  game::GameHost standalone;
  standalone.loadSource(source);
  using Files = std::unordered_map<std::string, std::string>;
  runtime::RuntimeShell shell(std::make_shared<MemoryAssetSource>(
      Files{{"root.glyph", source}, {"child.glyph", source}}), "root.glyph");
  for (auto elapsed : {0.5 * dt, dt, dt}) {
    standalone.tick(elapsed);
    shell.tick(elapsed);
  }
  require(standalone.state().number == 2 && shell.host().state().number == 2,
          "both clocks advance two full steps");
  shell.host().navigation().push("child.glyph");
  require(shell.processNavigation(), "activate child between fractional frames");
  standalone.tick(0.5 * dt);
  shell.tick(0.5 * dt);
  require(standalone.state().number == 3 && shell.host().state().number == 1,
          "remainder follows the shell, not the outgoing host");
  shell.tick(0.75 * dt);
  require(shell.reload(game::ReloadMode::Reset).success, "reset child");
  shell.tick(0.5 * dt);
  require(shell.host().state().number == 0, "explicit reset clears shell time");
}

void testFrameProfile() {
  using namespace glyph;
  auto root = runtimeTestRoot();
  writeRuntimeFixture(root);
  runtime::RuntimeShell shell(root / "index.glyph");
  runtime::FrameProfiler profiler;
  runtime::StepHooks hooks;
  hooks.profile = &profiler.pending;
  shell.beginFrame();
  shell.advance(2 * game::GameHost::fixedDt, hooks);
  auto steps = profiler.pending.steps;
  auto commands = shell.renderView(hooks.profile);
  shell.endFrame();
  require(profiler.pending.ticks == 2 && steps > 0 && profiler.pending.steps > steps &&
          profiler.pending.slots > 0 && profiler.pending.commands == commands.size(),
          "profiler accumulates catch-up ticks and the view exactly once");
  auto time = runtime::FrameProfile::Clock::time_point{};
  profiler.finish(time);
  require(profiler.size() == 0 && profiler.pending.steps == 0 && profiler.last.ticks == 2,
          "first presentation has no fabricated interval and resets work counters");
  for (int i = 1; i <= 130; ++i) {
    time += std::chrono::milliseconds(i);
    profiler.finish(time);
  }
  require(profiler.size() == 120 && profiler.interval(0) == 11 && profiler.interval(119) == 130 &&
          profiler.p95() == 124, "rolling p95 ignores expired frames");
}

void testSceneReuse() {
  auto root = runtimeTestRoot();
  auto source = [](std::string color) {
    return R"((game scene :title "Scene" :size [32 32] :initial 0 :update step :view draw)
              (defn step [dt n] n)
              (def fixed (group (clear ")" + color + R"(")))
              (defn draw [n] fixed))";
  };
  writeFile(root / "index.glyph", source("#111"));
  writeFile(root / "next.glyph", source("#222"));
  glyph::runtime::RuntimeShell shell(root / "index.glyph");
  glyph::render::FrameCommands frames;
  auto verify = [&](std::string color) {
    glyph::runtime::FrameProfile p;
    shell.host().renderFrame(frames, &p);
    require(!p.commandReuse && frames.current()[0].color == color, "scene change invalidates block");
    shell.host().renderFrame(frames, &p);
    require(p.commandReuse && frames.current()[0].color == shell.renderView()[0].color, "scene replay");
  };
  verify("#111");
  shell.host().navigation().push("next.glyph");
  require(shell.processNavigation(), "push cached scene");
  verify("#222");
  shell.host().navigation().pop();
  require(shell.processNavigation(), "pop cached scene");
  verify("#111");
  require(shell.host().reloadSourcePreservingState(source("#333")).success, "reload cached scene");
  verify("#333");
}

void testSceneLimit() {
  auto root = runtimeTestRoot();
  writeRuntimeFixture(root);
  glyph::runtime::RuntimeShell shell(root / "index.glyph");
  for (int i = 1; i < 32; ++i) {
    shell.host().navigation().push("index.glyph");
    require(shell.processNavigation(), "push within scene budget");
  }
  shell.host().navigation().push("index.glyph");
  require(!shell.processNavigation() && shell.sceneDepth() == 32 &&
          shell.statusError().find("depth limit") != std::string::npos, "reject excess push");
  shell.host().navigation().pop();
  require(shell.processNavigation() && shell.sceneDepth() == 31, "pop after rejected push");
}

void testNavigationRequests() {
  using namespace glyph;
  auto root = runtimeTestRoot();
  writeRuntimeFixture(root);
  writeFile(root / "bad.glyph", "(broken");
  runtime::RuntimeShell shell(root / "index.glyph");
  for (auto second : {R"((navigation/push "missing.glyph"))", "(navigation/pop)"}) {
    shell.host().vm().evalSource(std::string(R"((navigation/push "next.glyph"))") + second);
    require(shell.processNavigation() && shell.currentScenePath() == "next.glyph" &&
            shell.statusError().find("at most one") != std::string::npos, "first request wins with a diagnostic");
    shell.host().navigation().pop();
    require(shell.processNavigation() && shell.statusError().empty(), "subsequent pop clears conflict");
  }
  shell.host().navigation().push("missing.glyph");
  shell.host().navigation().push("next.glyph");
  require(!shell.processNavigation() && !shell.processNavigation() && shell.sceneDepth() == 1 &&
          shell.statusError().find("missing.glyph") != std::string::npos &&
          shell.statusError().find("at most one") != std::string::npos, "invalid first request consumes both");
  shell.setActionDown(":held", true);
  shell.host().navigation().push("bad.glyph");
  require(!shell.processNavigation() && !shell.statusError().empty() &&
          shell.input().held(shell.host().vm().interner().intern(":held")), "failed scene load keeps input intact");
  shell.host().navigation().push("next.glyph");
  require(shell.processNavigation() && shell.statusError().empty(), "successful push clears navigation error");
  shell.host().navigation().pop();
  require(shell.processNavigation() && shell.statusError().empty(), "return does not restore stale error");
  shell.host().navigation().pop();
  require(!shell.processNavigation() && shell.sceneDepth() == 1 && shell.host().navigation().commands().empty(),
          "root pop consumes its request");
}

glyph::testing::SimulationTrace runTransitionFrames(const std::vector<double>& frames) {
  using namespace glyph;
  testing::SimulationTrace trace;
  runtime::RuntimeShell shell;
  testing::installTrace(shell, trace);
  auto scene = [](const std::string& action) {
    std::string game = testing::traceGame;
    game.insert(game.find("(trace/tick"), action + "\n");
    return game;
  };
  using Files = std::unordered_map<std::string, std::string>;
  auto source = std::make_shared<MemoryAssetSource>(Files{
      {"root.glyph", scene(R"((if (= n 1) (navigation/push "child.glyph") nil))")},
      {"child.glyph", scene("(if (= n 2) (navigation/pop) nil)")}});
  shell.loadGameBundle(source, "root.glyph");
  std::vector<std::string> events;
  runtime::StepHooks hooks;
  hooks.afterUpdate = [&] { events.push_back("update " + shell.currentScenePath()); };
  hooks.onSceneActivated = [&] { events.push_back("activate " + shell.currentScenePath()); };
  shell.setActionDown(":tap", true);
  shell.setActionDown(":tap", false);
  shell.setActionDown(":move", true);
  for (auto elapsed : frames) {
    shell.beginFrame();
    shell.advance(elapsed, hooks);
    shell.endFrame();
  }
  require(events == std::vector<std::string>{"update root.glyph", "activate child.glyph",
          "update child.glyph", "update child.glyph", "activate root.glyph", "update root.glyph"},
          "drain each outgoing host before activation and resume parent on next tick");
  require(shell.sceneDepth() == 1 && shell.host().state().number == 2, "parent advances exactly twice");
  return trace;
}

void testNavigationBoundaries() {
  using namespace glyph;
  constexpr double dt = game::GameHost::fixedDt;
  const auto split = runTransitionFrames({dt, dt, dt, dt});
  require(split.size() == 4 && split.front().edge == ":press" && split.front().held,
          "first tick consumes queued press");
  for (std::size_t i = 0; i < split.size(); ++i) {
    require(split[i].saved == i + 1 && split[i].sound == ":ping", "one save and sound per update");
    if (i) require(!split[i].held && split[i].edge == ":none", "scene change clears stale input");
  }
  const auto difference = firstDifference(split, runTransitionFrames({0.05, dt}));
  require(difference.empty(), "catch-up across push and pop: " + difference);

  auto root = runtimeTestRoot();
  writeRuntimeFixture(root);
  runtime::RuntimeShell shell(root / "index.glyph");
  int updates = 0, activations = 0, diagnostics = 0;
  runtime::StepHooks hooks;
  hooks.afterUpdate = [&] { ++updates; };
  hooks.onSceneActivated = [&] {
    ++activations;
    shell.pause();
  };
  hooks.onNavigationDiagnostic = [&](const std::string& message) {
    require(message.find("at most one") != std::string::npos, "surface conflict before activation");
    ++diagnostics;
  };
  shell.setActionDown(":tap", true);
  shell.advance(3.25 * dt, hooks);
  require(updates == 1 && activations == 1 && shell.paused(), "activation can pause remaining updates");
  shell.resume();
  shell.advance(0.5 * dt, hooks);
  require(updates == 1, "resume skips paused catch-up ticks");
  shell.advance(0.5 * dt, hooks);
  require(updates == 2, "resume keeps fractional time");
  shell.pause();
  shell.host().navigation().pop();
  shell.host().navigation().push("next.glyph");
  shell.advance(0, hooks);
  require(shell.paused() && shell.sceneDepth() == 1 && activations == 2 && updates == 2 && diagnostics == 1,
          "paused manual navigation activates and reports conflicts on a zero-tick frame");
}

void testFixedStepTrace() {
  constexpr double dt = glyph::game::GameHost::fixedDt;
  for (bool input : {false, true}) {
    const auto split = runFrames({dt, dt, dt}, input);
    require(split.size() == 3, "three fixed updates");
    for (std::size_t i = 0; i < split.size(); ++i) {
      const auto& tick = split[i];
      const auto edge = !input || i == 2 ? ":none" : i == 0 ? ":press" : ":release";
      require(tick.scene == "trace.glyph" && tick.state == i + 1 && tick.saved == i + 1 &&
              tick.edge == edge && tick.held == input && tick.sound == ":ping",
              "expected state, effects and controls on tick " + std::to_string(i + 1));
    }
    const auto compare = [&](const auto& reference, const std::vector<double>& frames, const char* label) {
      const auto difference = firstDifference(reference, runFrames(frames, input));
      require(difference.empty(), std::string(label) + " " + difference);
    };
    compare(split, {0.05}, "50 ms batch");
    require(runFrames({0, dt / 2}, input).empty(), "partial frame waits for the next update");
    compare(split, {0, dt / 2, 0, dt / 2, 2 * dt}, "queued input across zero-tick frames");
    // A half tick remains after the batch. Neither discard it nor round it up.
    compare(split, {dt / 2, 0.05}, "half-tick remainder");
    const auto four = runFrames({dt, dt, dt, dt}, input);
    compare(four, {dt / 2, 0.05, dt / 2}, "complete the remaining tick");
    require(firstDifference(split, four).starts_with("tick 4 "), "diagnose the first extra tick");
  }
}

void testIncludes() {
  using Files = std::unordered_map<std::string, std::string>;
  auto files = std::make_shared<MemoryAssetSource>(Files{
    {"scenes/game.glyph", R"(
      (game demo :title "Demo" :size [32 32] :initial initial :update step :view view)
      (def n 1)
      (include "parts/setup.glyph")
      (include "./shared.glyph")
      (def initial (+ n offset))
      (defn view [s] empty))"},
    {"scenes/parts/setup.glyph", R"(
      (include "../shared.glyph")
      (def offset n)
      (defn step [dt s] (+ s n)))"},
    {"scenes/shared.glyph", "(def n (+ n 1))"}
  });
  glyph::runtime::RuntimeShell shell(files, "scenes/game.glyph");
  require(shell.host().state().number == 4, "nested includes run in order once per normalized path");
  shell.tick(glyph::game::GameHost::fixedDt);
  require(shell.host().state().number == 6, "included functions share the scene globals");

  for (const auto& [code, message] : Files{
      {"(include 123)", "literal"}, {"(include \"/bad.glyph\")", "invalid"},
      {"(include \"../../bad.glyph\")", "invalid"}, {"(include \"./game.glyph\")", "cycle"},
      {"(include \"missing.glyph\")", "scenes/missing.glyph"}}) {
    auto bad = std::make_shared<MemoryAssetSource>(Files{{"scenes/game.glyph", code}});
    try {
      glyph::runtime::RuntimeShell invalid(bad, "scenes/game.glyph");
      require(false, "expected failure for " + code);
    } catch (const glyph::script::ScriptError& error) {
      require(std::string(error.what()).find(message) != std::string::npos, error.what());
    }
  }
}

void testIncludeReload() {
  auto root = runtimeTestRoot();
  auto entry = root / "game.glyph";
  auto part = root / "part.glyph";
  auto leaf = root / "leaf.glyph";
  auto stamp = std::filesystem::file_time_type::clock::now();
  auto edit = [&](const auto& path, const std::string& code) {
    writeFile(path, code);
    stamp += std::chrono::seconds(2);
    std::filesystem::last_write_time(path, stamp);
  };
  edit(entry, R"(
    (game demo :title "Demo" :size [32 32] :initial initial :update step :view view)
    (def initial 0)
    (include "part.glyph")
    (defn step [dt s] (+ s amount))
    (defn view [s] empty))");
  edit(part, "(include \"leaf.glyph\")");
  edit(leaf, "(def amount 1)");
  glyph::runtime::RuntimeShell shell(entry);
  auto tick = [&] { shell.tick(glyph::game::GameHost::fixedDt); return shell.host().state().number; };
  require(tick() == 1 && !shell.reloadIfChanged(), "unchanged sources stay live");
  edit(leaf, "(def amount 2)");
  require(shell.reloadIfChanged().value().success && tick() == 3, "leaf reload preserves state");
  edit(leaf, "(");
  auto failed = shell.reloadIfChanged().value();
  require(!failed.success && failed.error.find("leaf.glyph") != std::string::npos && tick() == 5,
          "broken leaf reports its path and keeps the previous VM");
  require(!shell.reloadIfChanged(), "failed edit is only reported once");
  edit(part, "(include \"new.glyph\")");
  require(!shell.reloadIfChanged().value().success, "new missing dependency fails safely");
  edit(root / "new.glyph", "(def amount 3)");
  require(shell.reloadIfChanged().value().success && tick() == 8, "creating dependency retries reload");
  std::filesystem::remove(leaf);
  require(!shell.reloadIfChanged(), "removed include leaves watch list");
  std::filesystem::remove(part);
  require(!shell.reloadIfChanged().value().success && tick() == 11, "deleting dependency keeps live VM");
  edit(part, "(def amount 4)");
  require(shell.reloadIfChanged().value().success && tick() == 15, "restoring dependency recovers");
}

void testPackagedColorMap() {
  // A bottom-up, 24-bit BMP with one pixel per row. Each row has a padding byte.
  const unsigned char bmp[] = {
    'B','M',62,0,0,0, 0,0,0,0, 54,0,0,0,
    40,0,0,0, 1,0,0,0, 2,0,0,0, 1,0,24,0, 0,0,0,0, 8,0,0,0,
    0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
    0x33,0x22,0x11,0, 0xcc,0xbb,0xaa,0
  };
  const std::string scene = R"(
    (game light :title "Light" :size [32 32] :assets {:map "../assets/light.bmp"}
      :initial initial :update update :view view)
    (def initial (color/sample :map -1 -2))
    (defn update [dt state] (color/sample :map 90 12))
    (defn view [state] (clear state)))";
  auto source = std::make_shared<MemoryAssetSource>(std::unordered_map<std::string,std::string>{
    {"scenes/light.glyph", scene},
    {"assets/light.bmp", std::string(reinterpret_cast<const char*>(bmp), sizeof(bmp))}
  });
  glyph::runtime::RuntimeShell shell(source, "scenes/light.glyph");
  require(shell.renderView().at(0).color == "#aabbcc", "initial state samples the top edge of a packaged BMP");
  shell.beginFrame();
  shell.tick(glyph::game::GameHost::fixedDt);
  require(shell.renderView().at(0).color == "#112233", "update samples the bottom edge");
  shell.endFrame();
  auto resources = shell.vmResources();
  require(resources.size() == 1 && resources[0].kind == "color_map" &&
          resources[0].decodedBytes == 6 && resources[0].usage->hits == 1 &&
          resources[0].usage->misses == 1 && resources[0].usage->lastUse == 1,
          "one decoded RGB color map is shared by initial state and update");
  auto failed = shell.host().reloadSourcePreservingState(scene + "(color/sample :missing 0 0)");
  require(!failed.success, "reload reports a missing color map");
  require(shell.vmResources().at(0).usage->hits == 1, "failed reload preserves sampler counters");
  shell.tick(glyph::game::GameHost::fixedDt);
  require(shell.renderView().at(0).color == "#112233", "failed reload preserves the active sampler");
}

void testRuntimeShellLoadsFramesInputAndNavigation() {
  const auto root = runtimeTestRoot();
  writeRuntimeFixture(root);

  glyph::runtime::RuntimeShell shell(root / "index.glyph");
  require(shell.bundleRoot() == std::filesystem::weakly_canonical(root), "bundle root is scene directory");
  require(shell.currentSceneFile().filename() == "index.glyph", "initial scene loaded");
  require(shell.currentScenePath() == "index.glyph", "initial scene path is bundle relative");
  require(shell.host().definition().title == "Runtime Index", "initial title");
  require(shell.assetPath("assets/hero.ppm") == std::filesystem::weakly_canonical(root / "assets/hero.ppm"),
          "relative asset path");
  require(shell.assetLocation("assets/hero.ppm") == "assets/hero.ppm", "relative asset location");
  require(shell.assetExists("assets/hero.ppm"), "relative asset exists");
  require(shell.readAssetText("assets/hero.ppm").has_value(), "relative asset reads text");
  require(shell.assetSource().lastWriteTime(shell.currentScenePath()).has_value(),
          "filesystem source exposes last write time");

  shell.beginFrame();
  shell.setPointerDown(true, glyph::Vec2{42.0f, 5.0f});
  shell.setActionDown(":tap", true);
  shell.tick(glyph::game::GameHost::fixedDt);
  require(shell.sceneDepth() == 2, "tap-driven navigation activates next scene");
  shell.endFrame();

  require(shell.sceneDepth() == 2, "scene stack pushes");
  require(shell.currentSceneFile().filename() == "next.glyph", "current scene switches");
  require(shell.currentScenePath() == "next.glyph", "current scene path switches");
  require(shell.host().definition().title == "Runtime Next", "next scene title");
}

void testRuntimeShellLoadsFromAbstractAssetSource() {
  auto source = std::make_shared<MemoryAssetSource>(std::unordered_map<std::string, std::string>{
      {"index.glyph", R"(
        (game memory-index
          :title "Memory Index"
          :size [320 180]
          :assets {:hero "assets/hero.ppm"}
          :initial initial
          :update update
          :view view)

        (def initial {:taps 0})

        (defn update [dt state]
          (if (pressed? :tap)
            (do
              (navigation/push "next.glyph")
              (core/update state :taps + 1))
            state))

        (defn view [state]
          empty)
      )"},
      {"next.glyph", R"(
        (game memory-next
          :title "Memory Next"
          :size [320 180]
          :initial initial
          :update update
          :view view)

        (def initial {:ticks 0})

        (defn update [dt state]
          (core/update state :ticks + 1))

        (defn view [state]
          empty)
      )"},
      {"assets/hero.ppm", "P3 1 1 255 255 255 255\n"},
  });

  glyph::runtime::RuntimeShell shell(source, "index.glyph");
  require(shell.bundleRoot().empty(), "abstract source has no filesystem bundle root");
  require(shell.currentScenePath() == "index.glyph", "abstract source scene path");
  require(shell.currentSceneFile() == std::filesystem::path("index.glyph"), "abstract source scene file fallback");
  require(shell.host().definition().title == "Memory Index", "abstract source title");
  require(shell.assetLocation("assets/hero.ppm") == "assets/hero.ppm", "abstract source asset location");
  require(shell.assetExists("assets/hero.ppm"), "abstract source asset exists");
  require(shell.readAssetBytes("assets/hero.ppm").has_value(), "abstract source reads bytes");
  require(!shell.assetExists("../escape.ppm"), "abstract source rejects escaping asset path");

  shell.beginFrame();
  shell.setActionDown(":tap", true);
  shell.tick(glyph::game::GameHost::fixedDt);
  require(shell.sceneDepth() == 2, "abstract source navigation works");
  shell.endFrame();

  require(shell.currentScenePath() == "next.glyph", "abstract source switches scene path");
  require(shell.host().definition().title == "Memory Next", "abstract source next scene title");
}

void testRuntimeShellPauseResume() {
  const auto root = runtimeTestRoot();
  writeRuntimeFixture(root);

  glyph::runtime::RuntimeShell shell(root / "next.glyph");
  const auto ticks = shell.host().vm().interner().intern(":ticks");

  shell.beginFrame();
  shell.tick(glyph::game::GameHost::fixedDt);
  shell.endFrame();
  require(shell.host().state().map()->at(ticks).number == 1.0, "runtime tick advances state");

  shell.pause();
  require(shell.host().audio().paused(), "pause marks audio paused");
  shell.beginFrame();
  shell.tick(glyph::game::GameHost::fixedDt);
  shell.endFrame();
  require(shell.paused(), "runtime reports paused");
  require(shell.host().state().map()->at(ticks).number == 1.0, "pause blocks runtime tick");

  shell.resume();
  require(!shell.host().audio().paused(), "resume marks audio resumed");
  shell.beginFrame();
  shell.tick(glyph::game::GameHost::fixedDt);
  shell.endFrame();
  require(shell.host().state().map()->at(ticks).number == 2.0, "resume restores ticking");
}

void testScenePauseMatrix() {
  using namespace glyph;
  const auto root = runtimeTestRoot();
  writeRuntimeFixture(root);
  for (bool pausedOnPush : {false, true}) {
    for (bool pausedOnPop : {false, true}) {
      runtime::RuntimeShell shell(root / "next.glyph");
      const auto step = [&] {
        shell.beginFrame();
        shell.tick(game::GameHost::fixedDt);
        shell.endFrame();
      };
      const auto ticks = [](game::GameHost& host) {
        return host.state().map()->at(host.vm().interner().intern(":ticks")).number;
      };
      const auto checkPause = [&](bool paused) {
        require(shell.paused() == paused && shell.host().audio().paused() == paused,
                "active scene and audio follow shell pause");
      };
      auto& parent = shell.host();
      step();
      shell.setPaused(pausedOnPush);
      shell.setPaused(pausedOnPush);
      parent.navigation().push("next.glyph");
      require(shell.processNavigation() && shell.sceneDepth() == 2, "push child at either pause state");
      checkPause(pausedOnPush);
      step();
      require(ticks(shell.host()) == (pausedOnPush ? 0 : 1), "child honors pause on activation");
      shell.setPaused(pausedOnPop);
      shell.setPaused(pausedOnPop);
      step();
      require(ticks(parent) == 1, "covered parent stays frozen");
      shell.host().navigation().pop();
      require(shell.processNavigation() && &shell.host() == &parent, "restore parent at either pause state");
      checkPause(pausedOnPop);
      step();
      require(ticks(parent) == (pausedOnPop ? 1 : 2), "restored parent honors current pause");
      shell.resume();
      shell.resume();
      step();
      require(ticks(parent) == (pausedOnPop ? 2 : 3), "repeated resume advances once");
    }
  }
}

void testRuntimeShellKeepsScenePausedAcrossNavigation() {
  const auto root = runtimeTestRoot();
  writeRuntimeFixture(root);

  glyph::runtime::RuntimeShell shell(root / "index.glyph");

  shell.beginFrame();
  shell.pause();
  shell.host().navigation().push("next.glyph");
  shell.tick(0);
  require(shell.sceneDepth() == 2, "queued navigation can activate while paused");
  shell.endFrame();

  require(shell.paused(), "runtime stays paused after navigation");
  require(shell.currentScenePath() == "next.glyph", "paused navigation switches scene");
  require(shell.host().audio().paused(), "new scene audio starts paused");

  const auto ticks = shell.host().vm().interner().intern(":ticks");
  shell.beginFrame();
  shell.tick(glyph::game::GameHost::fixedDt);
  shell.endFrame();
  require(shell.host().state().map()->at(ticks).number == 0.0, "new scene does not tick while paused");

  shell.resume();
  shell.beginFrame();
  shell.tick(glyph::game::GameHost::fixedDt);
  shell.endFrame();
  require(shell.host().state().map()->at(ticks).number == 1.0, "new scene resumes from preserved state");
}

} // namespace

int main() {
  try {
    testFixedStepClocks();
    testFrameProfile();
    testSceneLimit();
    testSceneReuse();
    testNavigationRequests();
    testNavigationBoundaries();
    testFixedStepTrace();
    testIncludes();
    testIncludeReload();
    testPackagedColorMap();
    testRuntimeShellLoadsFramesInputAndNavigation();
    testRuntimeShellLoadsFromAbstractAssetSource();
    testRuntimeShellPauseResume();
    testScenePauseMatrix();
    testRuntimeShellKeepsScenePausedAcrossNavigation();
  } catch (const glyph::script::ScriptError& error) {
    std::cerr << "ScriptError: " << error.what() << '\n';
    return 1;
  }

  std::cout << "glyph runtime shell tests passed\n";
  return 0;
}
