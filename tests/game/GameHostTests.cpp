#include "game/GameHost.h"
#include "runtime/RuntimeShell.h"
#include "profile/ProfileStore.h"
#include "script/Error.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void requireNumber(const glyph::script::Value& value, double expected, const std::string& message) {
  require(value.kind == glyph::script::ValueKind::Number, message + " kind");
  require(std::fabs(value.number - expected) < 0.000001, message);
}

std::string readFile(const std::filesystem::path& path) {
  std::ifstream input(path);
  require(static_cast<bool>(input), "open " + path.string());
  std::ostringstream source;
  source << input.rdbuf();
  return source.str();
}

std::filesystem::path repoRoot() {
  const auto cwd = std::filesystem::current_path();
  if (std::filesystem::exists(cwd / "examples")) {
    return cwd;
  }
  if (std::filesystem::exists(cwd.parent_path() / "examples")) {
    return cwd.parent_path();
  }
  return std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
}

std::string movingRectGame() {
  return R"(
    (game moving-rect
      :title "Moving Rect"
      :size [360 640]
      :initial initial
      :update update
      :view view)

    (def initial {:x 0})

    (defn update [dt state]
      (core/update state :x + (* 100 dt)))

    (defn view [state]
      (rect :x (:x state) :y 100 :w 32 :h 32 :color "#fff"))
  )";
}

std::string reloadableGame(const std::string& color) {
  return R"(
    (game reloadable
      :title "Reloadable"
      :size [160 120]
      :initial initial
      :update update
      :view view)

    (def initial {:x 0 :tag :same})

    (defn update [dt state]
      (core/update state :x + 1))

    (defn view [state]
      (rect :x (:x state) :y 10 :w 20 :h 20 :color ")" + color + R"("))
  )";
}

void testConsoleDiagnostics() {
  glyph::game::GameHost host;
  auto source = movingRectGame();
  host.loadSource(source);
  require(!host.definition().consoleDiagnostics, "existing games retain diagnostic overlays");
  source.insert(source.find(":title"), ":diagnostics :console ");
  require(host.reloadSourcePreservingState(source).success && host.definition().consoleDiagnostics,
          "console diagnostics opt in");
  source.replace(source.find(":console"), 8, ":invalid");
  require(!host.reloadSourcePreservingState(source).success && host.definition().consoleDiagnostics,
          "failed reload keeps the last working diagnostics policy");
}

void testWindowScale() {
  glyph::game::GameHost host;
  host.loadSource(movingRectGame());
  require(host.definition().windowScale == 1, "existing games open at logical size");
  require(!host.definition().logicalSoftwareFrame, "software drawing defaults to direct");
  auto logicalGame = [](const std::string& value) {
    auto source = movingRectGame();
    source.insert(source.find(":title"), ":logical-software-frame " + value + " ");
    return source;
  };
  host.loadSource(logicalGame("true"));
  require(host.definition().logicalSoftwareFrame, "logical frame opt-in");
  require(!host.reloadSourcePreservingState(logicalGame("1")).success &&
          host.definition().logicalSoftwareFrame, "invalid mode preserves working definition");
  host.loadSource(logicalGame("false"));
  require(!host.definition().logicalSoftwareFrame, "explicit direct rendering");
  auto scaledGame = [](const std::string& value) {
    auto source = movingRectGame();
    source.insert(source.find(":title"), ":window-scale " + value + " ");
    return source;
  };
  for (int scale : {1, 3, 16}) {
    host.loadSource(scaledGame(std::to_string(scale)));
    require(host.definition().windowScale == scale, "valid window scale");
    require(host.definition().logicalSize.x == 360 && host.definition().logicalSize.y == 640,
            "window scale preserves game coordinates");
  }
  for (const auto* invalid : {"0", "-1", "17", "1.5", ":large"}) {
    require(!host.reloadSourcePreservingState(scaledGame(invalid)).success &&
                host.definition().windowScale == 16,
            "invalid window scale leaves the running game intact");
  }
}

