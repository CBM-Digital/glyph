#pragma once

#include "assets/AssetManager.h"
#include "audio/AudioSystem.h"
#include "game/GameInstance.h"
#include "game/NavigationSystem.h"
#include "input/InputSystem.h"
#include "render/DrawCommand.h"
#include "render/RenderCompiler.h"
#include "script/VM.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace glyph::game {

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
  ReloadResult reloadSourcePreservingState(std::string_view source, std::string file = "<game>",
                                           const script::VM::SourceReader& read = {});
  void reset();
  void setProfile(profile::ProfileStore* profile) { profile_ = profile; vm_.setProfile(profile); }
  using AssetReader = std::function<std::optional<std::vector<std::uint8_t>>(const std::string&)>;
  void setAssetReader(AssetReader reader) { assetReader_ = std::move(reader); }
  void setPaused(bool paused);

  void tick(double deltaSeconds);
  std::vector<render::DrawCommand> renderView();

  const GameDefinition& definition() const;
  const script::Value& state() const;
  void setState(script::Value state);

  script::VM& vm();
  input::InputSystem& input();
  assets::AssetManager& assets();
  audio::AudioSystem& audio();
  NavigationSystem& navigation();
  const std::string& lastReloadError() const;

private:
  struct LoadedScript {
    script::VM vm;
    GameDefinition definition;
    assets::AssetManager assets;
  };

  LoadedScript compileSource(std::string_view source, std::string file,
                             const script::VM::SourceReader& read);
  script::Value metadataField(script::VM& vm, const script::Value& metadata, std::string_view key);
  script::Value resolveMetadataValue(script::VM& vm, const script::Value& value, std::string_view fieldName);
  GameDefinition extractDefinition(script::VM& vm, const script::Value& metadata);
  script::Value remapStateForReload(const script::Value& value, const StringInterner& oldInterner,
                                    StringInterner& newInterner) const;
  [[noreturn]] void fail(std::string_view message) const;

  AssetReader assetReader_;
  profile::ProfileStore* profile_ = nullptr;
  script::VM vm_;
  input::InputSystem input_;
  assets::AssetManager assets_;
  audio::AudioSystem audio_;
  NavigationSystem navigation_;
  GameInstance instance_;
  std::string lastReloadError_;
};

} // namespace glyph::game
