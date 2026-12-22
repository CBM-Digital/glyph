#pragma once

#include "assets/ColorMap.h"
#include "core/StringInterner.h"
#include "runtime/Resources.h"
#include "script/Env.h"
#include "profile/ImageStore.h"
#include "media/PngExport.h"
#include "script/Value.h"

#include <functional>
#include <optional>
#include <memory>
#include <random>
#include <mutex>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace glyph::input {
class InputSystem;
}

namespace glyph::audio {
class AudioSystem;
}

namespace glyph::game {
class NavigationSystem;
}

namespace glyph::profile { class ProfileStore; }

namespace glyph::script {

struct HapticPulse {
  float strength = 0;
  std::uint32_t milliseconds = 0; // Zero cancels the current pulse.
};

struct UnfocusedPolicy {
  bool keepUpdating = false;
  bool mute = false;
  int fps = 0;
};

struct CaptureState {
  media::PngExport png;
  // The presenter never writes into the slot pinned by a live handle.
  bool supported = false;
  int presented = -1;
  int pinned = -1;
  std::shared_ptr<const Value> presentedTag, pinnedTag;
  std::shared_ptr<ImageHandle> live;
  std::shared_ptr<ImageHandle> loaded;
  Value loadedTag;
  profile::Pixels pixels;
  std::map<std::shared_ptr<ImageHandle>, profile::Pixels> previews;
  profile::ImageStore* store = nullptr;
  profile::ImageStore::Read read;
  const char* unavailable = ":no-frame";
  const char* error = nullptr;
};

enum class DispatchMode { Legacy, Strict };

class VM {
public:
  std::shared_ptr<CaptureState> capture = std::make_shared<CaptureState>();
  // Kept with the VM so a rejected reload cannot replace live pixels.
  struct SampleMap {
    assets::ColorMap pixels;
    runtime::ResourceUse usage;
  };
  std::unordered_map<StringId, SampleMap> colorMaps;
  std::uint64_t resourceFrame = 0;
  int foregroundFps = 0; // zero selects automatic presentation
  UnfocusedPolicy unfocusedPolicy;
  // A single output channel. The last request before presentation wins.
  std::optional<HapticPulse> pendingHaptic;
  struct Limits {
    std::size_t steps = 1'000'000;
    std::size_t collection = 65'536;
    std::size_t slots = 262'144;
    unsigned depth = 512;
    unsigned calls = 128;
  };
  Limits limits;
  // Read immediately after a top-level evaluation. Slots are logical work,
  // independent of allocator size classes or shared storage.
  std::size_t stepsUsed() const { return limits.steps - stepsLeft_; }
  std::size_t slotsUsed() const { return limits.slots - slotsLeft_; }
  void chargeCollection(std::size_t count);
  VM();
  ~VM();
  VM(VM&&) noexcept = default;
  VM& operator=(VM&&) noexcept;
  VM(const VM&) = delete;
  VM& operator=(const VM&) = delete;
  void setDispatchMode(DispatchMode mode) { dispatchMode_ = mode; }
  void setProfile(profile::ProfileStore* value) { profile_ = value; }
  profile::ProfileStore* profile() const { return profile_; }
  void seedRandom(std::uint32_t seed);
  double randomUnit();
  std::uint32_t randomIndex(std::uint32_t bound);
  std::mt19937 randomState() const { return random_; }
  void restoreRandom(const std::mt19937& state) { random_ = state; }

  using SourceReader = std::function<std::optional<std::string>(const std::string&)>;
  // Test suites can share syntax across independent game starts. Never
  // retain globals, closures or any other evaluated state here.
  struct ParsedProgram {
    StringInterner before, after;
    std::vector<std::pair<std::string, std::string>> sources;
    std::vector<AstPtr> program;
  };
  struct ProgramCache {
    std::mutex mutex;
    std::shared_ptr<const ParsedProgram> entry;
  };
  void setProgramCache(ProgramCache* cache) { programCache_ = cache; }
  Value evalSource(std::string_view source, std::string file = "<input>", const SourceReader& read = {});
  Value evalProgram(const std::vector<AstPtr>& program);
  Value eval(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value call(Value callee, const std::vector<Value>& args);

  void defineGlobal(std::string_view name, Value value);
  void defineGlobal(StringId name, Value value);

  StringInterner& interner();
  const StringInterner& interner() const;
  std::shared_ptr<Env> globals() const;
  void setInputSystem(const glyph::input::InputSystem* input);
  const glyph::input::InputSystem* input() const;
  void setAudioSystem(glyph::audio::AudioSystem* audio);
  glyph::audio::AudioSystem* audio() const;
  void setNavigationSystem(glyph::game::NavigationSystem* navigation);
  glyph::game::NavigationSystem* navigation() const;

private:
  struct Evaluation {
    VM& vm;
    unsigned depth, calls;
    explicit Evaluation(VM& owner);
    ~Evaluation() { vm.depth_ = depth; vm.calls_ = calls; }
  };
  void enterStep();
  Value evalStep(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalBody(const AstPtr& node, const std::shared_ptr<Env>& env);
  unsigned depth_ = 0, calls_ = 0;
  std::size_t stepsLeft_ = 0, slotsLeft_ = 0;
  void bind(const std::shared_ptr<Env>& env, StringId name, Value value);
  void collectCycles();
  void unload();
  std::vector<std::weak_ptr<Env>> candidates_;
  ProgramCache* programCache_ = nullptr;
  std::shared_ptr<Env> acquireScope(const std::shared_ptr<Env>& parent);
  void releaseScope(std::shared_ptr<Env>& scope);
  std::vector<std::shared_ptr<Env>> scopes_;
  std::vector<std::vector<Value>> arguments_;

  Value resolveSymbol(StringId id, const Env& env) const;
  Value dispatch(const Value& callee, const std::vector<Value>& args);
  Value invoke(const Value& callee, const std::vector<Value>& args);
  Value evalList(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalDef(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalDefn(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalFn(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalLet(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalIf(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalCond(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalCase(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalDo(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalFor(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalAnd(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalOr(const AstPtr& node, const std::shared_ptr<Env>& env);
  Value evalGame(const AstPtr& node, const std::shared_ptr<Env>& env);

  std::vector<StringId> readParamList(const AstPtr& node, std::string_view formName);
  bool isSymbolNamed(const AstPtr& node, std::string_view name) const;
  std::string symbolName(const AstPtr& node) const;

  profile::ProfileStore* profile_ = nullptr;
  std::mt19937 random_;
  StringInterner interner_;
  std::shared_ptr<Env> globals_;
  DispatchMode dispatchMode_ = DispatchMode::Legacy;
  std::unordered_map<StringId, Value> nativeFallbacks_;
  std::unordered_set<StringId> warnedFallbacks_;
  const glyph::input::InputSystem* input_ = nullptr;
  glyph::audio::AudioSystem* audio_ = nullptr;
  glyph::game::NavigationSystem* navigation_ = nullptr;
};

} // namespace glyph::script