void testProfileSchema() {
  glyph::game::GameHost host;
  glyph::profile::ProfileStore store;
  host.setProfile(&store);
  host.loadSource(movingRectGame());
  require(host.definition().profileSchema == 0, "existing games have no profile schema");
  auto game = [](const std::string& schema) {
    auto source = movingRectGame();
    source.insert(source.find(":title"), ":profile-schema " + schema + " ");
    return source;
  };
  for (const auto* invalid : {"0", "-1", "2147483648", "1.5", ":large"}) {
    try {
      host.loadSource(game(invalid));
      require(false, "invalid profile schema must fail at load");
    } catch (const glyph::script::ScriptError& error) {
      require(std::string(error.what()).find(":profile-schema") != std::string::npos,
              "invalid schema diagnostic identifies the field");
    }
  }
  require(!host.reloadSourcePreservingState(game("1")).success, "adding a schema requires restart");
  host.loadSource(game("2147483647"));
  require(host.definition().profileSchema == 2147483647, "maximum profile schema");
  host.loadSource(game("1"));
  require(host.definition().profileSchema == 1, "minimum profile schema");
  auto other = game("1");
  other.replace(other.find("moving-rect"), 11, "other-game");
  other += "\n(profile/set :balance 0)";
  require(!host.reloadSourcePreservingState(other).success, "changing a protected game id requires restart");
  require(store.get(":balance", glyph::script::Value::nil(), host.vm().interner()).kind ==
              glyph::script::ValueKind::Nil, "rejected code cannot write the active profile");
  require(!host.reloadSource(other, glyph::game::ReloadMode::Reset).success &&
          !host.reloadSource(game("2"), glyph::game::ReloadMode::Reset).success,
          "reset cannot bypass protected identity checks");
  require(!host.reloadSourcePreservingState(game("2")).success, "changing a schema requires restart");
  require(!host.reloadSourcePreservingState(movingRectGame()).success, "removing a schema requires restart");
  require(host.reloadSourcePreservingState("(def extra :keyword)\n" + game("1")).success &&
              host.vm().profile() == &store, "same profile identity reloads across different intern tables");
}

void testPauseOwnership() {
  glyph::game::GameHost host;
  host.loadSource(movingRectGame());
  require(!host.definition().gameHandlesPause, "arcade pause is the default");
  auto source = movingRectGame();
  source.insert(source.find(":title"), ":pause :game ");
  require(host.reloadSourcePreservingState(source).success && host.definition().gameHandlesPause,
          "game can take ownership of pause");
  source.replace(source.find(":game"), 5, ":unknown");
  require(!host.reloadSourcePreservingState(source).success && host.definition().gameHandlesPause,
          "invalid pause mode preserves previous game");
  require(host.reloadSourcePreservingState(movingRectGame()).success && !host.definition().gameHandlesPause,
          "removing opt-in restores arcade pause");
}

void testMilestoneAcceptanceGameLoop() {
  glyph::game::GameHost host;
  host.loadSource(movingRectGame());

  require(host.definition().title == "Moving Rect", "game title");
  require(host.definition().logicalSize.x == 360.0f, "logical width");
  require(host.definition().logicalSize.y == 640.0f, "logical height");
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 0.0, "initial x");

  host.tick(1.0 / 60.0);
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 100.0 / 60.0,
                "state advances one fixed step");

  const auto commands = host.renderView();
  require(commands.size() == 1, "view compiles one command");
  require(commands[0].type == glyph::render::DrawCommandType::Rect, "view compiles rect");
  require(std::fabs(commands[0].x - 100.0 / 60.0) < 0.000001, "rect follows state x");
  require(commands[0].y == 100.0, "rect y");
}

void testAccumulatorPauseAndReset() {
  glyph::game::GameHost host;
  host.loadSource(movingRectGame());

  host.tick((1.0 / 60.0) * 2.5);
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 200.0 / 60.0,
                "accumulator runs whole fixed steps");

  host.setPaused(true);
  host.tick(1.0);
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 200.0 / 60.0,
                "pause blocks updates");

  host.reset();
  host.tick(host.fixedDt);
  require(host.audio().paused(), "reset retains the current pause policy");
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 0.0, "reset stays paused");
  host.setPaused(false);
  host.tick(host.fixedDt);
  require(!host.audio().paused(), "resume restores audio after reset");
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 100.0 / 60.0,
                "resume after reset starts at the initial state");
}

