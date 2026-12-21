#include "runtime/RuntimeShell.h"

#include "script/Error.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <system_error>
#include <utility>

namespace glyph::runtime {
namespace {

std::filesystem::path canonicalSceneRoot(const std::filesystem::path& gameFile) {
  std::error_code ec;
  auto root = std::filesystem::weakly_canonical(std::filesystem::absolute(gameFile).parent_path(), ec);
  return ec ? std::filesystem::absolute(gameFile.parent_path()) : root;
}

bool hasDrivePrefix(std::string_view path) {
  return path.size() >= 2 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':';
}

std::optional<std::string> normalizeVirtualPath(std::string path) {
  std::replace(path.begin(), path.end(), '\\', '/');
  if (path.empty() || path[0] == '/' || hasDrivePrefix(path)) {
    return std::nullopt;
  }

  std::vector<std::string> parts;
  std::size_t start = 0;
  while (start <= path.size()) {
    const std::size_t end = path.find('/', start);
    const std::string part = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (!part.empty() && part != ".") {
      if (part == "..") {
        if (parts.empty()) {
          return std::nullopt;
        }
        parts.pop_back();
      } else {
        parts.push_back(part);
      }
    }
    if (end == std::string::npos) {
      break;
    }
    start = end + 1;
  }

  std::string normalized;
  for (const auto& part : parts) {
    if (!normalized.empty()) {
      normalized += '/';
    }
    normalized += part;
  }
  return normalized.empty() ? std::nullopt : std::optional<std::string>(normalized);
}

std::string parentPath(std::string_view path) {
  const std::size_t slash = path.find_last_of('/');
  return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash));
}

std::optional<std::string> resolveVirtualPath(std::string_view currentFile, const std::string& target) {
  std::string candidate;
  const auto currentParent = parentPath(currentFile);
  if (!currentParent.empty()) {
    candidate = currentParent + '/';
  }
  candidate += target;
  return normalizeVirtualPath(std::move(candidate));
}

bool hasGlyphExtension(std::string_view path) {
  constexpr std::string_view extension = ".glyph";
  return path.size() >= extension.size() && path.substr(path.size() - extension.size()) == extension;
}

std::optional<std::string> resolveScenePath(const assets::IAssetSource& assetSource,
                                            const std::string& currentFile,
                                            const std::string& target,
                                            std::string& error) {
  if (target.empty()) {
    error = "navigation target is empty";
    return std::nullopt;
  }

  const auto candidate = resolveVirtualPath(currentFile, target);
  if (!candidate) {
    error = "navigation target escapes the game bundle: " + target;
    return std::nullopt;
  }
  if (!hasGlyphExtension(*candidate)) {
    error = "navigation target must be a .glyph file";
    return std::nullopt;
  }
  if (!assetSource.exists(*candidate)) {
    error = "navigation target does not exist: " + target;
    return std::nullopt;
  }
  return candidate;
}

} // namespace

RuntimeShell::RuntimeShell(std::filesystem::path entryFile) { loadGameBundle(std::move(entryFile)); }

RuntimeShell::RuntimeShell(std::shared_ptr<assets::IAssetSource> assetSource, std::string entryPath) {
  loadGameBundle(std::move(assetSource), std::move(entryPath));
}

void RuntimeShell::loadGameBundle(std::filesystem::path entryFile) {
  bundleRoot_ = canonicalSceneRoot(entryFile);
  loadGameBundle(std::make_shared<assets::FilesystemAssetSource>(bundleRoot_),
                 entryFile.filename().generic_string());
}

void RuntimeShell::loadGameBundle(std::shared_ptr<assets::IAssetSource> assetSource, std::string entryPath) {
  if (!assetSource) {
    throw script::RuntimeError("runtime shell requires an asset source");
  }
  auto normalizedEntry = normalizeVirtualPath(std::move(entryPath));
  if (!normalizedEntry) {
    throw script::RuntimeError("game entry path escapes the game bundle");
  }

  if (const auto* filesystemSource = dynamic_cast<const assets::FilesystemAssetSource*>(assetSource.get())) {
    bundleRoot_ = filesystemSource->root();
  } else {
    bundleRoot_.clear();
  }

  assetSource_ = std::move(assetSource);
  scenes_.clear();
  navigationError_.clear();
  scenes_.push_back(loadSceneFile(*normalizedEntry));
  paused_ = false;
  accumulator_ = 0;
}

void RuntimeShell::openProfile(const std::filesystem::path& path) {
  const auto& game = host().definition();
  if (game.profileSchema) {
    setProfile(std::make_shared<profile::ProfileStore>(
        path, std::string(host().vm().interner().resolve(game.id)), game.profileSchema));
  } else {
    setProfile(std::make_shared<profile::ProfileStore>(path));
  }
}

