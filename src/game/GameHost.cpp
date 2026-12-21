#include "runtime/AllocationProfile.h"
#include "game/GameHost.h"

#include "script/Error.h"
#include "profile/ProfileStore.h"
#include "assets/ColorMap.h"
#include "assets/AssetSource.h"

#include <cmath>
#include <string>

namespace glyph::game {
namespace {

double vectorNumber(const script::Value& vector, std::size_t index, std::string_view field) {
  if (vector.kind != script::ValueKind::Vector || vector.vector()->size() <= index ||
      (*vector.vector())[index].kind != script::ValueKind::Number) {
    throw script::RuntimeError(std::string(field) + " must be a numeric vector");
  }
  return (*vector.vector())[index].number;
}

// Each candidate VM owns its cache, so a failed hot reload cannot replace live maps.
void installColorSampler(script::VM& vm, GameHost::AssetReader reader) {
  using namespace script;
  auto sample = [reader = std::move(reader)]
      (VM& vm, const std::vector<Value>& args) mutable {
    if (args[0].kind != ValueKind::Keyword || args[1].kind != ValueKind::Number ||
        args[2].kind != ValueKind::Number)
      throw RuntimeError("color/sample expects an image keyword and two coordinates");
    const auto image = args[0].id;
    auto entry = vm.colorMaps.find(image);
    if (entry == vm.colorMaps.end()) {
      const auto game = vm.globals()->lookup(vm.interner().intern("__game__"));
      if (!game || game->kind != ValueKind::Map) throw RuntimeError("color/sample requires a game declaration");
      const auto manifest = game->map()->find(vm.interner().intern(":assets"));
      if (manifest == game->map()->end()) throw RuntimeError("color/sample requires an asset manifest");
      assets::AssetManager assets;
      assets.loadManifest(manifest->second, vm.interner());
      const auto* asset = assets.info(image);
      if (!asset || asset->type != assets::AssetType::Texture)
        throw RuntimeError("color/sample expects a declared texture");
      const auto bytes = reader(asset->path);
      if (!bytes) throw RuntimeError("unable to read color map: " + asset->path);
      auto start = runtime::ResourceUse::Clock::now();
      auto map = assets::ColorMap::decode(*bytes, asset->path);
      entry = vm.colorMaps.emplace(image, VM::SampleMap{std::move(map), {}}).first;
      entry->second.usage.decodeMs = runtime::ResourceUse::elapsed(start);
      entry->second.usage.access(false, vm.resourceFrame);
    } else entry->second.usage.access(true, vm.resourceFrame);
    return Value::stringValue(entry->second.pixels.sample(args[1].number, args[2].number));
  };
  vm.defineGlobal("color/sample", Value::nativeValue(vm.interner().intern("color/sample"), std::move(sample), 3, 3));
}

} // namespace

GameHost::GameHost() {
  vm_.setInputSystem(&input_);
  vm_.setAudioSystem(&audio_);
  vm_.setNavigationSystem(&navigation_);
  audio_.setAssetManager(&assets_);
}

void GameHost::loadSource(std::string_view source, std::string file,
                          const script::VM::SourceReader& read) {
  LoadedScript loaded = compileSource(source, std::move(file), read);
  vm_ = std::move(loaded.vm);
  vm_.setInputSystem(&input_);
  vm_.setAudioSystem(&audio_);
  vm_.setNavigationSystem(&navigation_);
  assets_ = std::move(loaded.assets);
  navigation_.clear();
  instance_.definition = std::move(loaded.definition);
  reset();
  lastReloadError_.clear();
}

ReloadResult GameHost::reloadSourcePreservingState(std::string_view source, std::string file,
                                                   const script::VM::SourceReader& read) {
  return reloadSource(source, ReloadMode::Preserve, std::move(file), read);
}

ReloadResult GameHost::reloadSource(std::string_view source, ReloadMode mode, std::string file,
                                    const script::VM::SourceReader& read) {
  try {
    std::optional<profile::ProfileTransaction> transaction;
    if (profile_) transaction.emplace(*profile_);
    ReloadContext reload{transaction && !instance_.definition.profileSchema ? &transaction->staged() : nullptr,
                         navigation_, input_, {}};
    if (mode == ReloadMode::Reset) {
      reload.input = {};
      reload.input.setWindowFocused(input_.windowFocused());
    }
    LoadedScript loaded = compileSource(source, std::move(file), read, &reload);
    const auto& current = instance_.definition;
    if (instance_.active && (current.profileSchema || loaded.definition.profileSchema) &&
        (current.profileSchema != loaded.definition.profileSchema ||
         vm_.interner().resolve(current.id) != loaded.vm.interner().resolve(loaded.definition.id))) {
      fail("restart required to change game id or :profile-schema");
    }
    script::Value nextState;
    if (mode == ReloadMode::Preserve) {
      nextState = script::remapValue(instance_.state, vm_.interner(), loaded.vm.interner(), script::Transfer::Reload);
      loaded.vm.restoreRandom(vm_.randomState());
      if (instance_.active && loaded.definition.migrateFn.function()) {
        // Only now is the protected profile identity known. The hook sees the
        // same staged store as compilation and never writes through to live data.
        if (transaction) loaded.vm.setProfile(&transaction->staged());
        nextState = loaded.vm.call(loaded.definition.migrateFn, {nextState, loaded.definition.initialState});
      }
      if (transaction && !transaction->commit()) fail(profile_->error());
    } else {
      // Reset starts from the compiled seed and discards compilation effects,
      // including staged progress. Focus and pause belong to the live session.
      nextState = loaded.definition.initialState;
      reload.navigation.clear();
      loaded.vm.pendingHaptic.reset();
      standaloneAccumulator_ = 0;
    }
    loaded.vm.setProfile(profile_);
    input_ = std::move(reload.input);
    navigation_ = std::move(reload.navigation);
    vm_ = std::move(loaded.vm);
    vm_.setInputSystem(&input_);
    vm_.setAudioSystem(&audio_);
    vm_.setNavigationSystem(&navigation_);
    assets_ = std::move(loaded.assets);
    instance_.definition = std::move(loaded.definition);
    instance_.state = std::move(nextState);
    instance_.active = true;
    audio_.setAssetManager(&assets_);
    audio_.flush();
    lastReloadError_.clear();
    return ReloadResult{true, ""};
  } catch (const script::ScriptError& error) {
    lastReloadError_ = error.what();
    return ReloadResult{false, lastReloadError_};
  }
}

GameHost::LoadedScript GameHost::compileSource(std::string_view source, std::string file,
                                               const script::VM::SourceReader& read, ReloadContext* reload) {
  LoadedScript loaded;
  auto reader = assetReader_;
  if (!reader) {
    auto root = std::filesystem::absolute(file).parent_path();
    reader = [source = assets::FilesystemAssetSource(root)](const std::string& path) {
      return source.readBytes(path);
    };
  }
  installColorSampler(loaded.vm, std::move(reader));
  // A candidate's top-level forms run before we can verify its profile identity.
  if (reload) {
    loaded.vm.setProfile(reload->profile);
    loaded.vm.setNavigationSystem(&reload->navigation);
    reload->input.remapActions(vm_.interner(), loaded.vm.interner());
    loaded.vm.setInputSystem(&reload->input);
    // Validate audio calls in isolation. Activation flushes compile-time audio.
    loaded.vm.setAudioSystem(&reload->audio);
  } else {
    if (!instance_.active || !instance_.definition.profileSchema) loaded.vm.setProfile(profile_);
    loaded.vm.setInputSystem(&input_);
    loaded.vm.setAudioSystem(&audio_);
    loaded.vm.setNavigationSystem(&navigation_);
  }
  if (configure_) configure_(loaded.vm);
  if (read || file.starts_with("<")) {
    loaded.vm.evalSource(source, std::move(file), read);
  } else {
    const auto entry = std::filesystem::absolute(file);
    assets::FilesystemAssetSource files(entry.parent_path());
    loaded.vm.evalSource(source, entry.filename().generic_string(),
                         [&](const std::string& path) { return files.readText(path); });
  }

  const auto metadata = loaded.vm.globals()->lookup(loaded.vm.interner().intern("__game__"));
  if (!metadata || metadata->kind != script::ValueKind::Map) {
    fail("script did not declare a game");
  }

  loaded.definition = extractDefinition(loaded.vm, *metadata);
  loaded.assets.loadManifest(loaded.definition.assetManifest, loaded.vm.interner());
  if (!reload) loaded.vm.setProfile(profile_);
  return loaded;
}

void GameHost::reset() {
  instance_.state = instance_.definition.initialState;
  standaloneAccumulator_ = 0.0;
  instance_.active = true;
  // Pause is session state and survives resetting the simulation.
  audio_.setAssetManager(&assets_);
  audio_.flush();
}

void GameHost::setPaused(bool paused) {
  if (instance_.paused == paused) return;
  instance_.paused = paused;
  if (paused) {
    input_.clear();
    audio_.pauseAll();
  } else {
    audio_.resumeAll();
  }
}

void GameHost::tick(double deltaSeconds) {
  if (!instance_.active || instance_.paused) {
    return;
  }

  standaloneAccumulator_ += deltaSeconds;
  while (standaloneAccumulator_ >= fixedDt) {
    fixedUpdate();
    standaloneAccumulator_ -= fixedDt;
  }
}

void GameHost::fixedUpdate(runtime::FrameProfile* profile) {
  if (!instance_.active || instance_.paused) return;
  using Clock = runtime::FrameProfile::Clock;
  const auto start = profile ? Clock::now() : Clock::time_point{};
  input_.beginTick();
  vm_.capture->png.controls.clear();
  instance_.state = vm_.call(instance_.definition.updateFn,
                            {script::Value::numberValue(fixedDt), instance_.state});
  if (profile) {
    profile->update += runtime::FrameProfile::since(start);
    ++profile->ticks;
    profile->steps += vm_.stepsUsed();
    profile->slots += vm_.slotsUsed();
  }
}

std::vector<render::DrawCommand> GameHost::renderView(script::Value* viewTree, runtime::FrameProfile* profile) {
  return evaluateView(viewTree, profile, nullptr);
}

void GameHost::renderFrame(render::FrameCommands& frame, runtime::FrameProfile* profile) {
  evaluateView(nullptr, profile, &frame);
}

std::vector<render::DrawCommand> GameHost::evaluateView(script::Value* viewTree, runtime::FrameProfile* profile,
                                                        render::FrameCommands* frame) {
  if (!instance_.active) {
    if (frame) frame->discard();
    return {};
  }
  using Clock = runtime::FrameProfile::Clock;
  const auto start = profile ? Clock::now() : Clock::time_point{};
  const script::Value tree = vm_.call(instance_.definition.viewFn, {instance_.state});
  const auto middle = profile ? Clock::now() : Clock::time_point{};
  render::RenderCompiler compiler(vm_.interner(), &assets_);
  runtime::StorageScope storage(runtime::Storage::Commands);
  std::vector<render::DrawCommand> owned;
  const bool reused = frame && compiler.compileFrame(tree, *frame, vm_.globals());
  if (!frame) owned = compiler.compile(tree);
  const auto& commands = frame ? frame->current() : owned;
  if (profile) {
    profile->compile = runtime::FrameProfile::since(middle);
    profile->view = std::chrono::duration<double, std::milli>(middle - start).count();
    profile->commands = commands.size();
    profile->commandReuse = reused;
    profile->commandCapacityBytes = commands.capacity() * sizeof(render::DrawCommand);
    profile->steps += vm_.stepsUsed();
    profile->slots += vm_.slotsUsed();
  }
  if (viewTree) *viewTree = tree;
  return owned;
}

const GameDefinition& GameHost::definition() const { return instance_.definition; }

const script::Value& GameHost::state() const { return instance_.state; }

void GameHost::setState(script::Value state) { instance_.state = std::move(state); }

script::VM& GameHost::vm() { return vm_; }

input::InputSystem& GameHost::input() { return input_; }

assets::AssetManager& GameHost::assets() { return assets_; }

audio::AudioSystem& GameHost::audio() { return audio_; }

NavigationSystem& GameHost::navigation() { return navigation_; }

const std::string& GameHost::lastReloadError() const { return lastReloadError_; }

script::Value GameHost::metadataField(script::VM& vm, const script::Value& metadata, std::string_view key) {
  auto found = metadata.map()->find(vm.interner().intern(key));
  if (found == metadata.map()->end()) {
    fail(std::string("game is missing required field ") + std::string(key));
  }
  return found->second;
}

script::Value GameHost::resolveMetadataValue(script::VM& vm, const script::Value& value,
                                             std::string_view fieldName) {
  if (value.kind != script::ValueKind::Keyword) {
    return value;
  }

  std::string name(vm.interner().resolve(value.id));
  if (!name.empty() && name.front() == ':') {
    name.erase(name.begin());
  }

  auto resolved = vm.globals()->lookup(vm.interner().intern(name));
  if (!resolved) {
    fail(std::string("game field ") + std::string(fieldName) + " references undefined symbol " + name);
  }
  return *resolved;
}

GameDefinition GameHost::extractDefinition(script::VM& vm, const script::Value& metadata) {
  GameDefinition definition;

  const script::Value id = metadataField(vm, metadata, ":id");
  if (id.kind != script::ValueKind::Keyword) {
    fail("game :id must be a keyword");
  }
  definition.id = id.id;

  const script::Value title = metadataField(vm, metadata, ":title");
  if (title.kind != script::ValueKind::String) {
    fail("game :title must be a string");
  }
  definition.title = title.text;

  const script::Value size = metadataField(vm, metadata, ":size");
  definition.logicalSize.x = static_cast<float>(vectorNumber(size, 0, ":size"));
  definition.logicalSize.y = static_cast<float>(vectorNumber(size, 1, ":size"));

  const auto scale = metadata.map()->find(vm.interner().intern(":window-scale"));
  if (scale != metadata.map()->end()) {
    const auto& value = scale->second;
    if (value.kind != script::ValueKind::Number || value.number < 1 || value.number > 16 ||
        std::floor(value.number) != value.number) {
      fail("game :window-scale must be an integer from 1 to 16");
    }
    definition.windowScale = static_cast<int>(value.number);
  }

  const auto logical = metadata.map()->find(vm.interner().intern(":logical-software-frame"));
  if (logical != metadata.map()->end()) {
    if (logical->second.kind != script::ValueKind::Bool)
      fail("game :logical-software-frame must be a boolean");
    definition.logicalSoftwareFrame = logical->second.boolean;
  }

  const auto schema = metadata.map()->find(vm.interner().intern(":profile-schema"));
  if (schema != metadata.map()->end()) {
    const auto& value = schema->second;
    if (value.kind != script::ValueKind::Number || value.number < 1 || value.number > 2147483647 ||
        std::floor(value.number) != value.number) {
      fail("game :profile-schema must be an integer from 1 to 2147483647");
    }
    definition.profileSchema = static_cast<int>(value.number);
  }

  const auto touch = metadata.map()->find(vm.interner().intern(":touch-bounds"));
  if (touch != metadata.map()->end()) {
    if (touch->second.kind != script::ValueKind::Keyword ||
        vm.interner().resolve(touch->second.id) != ":cancel") {
      fail("game :touch-bounds must be :cancel when specified");
    }
    definition.cancelOutsideTouches = true;
  }

  const auto diagnostics = metadata.map()->find(vm.interner().intern(":diagnostics"));
  if (diagnostics != metadata.map()->end()) {
    if (diagnostics->second.kind != script::ValueKind::Keyword ||
        vm.interner().resolve(diagnostics->second.id) != ":console") {
      fail("game :diagnostics must be :console when specified");
    }
    definition.consoleDiagnostics = true;
  }

  const auto pause = metadata.map()->find(vm.interner().intern(":pause"));
  if (pause != metadata.map()->end()) {
    if (pause->second.kind != script::ValueKind::Keyword ||
        vm.interner().resolve(pause->second.id) != ":game") {
      fail("game :pause must be :game when specified");
    }
    definition.gameHandlesPause = true;
  }

  definition.initialState = resolveMetadataValue(vm, metadataField(vm, metadata, ":initial"), ":initial");
  definition.updateFn = resolveMetadataValue(vm, metadataField(vm, metadata, ":update"), ":update");
  definition.viewFn = resolveMetadataValue(vm, metadataField(vm, metadata, ":view"), ":view");

  if (definition.updateFn.kind != script::ValueKind::Function &&
      definition.updateFn.kind != script::ValueKind::NativeFunction) {
    fail("game :update must resolve to a function");
  }
  if (definition.viewFn.kind != script::ValueKind::Function &&
      definition.viewFn.kind != script::ValueKind::NativeFunction) {
    fail("game :view must resolve to a function");
  }

  const auto migration = metadata.map()->find(vm.interner().intern(":migrate"));
  if (migration != metadata.map()->end()) {
    definition.migrateFn = resolveMetadataValue(vm, migration->second, ":migrate");
    const auto* hook = definition.migrateFn.function();
    if (!hook || hook->code->params.size() != 2)
      fail("game :migrate must resolve to a script function taking old state and initial state");
  }

  auto assets = metadata.map()->find(vm.interner().intern(":assets"));
  definition.assetManifest = assets == metadata.map()->end() ? script::Value::nil() : assets->second;

  return definition;
}

void GameHost::fail(std::string_view message) const { throw script::RuntimeError(std::string(message)); }

} // namespace glyph::game