void testPointerMotionAfterEdges() {
  glyph::input::InputSystem input;
  input.setPointerDown(true, {12, 23});
  input.setPointerPosition({34, 45});
  input.beginTick();
  require(input.pointerPressed() && input.pointerPosition().x == 12 && input.pointerPosition().y == 23,
          "press retains its coordinates despite later motion");
  input.beginTick();
  require(input.pointerHeld() && !input.pointerPressed() &&
              input.pointerPosition().x == 34 && input.pointerPosition().y == 45,
          "drag catches up on the next tick");

  input.setPointerDown(false, {56, 67});
  input.setPointerPosition({78, 89});
  input.beginTick();
  require(input.pointerReleased() && input.pointerPosition().x == 56 && input.pointerPosition().y == 67,
          "release retains its coordinates despite later motion");
  input.beginTick();
  require(!input.pointerHeld() && !input.pointerReleased() &&
              input.pointerPosition().x == 78 && input.pointerPosition().y == 89,
          "hover catches up on the next tick");
}

void testInputBridge() {
  glyph::game::GameHost host;
  host.loadSource(R"(
    (game input-test
      :title "Input Test"
      :size [100 100]
      :initial initial
      :update update
      :view view)

    (def initial {:taps 0 :px 0})

    (defn update [dt state]
      (if (pressed? :tap)
        (assoc state
          :taps (+ (:taps state) 1)
          :px (pointer-x))
        state))

    (defn view [state]
      empty)
  )");

  const auto tap = host.vm().interner().intern(":tap");
  host.input().beginFrame();
  host.input().setPointerDown(true, glyph::Vec2{42.0f, 9.0f});
  host.input().setActionDown(tap, true);
  host.tick(1.0 / 60.0);

  requireNumber(host.state().map()->at(host.vm().interner().intern(":taps")), 1.0, "input press observed");
  requireNumber(host.state().map()->at(host.vm().interner().intern(":px")), 42.0, "pointer x observed");

  host.input().beginFrame();
  host.tick(1.0 / 60.0);
  requireNumber(host.state().map()->at(host.vm().interner().intern(":taps")), 1.0,
                "pressed is frame-local");
}

void testHaptics() {
  glyph::game::GameHost host;
  host.loadSource(movingRectGame());
  auto& vm = host.vm();
  const auto check = [&](const char* source, float strength, unsigned ms) {
    require(vm.evalSource(source).kind == glyph::script::ValueKind::Nil, source);
    require(vm.pendingHaptic && vm.pendingHaptic->strength == strength &&
            vm.pendingHaptic->milliseconds == ms, source);
  };
  check("(haptic/play)", 0.6f, 50);
  check("(haptic/play :light)", 0.3f, 25);
  check("(haptic/play :medium)", 0.6f, 50);
  check("(haptic/play :heavy)", 1, 100);
  check("(haptic/play 0.75 :duration 0.125)", 0.75f, 125);
  check("(haptic/stop)", 0, 0);
  check("(haptic/play 0)", 0, 0);
  check("(haptic/play :light :duration 5)", 0.3f, 5000);
  for (auto source : {"(haptic/play :bad)", "(haptic/play -1)", "(haptic/play 1.1)",
                      "(haptic/play 1 :duration)", "(haptic/play 1 :duration 0)",
                      "(haptic/play 1 :duration 6)", "(haptic/play 1 :time 1)"}) {
    try {
      vm.evalSource(source);
      require(false, source);
    } catch (const glyph::script::RuntimeError&) {
      require(vm.pendingHaptic->milliseconds == 5000, "invalid pulse preserves previous request");
    }
  }
  host.loadSource(movingRectGame());
  require(!vm.pendingHaptic, "new game clears pending feedback");
}