void RuntimeShell::setProfile(std::shared_ptr<profile::ProfileStore> profile) {
  profile_ = std::move(profile);
  for (auto& scene : scenes_) scene->host.setProfile(profile_.get());
}

void RuntimeShell::beginFrame() {
  ++host().vm().resourceFrame;
  host().input().beginFrame();
}

Inventory RuntimeShell::vmResources() const {
  Inventory result;
  for (std::size_t i = 0; i < scenes_.size(); ++i) {
    auto& vm = scenes_[i]->host.vm();
    auto scene = std::to_string(i);
    for (auto& [name, map] : vm.colorMaps) {
      auto& row = result.emplace_back("color_map", scene + "/" + std::to_string(name),
                                      map.pixels.width, map.pixels.height);
      row.decodedBytes = map.pixels.rgb.size();
      row.usage = map.usage;
    }
    const auto& png = vm.capture->png.sourcePixels();
    if (!png.rgba.empty())
      result.emplace_back("png_source", scene, png.width, png.height).decodedBytes = png.rgba.size();
  }
  return result;
}

void RuntimeShell::tick(double deltaSeconds) { advance(deltaSeconds); }

void RuntimeShell::advance(double deltaSeconds, const StepHooks& hooks) {
  // Menu navigation can be requested while paused or before a full step accrues.
  transition(hooks);
  if (paused_) return;
  constexpr double dt = game::GameHost::fixedDt;
  accumulator_ += deltaSeconds;
  while (accumulator_ >= dt) {
    host().fixedUpdate(hooks.profile);
    accumulator_ -= dt;
    if (hooks.afterUpdate) hooks.afterUpdate();
    transition(hooks);
    if (paused_) {
      // Do not replay paused ticks on resume. Keep only the fractional carry.
      accumulator_ = std::fmod(accumulator_, dt);
      break;
    }
  }
}

void RuntimeShell::transition(const StepHooks& hooks) {
  if (host().navigation().commands().empty()) return;
  const bool changed = processNavigation();
  if (!navigationError_.empty() && hooks.onNavigationDiagnostic)
    hooks.onNavigationDiagnostic(navigationError_);
  if (changed && hooks.onSceneActivated) hooks.onSceneActivated();
}

std::vector<render::DrawCommand> RuntimeShell::renderView(FrameProfile* profile) {
  return host().renderView(nullptr, profile);
}

void RuntimeShell::endFrame() { host().input().endFrame(); }

void RuntimeShell::pause() { setPaused(true); }

void RuntimeShell::resume() { setPaused(false); }

void RuntimeShell::setPaused(bool paused) {
  paused_ = paused;
  host().setPaused(paused);
}

bool RuntimeShell::paused() const { return paused_; }

void RuntimeShell::setActionDown(std::string_view action, bool down) {
  host().input().setActionDown(internAction(action), down);
}

void RuntimeShell::setAxis(std::string_view action, float value) {
  host().input().setAxis(internAction(action), value);
}

void RuntimeShell::setPointerDown(bool down, Vec2 position) { host().input().setPointerDown(down, position); }

void RuntimeShell::setPointerPosition(Vec2 position) { host().input().setPointerPosition(position); }

void RuntimeShell::setSwipe(input::SwipeDirection direction) { host().input().setSwipe(direction); }

bool RuntimeShell::processNavigation() {
  auto& navigation = host().navigation();
  if (navigation.commands().empty()) return false;
  const auto command = navigation.commands().front();
  navigationError_.clear();
  if (navigation.conflict()) {
    navigationError_ = currentScenePath() +
        " requested multiple transitions in one tick. Only the first was considered. "
        "Issue at most one navigation/push or navigation/pop per tick.";
  }
  navigation.clear();

  if (command.type == game::NavigationCommandType::Push) {
    if (scenes_.size() >= 32) {
      navigationError_ = "Scene depth limit reached (32). Pop a scene before pushing another.";
      return false;
    }
    std::string error;
    const auto target = resolveScenePath(*assetSource_, currentScenePath(), command.target, error);
    std::unique_ptr<Scene> next;
    if (target) {
      try {
        next = loadSceneFile(*target);
      } catch (const script::ScriptError& failure) {
        error = failure.what();
      }
    }
    if (!next) {
      if (!navigationError_.empty()) navigationError_ += " ";
      navigationError_ += error;
      return false;
    }
    input().clear();
    scenes_.push_back(std::move(next));
  } else {
    if (scenes_.size() == 1) return false;
    scenes_.pop_back();
    input().clear();
  }
  host().setPaused(paused_);
  return true;
}

game::GameHost& RuntimeShell::host() { return currentScene().host; }

const game::GameHost& RuntimeShell::host() const { return currentScene().host; }

input::InputSystem& RuntimeShell::input() { return host().input(); }

