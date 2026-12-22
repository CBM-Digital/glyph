#pragma once

#include "assets/AssetSource.h"
#include "core/Types.h"
#include "profile/ProfileStore.h"
#include "game/GameHost.h"
#include "input/InputSystem.h"
#include "render/DrawCommand.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace glyph::runtime {

struct StepHooks {
  // Drain outgoing effects while the updating host still exists. Do not retain it.
  std::function<void()> afterUpdate;
  // Bind the incoming host before the next update in this same frame.
  std::function<void()> onSceneActivated;
  std::function<void(const std::string&)> onNavigationDiagnostic;
  FrameProfile* profile = nullptr;
};

class RuntimeShell {
public:
  RuntimeShell() = default;
  explicit RuntimeShell(std::filesystem::path entryFile);
  RuntimeShell(std::shared_ptr<assets::IAssetSource> assetSource, std::string entryPath);

  void loadGameBundle(std::filesystem::path entryFile);
  void loadGameBundle(std::shared_ptr<assets::IAssetSource> assetSource, std::string entryPath);

  void setVMInitializer(game::GameHost::ConfigureVM configure) { configure_ = std::move(configure); }
  void openProfile(const std::filesystem::path& path);
  void setProfile(std::shared_ptr<profile::ProfileStore> profile);
  const profile::ProfileStore& profile() const { return *profile_; }
  double untilTick() const { return game::GameHost::fixedDt - accumulator_; }
  void beginFrame();
  void advance(double deltaSeconds, const StepHooks& hooks = {});
  void tick(double deltaSeconds);
  std::vector<render::DrawCommand> renderView(FrameProfile* profile = nullptr);
  void endFrame();

  void pause();
  void resume();
  void setPaused(bool paused);
  bool paused() const;

  void setActionDown(std::string_view action, bool down);
  void setAxis(std::string_view action, float value);
  void setPointerDown(bool down, Vec2 position);
  void setPointerPosition(Vec2 position);
  void setSwipe(input::SwipeDirection direction);

  bool processNavigation();
  // Force recompilation of the active scene, even with no source timestamp change.
  game::ReloadResult reload(game::ReloadMode mode = game::ReloadMode::Preserve);
  std::optional<game::ReloadResult> reloadIfChanged();

  game::GameHost& host();
  const game::GameHost& host() const;
  input::InputSystem& input();

  const std::filesystem::path& bundleRoot() const;
  const std::filesystem::path& currentSceneFile() const;
  const std::string& currentScenePath() const;
  std::string assetLocation(const std::string& assetPath) const;
  std::filesystem::path assetPath(const std::string& assetPath) const;
  const assets::IAssetSource& assetSource() const;
  std::optional<std::string> readAssetText(const std::string& assetPath) const;
  std::optional<std::vector<std::uint8_t>> readAssetBytes(const std::string& assetPath) const;
  bool assetExists(const std::string& assetPath) const;
  std::size_t sceneDepth() const;
  Inventory vmResources() const;

  const std::string& statusError() const;
  void setStatusError(std::string error);
  void clearStatusError();

private:
  using SourceTimes = std::unordered_map<std::string, std::optional<std::filesystem::file_time_type>>;
  struct Scene {
    SourceTimes sources;
    game::GameHost host;
    std::string path;
    std::filesystem::path file;
    std::string statusError;
  };

  game::ReloadResult loadSources(Scene& scene, std::optional<game::ReloadMode> reload) const;
  void transition(const StepHooks& hooks);
  Scene& currentScene();
  const Scene& currentScene() const;
  std::unique_ptr<Scene> loadSceneFile(const std::string& scenePath) const;
  StringId internAction(std::string_view action);

  std::shared_ptr<assets::IAssetSource> assetSource_;
  std::filesystem::path bundleRoot_;
  std::vector<std::unique_ptr<Scene>> scenes_;
  game::GameHost::ConfigureVM configure_;
  std::string navigationError_;
  bool paused_ = false;
  double accumulator_ = 0;
  std::shared_ptr<profile::ProfileStore> profile_ = std::make_shared<profile::ProfileStore>();
};

} // namespace glyph::runtime