void testAssetsRenderingAndAudioQueue() {
  glyph::game::GameHost host;
  host.loadSource(R"(
    (game asset-audio-test
      :title "Asset Audio Test"
      :size [160 120]
      :assets {:hero "assets/hero.png"
               :tiles {:path "assets/sheets/tiles.png"
                       :frames {:coin [32 16 12 14]
                                :door [64 16 24 32]}
                       :grid {:tile [8 10]
                              :spacing [1 2]
                              :margin [3 4]
                              :frames {:grass [2 3]}}}
               :main "assets/main.ttf"
               :hit "assets/hit.wav"
               :theme "assets/theme.ogg"}
      :initial initial
      :update update
      :view view)

    (def initial {:played false})

    (defn update [dt state]
      (if (:played state)
        state
        (do
          (sound/play :hit :volume 0.5 :pitch 1.25)
          (music/play :theme :volume 0.25)
          (music/set-volume 0.75)
          (assoc state :played true))))

    (defn view [state]
      (group
        (sprite :image :hero :x 10 :y 20)
        (sprite :image :tiles :src :coin :x 40 :y 20)
        (sprite :image :tiles :src :grass :x 60 :y 20)
        (text :font :main :value "Ready" :x 2 :y 3)))
  )");

  require(host.assets().assets().size() == 5, "asset manifest loaded");
  const auto hero = host.vm().interner().intern(":hero");
  const auto tiles = host.vm().interner().intern(":tiles");
  const auto coin = host.vm().interner().intern(":coin");
  const auto grass = host.vm().interner().intern(":grass");
  const auto mainFont = host.vm().interner().intern(":main");
  const auto hit = host.vm().interner().intern(":hit");
  const auto theme = host.vm().interner().intern(":theme");

  require(host.assets().texture(hero).id != 0, "texture asset resolved");
  require(host.assets().texture(tiles).id != 0, "atlas texture asset resolved");
  const auto* coinFrame = host.assets().frame(tiles, coin);
  require(coinFrame != nullptr, "atlas frame resolved");
  require(coinFrame->x == 32 && coinFrame->y == 16 && coinFrame->w == 12 && coinFrame->h == 14,
          "atlas frame rect");
  const auto* grassFrame = host.assets().frame(tiles, grass);
  require(grassFrame != nullptr, "grid atlas frame resolved");
  require(grassFrame->x == 21 && grassFrame->y == 40 && grassFrame->w == 8 && grassFrame->h == 10,
          "grid atlas frame rect");
  require(host.assets().font(mainFont).id != 0, "font asset resolved");
  require(host.assets().sound(hit).id != 0, "sound asset resolved");
  require(host.assets().music(theme).id != 0, "music asset resolved");

  host.tick(1.0 / 60.0);
  require(host.audio().commands().size() == 3, "audio commands queued");
  require(host.audio().commands()[0].type == glyph::audio::AudioCommandType::PlaySound,
          "sound/play queues sound");
  require(host.audio().commands()[0].asset == hit, "sound asset id");
  require(host.audio().commands()[0].handle.id == host.assets().sound(hit).id, "sound handle");
  require(std::fabs(host.audio().commands()[0].volume - 0.5f) < 0.000001f, "sound volume");
  require(std::fabs(host.audio().commands()[0].pitch - 1.25f) < 0.000001f, "sound pitch");
  require(host.audio().commands()[1].type == glyph::audio::AudioCommandType::PlayMusic,
          "music/play queues music");
  require(host.audio().commands()[1].handle.id == host.assets().music(theme).id, "music handle");
  require(host.audio().commands()[2].type == glyph::audio::AudioCommandType::SetMusicVolume,
          "music/set-volume queues volume");

  const auto commands = host.renderView();
  require(commands.size() == 4, "sprite, atlas sprites, and text commands");
  require(commands[0].type == glyph::render::DrawCommandType::Sprite, "sprite command");
  require(commands[0].asset.id == host.assets().texture(hero).id, "sprite texture handle");
  require(commands[1].type == glyph::render::DrawCommandType::Sprite, "atlas sprite command");
  require(commands[1].asset.id == host.assets().texture(tiles).id, "atlas sprite texture handle");
  require(commands[1].hasSourceRect, "atlas sprite source rect enabled");
  require(commands[1].sourceRect.x == 32 && commands[1].sourceRect.y == 16 &&
              commands[1].sourceRect.w == 12 && commands[1].sourceRect.h == 14,
          "atlas sprite source rect");
  require(commands[2].type == glyph::render::DrawCommandType::Sprite, "grid atlas sprite command");
  require(commands[2].hasSourceRect, "grid atlas sprite source rect enabled");
  require(commands[2].sourceRect.x == 21 && commands[2].sourceRect.y == 40 &&
              commands[2].sourceRect.w == 8 && commands[2].sourceRect.h == 10,
          "grid atlas sprite source rect");
  require(commands[3].type == glyph::render::DrawCommandType::Text, "text command");
  require(commands[3].asset.id == host.assets().font(mainFont).id, "text font handle");

  host.audio().flush();
  require(host.audio().commands().empty(), "audio flush clears queue");
}