const std::filesystem::path& RuntimeShell::bundleRoot() const { return bundleRoot_; }

const std::filesystem::path& RuntimeShell::currentSceneFile() const { return currentScene().file; }

const std::string& RuntimeShell::currentScenePath() const { return currentScene().path; }

std::string RuntimeShell::assetLocation(const std::string& assetPath) const {
  auto resolved = resolveVirtualPath(currentScenePath(), assetPath);
  if (!resolved) {
    return {};
  }
  return *resolved;
}

std::filesystem::path RuntimeShell::assetPath(const std::string& assetPath) const {
  const auto location = assetLocation(assetPath);
  if (location.empty()) {
    return {};
  }
  if (auto physical = assetSource_->physicalPath(location)) {
    return *physical;
  }
  return std::filesystem::path(location);
}

const assets::IAssetSource& RuntimeShell::assetSource() const { return *assetSource_; }

std::optional<std::string> RuntimeShell::readAssetText(const std::string& assetPath) const {
  const auto location = assetLocation(assetPath);
  if (location.empty()) {
    return std::nullopt;
  }
  return assetSource_->readText(location);
}

std::optional<std::vector<std::uint8_t>> RuntimeShell::readAssetBytes(const std::string& assetPath) const {
  const auto location = assetLocation(assetPath);
  if (location.empty()) {
    return std::nullopt;
  }
  return assetSource_->readBytes(location);
}

bool RuntimeShell::assetExists(const std::string& assetPath) const {
  const auto location = assetLocation(assetPath);
  return !location.empty() && assetSource_->exists(location);
}

std::size_t RuntimeShell::sceneDepth() const { return scenes_.size(); }

const std::string& RuntimeShell::statusError() const {
  return navigationError_.empty() ? currentScene().statusError : navigationError_;
}

void RuntimeShell::setStatusError(std::string error) {
  navigationError_.clear();
  currentScene().statusError = std::move(error);
}

void RuntimeShell::clearStatusError() { setStatusError({}); }

RuntimeShell::Scene& RuntimeShell::currentScene() {
  if (scenes_.empty()) {
    throw script::RuntimeError("runtime shell has no loaded game bundle");
  }
  return *scenes_.back();
}

const RuntimeShell::Scene& RuntimeShell::currentScene() const {
  if (scenes_.empty()) {
    throw script::RuntimeError("runtime shell has no loaded game bundle");
  }
  return *scenes_.back();
}

std::unique_ptr<RuntimeShell::Scene> RuntimeShell::loadSceneFile(const std::string& scenePath) const {
  auto scene = std::make_unique<Scene>();
  scene->path = scenePath;
  if (auto physical = assetSource_->physicalPath(scenePath)) {
    scene->file = *physical;
  } else {
    scene->file = std::filesystem::path(scenePath);
  }

  scene->host.setAssetReader([source = assetSource_, scenePath](const std::string& path) {
    auto location = resolveVirtualPath(scenePath, path);
    return location ? source->readBytes(*location) : std::nullopt;
  });
  scene->host.setVMInitializer(configure_);
  scene->host.setProfile(profile_.get());
  loadSources(*scene, std::nullopt);
  return scene;
}

game::ReloadResult RuntimeShell::loadSources(Scene& scene, std::optional<game::ReloadMode> reload) const {
  SourceTimes observed;
  auto read = [&](const std::string& path) {
    observed[path] = assetSource_->lastWriteTime(path);
    return assetSource_->readText(path);
  };
  auto source = read(scene.path);
  game::ReloadResult result{true, {}};
  if (!source) {
    if (!reload) throw script::RuntimeError("unable to open " + scene.path);
    result = {false, "unable to open " + scene.path};
  } else if (reload) {
    result = scene.host.reloadSource(*source, *reload, scene.path, read);
  } else {
    scene.host.loadSource(*source, scene.path, read);
  }
  // On failure keep watching both the live graph and any newly missing file.
  if (!result.success) observed.merge(scene.sources);
  scene.sources = std::move(observed);
  return result;
}

game::ReloadResult RuntimeShell::reload(game::ReloadMode mode) {
  auto result = loadSources(currentScene(), mode);
  if (result.success && mode == game::ReloadMode::Reset) accumulator_ = 0;
  return result;
}

std::optional<game::ReloadResult> RuntimeShell::reloadIfChanged() {
  auto& scene = currentScene();
  bool changed = false;
  for (auto& [path, previous] : scene.sources) {
    auto current = assetSource_->lastWriteTime(path);
    if (current != previous) {
      previous = current;
      changed = true;
    }
  }
  if (!changed) return std::nullopt;
  return reload();
}

StringId RuntimeShell::internAction(std::string_view action) {
  return host().vm().interner().intern(std::string(action));
}

} // namespace glyph::runtime
