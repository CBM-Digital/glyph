#pragma once

#include "assets/AssetManager.h"
#include "audio/AudioSystem.h"
#include "game/GameInstance.h"
#include "game/NavigationSystem.h"
#include "input/InputSystem.h"
#include "render/DrawCommand.h"
#include "render/RenderCompiler.h"
#include "script/VM.h"
#include "runtime/FrameProfile.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace glyph::game {

enum class ReloadMode { Preserve, Reset };

struct ReloadResult {
  bool success = false;
  std::string error;
};

class GameHost {
public:
  static constexpr double fixedDt = 1.0 / 60.0;

  GameHost();

  void loadSource(std::string_view source, std::string file = "<game>",
                  const script::VM::SourceReader& read = {});
  ReloadResult reloadSource(std::string_view source, ReloadMode mode = ReloadMode::Preserve,
                            std::string file = "<game>", const script::VM::SourceReader& read = {});
  ReloadResult reloadSourcePreservingState(std::string_view source, std::string file = "<game>",
                                           const script::VM::SourceReader& read = {});
  void reset();
  void setProfile(profile::ProfileStore* profile) { profile_ = profile; vm_.setProfile(profile); }
  using AssetReader = std::function<std::optional<std::vector<std::uint8_t>>(const std::string&)>;
  using ConfigureVM = std::function<void(script::VM&)>;
  void setVMInitializer(ConfigureVM configure) { configure_ = std::move(configure); }
  void setAssetReader(AssetReader reader) { assetReader_ = std::move(reader); }
  void setPaused(bool paused);

  // Standalone hosts own their clock. A shell calls fixedUpdate directly.
  void tick(double deltaSeconds);
  void fixedUpdate(runtime::FrameProfile* profile = nullptr);
  std::vector<render::DrawCommand> renderView(script::Value* viewTree = nullptr,
                                               runtime::FrameProfile* profile = nullptr);

  const GameDefinition& definition() const;
  const script::Value& state() const;
  void setState(script::Value state);

  script::VM& vm();
  input::InputSystem& input();
  assets::AssetManager& assets();
  audio::AudioSystem& audio();
  NavigationSystem& navigation();
  const std::string& lastReloadError() const;

  void renderFrame(render::FrameCommands& frame, runtime::FrameProfile* profile = nullptr);

private:
  std::vector<render::DrawCommand> evaluateView(script::Value* viewTree, runtime::FrameProfile* profile,
                                                render::FrameCommands* frame);
  struct LoadedScript {
    script::VM vm;
    GameDefinition definition;
    assets::AssetManager assets;
  };

  struct ReloadContext {
    profile::ProfileStore* profile;
    NavigationSystem navigation;
    input::InputSystem input;
    audio::AudioSystem audio;
  };
  LoadedScript compileSource(std::string_view source, std::string file,
                             const script::VM::SourceReader& read, ReloadContext* reload = nullptr);
  script::Value metadataField(script::VM& vm, const script::Value& metadata, std::string_view key);
  script::Value resolveMetadataValue(script::VM& vm, const script::Value& value, std::string_view fieldName);
  GameDefinition extractDefinition(script::VM& vm, const script::Value& metadata);
  [[noreturn]] void fail(std::string_view message) const;

  ConfigureVM configure_;
  AssetReader assetReader_;
  profile::ProfileStore* profile_ = nullptr;
  script::VM vm_;
  input::InputSystem input_;
  assets::AssetManager assets_;
  audio::AudioSystem audio_;
  NavigationSystem navigation_;
  GameInstance instance_;
  double standaloneAccumulator_ = 0;
  std::string lastReloadError_;
};

} // namespace glyph::game