void testHotReloadPreservesStateAndSwapsCode() {
  glyph::game::GameHost host;
  host.loadSource(reloadableGame("#fff"));
  host.tick(1.0 / 60.0);
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 1.0, "pre-reload state");

  glyph::render::FrameCommands frames;
  host.renderFrame(frames);
  auto first = frames.current().data();
  host.renderFrame(frames);
  host.renderFrame(frames);
  require(first == frames.current().data(), "third frame reuses first buffer");
  const auto beforeCommands = host.renderView();
  require(beforeCommands[0].color == "#fff", "initial view color");

  const auto result = host.reloadSourcePreservingState(reloadableGame("#f55"));
  require(result.success, "hot reload succeeds");
  require(host.lastReloadError().empty(), "reload error clears on success");
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 1.0, "reload preserves state");
  require(glyph::script::valueToString(host.state().map()->at(host.vm().interner().intern(":tag")),
                                       host.vm().interner()) == ":same",
          "reload re-interns state keywords");

  const auto afterCommands = host.renderView();
  host.renderFrame(frames);
  require(beforeCommands[0].color == "#fff" && frames.current()[0].color == "#f55", "owned frame survives reload");
  require(afterCommands[0].color == "#f55", "reload swaps view code");

  host.tick(1.0 / 60.0);
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 2.0, "reloaded update still runs");
}

void testForcedReload() {
  using glyph::game::GameHost;
  using glyph::game::ReloadMode;
  const auto root = std::filesystem::temp_directory_path() /
      ("glyph-force-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  require(std::filesystem::create_directory(root), "create reload fixture");
  std::ofstream(root / "root.glyph") << movingRectGame();
  std::ofstream(root / "child.glyph") << "(random/seed 17)" << reloadableGame("#fff");
  glyph::runtime::RuntimeShell shell(root / "root.glyph");
  shell.host().navigation().push("child.glyph");
  require(shell.processNavigation(), "push child for forced reload");
  auto& host = shell.host();
  const auto firstDraw = host.vm().randomUnit();
  shell.tick(1.5 * GameHost::fixedDt);
  require(!shell.reloadIfChanged() && shell.reload().success, "forced preserve without source edits");
  auto x = [&] { return host.state().map()->at(host.vm().interner().intern(":x")).number; };
  require(x() == 1, "preserve by default");
  shell.pause();
  shell.input().setWindowFocused(false);
  shell.setActionDown(":tap", true);
  shell.setPointerDown(true, {1, 2});
  shell.setAxis(":move-x", 1);
  host.vm().evalSource("(profile/set :score 8) (navigation/pop) (haptic/play) (music/stop)");
  require(shell.reload(ReloadMode::Reset).success, "forced reset without source edits");
  require(shell.sceneDepth() == 2 && shell.paused() && host.audio().paused() &&
          !shell.input().windowFocused(), "reset preserves focus, pause and scene depth");
  require(x() == 0 && host.vm().randomUnit() == firstDraw, "reset uses initial state and compiled seed");
  require(host.navigation().commands().empty() && host.audio().commands().empty() && !host.vm().pendingHaptic,
          "reset clears pending effects");
  requireNumber(host.vm().evalSource("(profile/get :score 0)"), 8, "reset preserves progress");
  host.tick(GameHost::fixedDt);
  require(x() == 0, "host stays paused");
  shell.resume();
  shell.tick(0.75 * GameHost::fixedDt);
  require(x() == 0, "reset clears fractional time");
  shell.tick(0.5 * GameHost::fixedDt);
  require(x() == 1 && !shell.input().pointerHeld() && !host.vm().evalSource("(pressed? :tap)").boolean &&
          !host.vm().evalSource("(axis :move-x)").number, "reset clears gameplay input");
  std::filesystem::remove_all(root);
}

std::string migratingGame(const std::string& hook) {
  return R"(
    (game reloadable :title "Changed" :size [160 120]
      :initial {:x 20 :new :default} :migrate migrate :update advance :view draw)
    (defn advance [dt s] s)
    (defn draw [s] empty)
  )" + hook;
}

void testReloadMigration() {
  using glyph::game::ReloadMode;
  glyph::game::GameHost host;
  glyph::profile::ProfileStore store;
  host.setProfile(&store);
  host.loadSource(reloadableGame("#fff"));
  host.tick(glyph::game::GameHost::fixedDt);
  const auto changed = migratingGame(R"(
    (defn migrate [old initial]
      (do (profile/set :count (+ 1 (profile/get :count 0)))
          (assoc initial :x (:x old))))
  )");
  require(host.reloadSource(changed).success, "migrate remapped old state into new defaults");
  const auto& fields = *host.state().map();
  auto key = [&](const char* name) { return host.vm().interner().intern(name); };
  require(fields.at(key(":x")).number == 1 && fields.at(key(":new")).id == key(":default") &&
          !fields.contains(key(":tag")), "hook adds new defaults and removes obsolete fields");
  const auto invalid = host.reloadSource(migratingGame("(defn migrate [only] only)"));
  require(!invalid.success && invalid.error.find(":migrate") != std::string::npos, "reject wrong migration arity");
  require(host.reloadSource(changed, ReloadMode::Reset).success &&
          host.state().map()->at(key(":x")).number == 20, "reset bypasses migration");
  requireNumber(host.vm().evalSource("(profile/get :count 0)"), 1, "migration committed exactly once");
}

void testReloadRollback() {
  using glyph::game::GameHost;
  using glyph::game::ReloadMode;
  const auto path = std::filesystem::temp_directory_path() /
      ("glyph-migration-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  int writes = 0;
  glyph::profile::ProfileStore store(path, [&] { ++writes; });
  GameHost host, control;
  host.setProfile(&store);
  std::string source = reloadableGame("#fff");
  source.insert(source.find(":title"), ":profile-schema 1 ");
  for (auto* game : {&host, &control}) {
    game->loadSource(source);
    game->vm().seedRandom(32);
    game->vm().evalSource(R"((navigation/push "old.glyph") (music/stop) (haptic/play :light))");
  }
  host.vm().evalSource("(profile/set :score 7)");
  const auto bytes = readFile(path);
  const auto candidate = [&](const std::string& last) {
    auto changed = migratingGame(R"(
      (defn migrate [old initial]
        (do (profile/set :score 9) (random/seed 10) (navigation/pop) (music/stop)
            (haptic/play :heavy) )" + last + "))");
    changed.insert(changed.find(":title"), ":profile-schema 1 ");
    return changed;
  };
  auto reject = [&](const std::string& code, const std::string& diagnostic) {
    for (auto* game : {&host, &control}) {
      game->input().setActionDown(game->vm().interner().intern(":tap"), true);
      game->input().setActionDown(game->vm().interner().intern(":tap"), false);
      game->input().setPointerDown(true, {1, 2});
      game->input().setPointerDown(false, {3, 4});
    }
    const auto result = host.reloadSource(code, ReloadMode::Preserve, "game.glyph",
        [](const std::string&) { return std::optional<std::string>{}; });
    require(!result.success && result.error.find(diagnostic) != std::string::npos, "reload failed at intended stage");
    require(writes == 1 && readFile(path) == bytes && readFile(path.string() + ".bak") == bytes,
            "rejection leaves both saves and notifications unchanged");
    requireNumber(host.vm().evalSource("(profile/get :score 0)"), 7, "migration failure leaves memory unchanged");
    require(host.vm().randomUnit() == control.vm().randomUnit(), "rejection preserves next random draw");
    require(host.navigation().commands().size() == 1 &&
            host.navigation().commands().front().target == control.navigation().commands().front().target &&
            host.audio().commands().size() == control.audio().commands().size() &&
            host.vm().pendingHaptic && host.vm().pendingHaptic->strength == control.vm().pendingHaptic->strength,
            "pending effects survive rejection");
    for (bool press : {true, false}) {
      host.tick(GameHost::fixedDt);
      control.tick(GameHost::fixedDt);
      require(glyph::script::valueEquals(host.state(), control.state()), "old update still runs after rejection");
      for (auto* game : {&host, &control}) {
        const auto tap = game->vm().interner().intern(":tap");
        require(press ? game->input().pressed(tap) && game->input().pointerPressed()
                      : game->input().released(tap) && game->input().pointerReleased(),
                "rejecting a candidate leaves queued input intact");
      }
    }
  };
  reject("(include \"missing.glyph\")" + source, "missing.glyph");
  auto invalid = source;
  invalid.insert(invalid.find(":title"), ":assets 3 ");
  reject(invalid, "asset manifest");
  reject(candidate("(missing)"), "undefined symbol");
  std::filesystem::create_directory(path.string() + ".tmp");
  reject(candidate("initial"), "could not be saved");
  std::filesystem::remove(path.string() + ".tmp");
  require(host.reloadSource(candidate("initial")).success && writes == 2, "successful hook publishes once");
  requireNumber(host.vm().evalSource("(profile/get :score 0)"), 9, "hook sees staged profile after identity check");
  std::filesystem::remove(path);
  std::filesystem::remove(path.string() + ".bak");
}

void testReloadEffects() {
  const auto path = std::filesystem::temp_directory_path() /
      ("glyph-reload-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  int writes = 0;
  glyph::profile::ProfileStore store(path, [&] { ++writes; });
  glyph::game::GameHost host;
  host.setProfile(&store);
  host.loadSource(movingRectGame());
  host.vm().evalSource("(profile/set :score 7) (navigation/push \"old.glyph\") (music/stop)");
  auto result = host.reloadSourcePreservingState(R"(
    (profile/set :score 123) (navigation/pop) (music/stop) (missing)
  )");
  require(!result.success, "broken reload rejected");
  requireNumber(host.vm().evalSource("(profile/get :score 0)"), 7, "failed reload preserves profile");
  require(writes == 1 && glyph::profile::ProfileStore(path).get(
              ":score", glyph::script::Value::nil(), host.vm().interner()).number == 7,
          "failed reload leaves disk and notifications untouched");
  require(host.navigation().commands().size() == 1 && host.audio().commands().size() == 1,
          "failed reload preserves pending effects");
  const auto changes = R"((profile/set :score 8) (profile/set :score (+ 1 (profile/get :score 0))))";
  std::filesystem::create_directory(path.string() + ".tmp");
  require(!host.reloadSourcePreservingState(changes + movingRectGame()).success && writes == 1,
          "failed save aborts reload");
  std::filesystem::remove(path.string() + ".tmp");
  require(host.reloadSourcePreservingState(changes + movingRectGame()).success && writes == 2,
          "dependent writes publish once");
  requireNumber(host.vm().evalSource("(profile/get :score 0)"), 9, "successful reload commits staged writes");
  std::filesystem::remove(path);
  std::filesystem::remove(path.string() + ".bak");
}

void testReloadInput() {
  glyph::game::GameHost host;
  host.loadSource(movingRectGame());
  auto action = [&](const char* name) { return host.vm().interner().intern(name); };
  auto& input = host.input();
  input.setAxis(action(":move-x"), 1);
  input.setActionDown(action(":held"), true);
  input.setPointerDown(true, {10, 15});
  input.beginTick();
  input.setPointerPosition({22, 27});
  input.setActionDown(action(":tap"), true);
  input.setActionDown(action(":tap"), false);
  require(host.reloadSourcePreservingState(R"((def extra [:new :other :third]) (def axis-at-load (axis :move-x)))" + movingRectGame()).success,
          "reload with different symbol order");
  requireNumber(host.vm().evalSource("axis-at-load"), 1, "candidate sees remapped input");
  require(input.axis(action(":move-x")) == 1 && input.held(action(":held")), "reload preserves axes and held buttons");
  input.setActionDown(action(":held"), true);
  input.beginTick();
  require(input.pointerHeld() && !input.pointerPressed() && input.pointerStartPosition().x == 10 &&
          input.pointerPosition().y == 27, "preserve in-flight pointer contact and motion");
  input.setPointerDown(false, {28, 30});
  require(!input.pressed(action(":held")) && input.pressed(action(":tap")), "preserve physical state and queued press");
  input.beginTick();
  require(input.released(action(":tap")) && input.pointerReleased() && input.pointerStartPosition().x == 10,
          "preserve queued release and physical pointer state");
}

void testHotReloadFailureKeepsOldCodeRunning() {
  glyph::game::GameHost host;
  host.loadSource(reloadableGame("#fff"));
  host.tick(1.0 / 60.0);

  const auto result = host.reloadSourcePreservingState("(game broken");
  require(!result.success, "bad reload fails");
  require(!host.lastReloadError().empty(), "bad reload stores error");
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 1.0,
                "bad reload preserves current state");
  require(host.renderView()[0].color == "#fff", "bad reload preserves old view");

  host.tick(1.0 / 60.0);
  requireNumber(host.state().map()->at(host.vm().interner().intern(":x")), 2.0,
                "bad reload keeps old update running");

  const auto recovery = host.reloadSourcePreservingState(reloadableGame("#0f0"));
  require(recovery.success, "reload recovers after failure");
  require(host.lastReloadError().empty(), "recovery clears error");
  require(host.renderView()[0].color == "#0f0", "recovery swaps view");
}

void testNavigationCommandsQueueFromScript() {
  glyph::game::GameHost host;
  host.loadSource(R"(
    (game nav-test
      :title "Nav Test"
      :size [160 120]
      :initial initial
      :update update
      :view view)

    (def initial {:phase 0})

    (defn update [dt state]
      (case (:phase state)
        0 (do
            (navigation/push "perfect-shot/game.glyph")
            (assoc state :phase 1))
        1 (do
            (navigation/pop)
            (assoc state :phase 2))
        else state))

    (defn view [state] empty)
  )");

  host.tick(1.0 / 60.0);
  require(host.navigation().commands().size() == 1, "navigation push queued");
  require(host.navigation().commands()[0].type == glyph::game::NavigationCommandType::Push,
          "push command type");
  require(host.navigation().commands()[0].target == "perfect-shot/game.glyph", "push target");

  host.navigation().clear();
  host.tick(1.0 / 60.0);
  require(host.navigation().commands().size() == 1, "navigation pop queued");
  require(host.navigation().commands()[0].type == glyph::game::NavigationCommandType::Pop,
          "pop command type");
}

void testArcadeExampleScenesCompileAndRender() {
  const auto root = repoRoot();
  const std::vector<std::filesystem::path> scenes{
      root / "examples/arcade/index.glyph",
      root / "examples/arcade/asteroid-belt/game.glyph",
      root / "examples/arcade/chef-chaos/game.glyph",
      root / "examples/arcade/circuit-keep/game.glyph",
      root / "examples/arcade/crown-cavern/game.glyph",
      root / "examples/arcade/fishing-cove/game.glyph",
      root / "examples/arcade/fussball-fever/game.glyph",
      root / "examples/arcade/lane-dodger/game.glyph",
      root / "examples/arcade/particle-swirl/game.glyph",
      root / "examples/arcade/perfect-shot/game.glyph",
      root / "examples/arcade/platform-hop/game.glyph",
      root / "examples/arcade/ski-slalom/game.glyph",
      root / "examples/arcade/stack-tower/game.glyph",
      root / "examples/arcade/tank-siege/game.glyph",
  };

  for (const auto& scene : scenes) {
    glyph::game::GameHost host;
    host.loadSource(readFile(scene), scene.string());
    host.tick(1.0 / 60.0);
    require(!host.renderView().empty(), "arcade scene renders " + scene.string());
    require(!host.assets().assets().empty(), "arcade scene has assets " + scene.string());
    for (const auto& asset : host.assets().assets()) {
      const std::filesystem::path assetPath(asset.path);
      if (!assetPath.is_absolute()) {
        require(std::filesystem::exists(scene.parent_path() / assetPath),
                "arcade asset exists " + (scene.parent_path() / assetPath).string());
      }
    }
  }
}

} // namespace

int main() {
  try {
    testConsoleDiagnostics();
    testWindowScale();
    testProfileSchema();
    testPauseOwnership();
    testMilestoneAcceptanceGameLoop();
    testAccumulatorPauseAndReset();
    testPointerMotionAfterEdges();
    testInputBridge();
    testHaptics();
    testAssetsRenderingAndAudioQueue();
    testHotReloadPreservesStateAndSwapsCode();
    testForcedReload();
    testReloadMigration();
    testReloadRollback();
    testReloadEffects();
    testReloadInput();
    testHotReloadFailureKeepsOldCodeRunning();
    testNavigationCommandsQueueFromScript();
    testArcadeExampleScenesCompileAndRender();
  } catch (const glyph::script::ScriptError& error) {
    std::cerr << "ScriptError: " << error.what() << '\n';
    return 1;
  }

  std::cout << "glyph game host tests passed\n";
  return 0;
}
