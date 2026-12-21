#pragma once

#include "runtime/RuntimeShell.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace glyph::testing {

// Record simulation effects at the end of each update, even when several
// updates share one presentation. The fixture emits one sound per tick.
inline constexpr auto traceGame = R"(
  (game trace :title "Trace" :size [32 32] :assets {:ping "ping.wav"}
    :initial 0 :update step :view view)
  (defn step [dt state]
    (let [n (+ state 1)
          edge (cond (pressed? :tap) :press (released? :tap) :release :else :none)]
      (profile/set :count (+ (profile/get :count 0) 1))
      (sound/play :ping)
      (trace/tick n edge (held? :move) (rand-int 10000))))
  (defn view [state] empty)
)";

struct TickSample {
  std::string scene;
  double state;
  std::string edge;
  bool held;
  double draw;
  double saved;
  std::string sound;

  bool operator==(const TickSample&) const = default;
};

using SimulationTrace = std::vector<TickSample>;

inline std::string firstDifference(const SimulationTrace& expected, const SimulationTrace& actual) {
  const auto mismatch = std::mismatch(expected.begin(), expected.end(), actual.begin(), actual.end());
  if (mismatch.first == expected.end() && mismatch.second == actual.end()) return {};
  const auto describe = [](const TickSample& t) {
    return t.scene + " state=" + std::to_string(t.state) + " edge=" + t.edge +
           " held=" + std::to_string(t.held) + " draw=" + std::to_string(t.draw) +
           " saved=" + std::to_string(t.saved) + " sound=" + t.sound;
  };
  return "tick " + std::to_string(mismatch.first - expected.begin() + 1) + " expected " +
         (mismatch.first == expected.end() ? "<end>" : describe(*mismatch.first)) +
         ", got " + (mismatch.second == actual.end() ? "<end>" : describe(*mismatch.second));
}

inline void installTrace(runtime::RuntimeShell& shell, SimulationTrace& trace) {
  shell.setVMInitializer([&](script::VM& vm) {
    vm.seedRandom(12345);
    constexpr auto name = "trace/tick";
    vm.defineGlobal(name, script::Value::nativeValue(vm.interner().intern(name),
        [&](script::VM& active, const std::vector<script::Value>& args) {
          auto& names = active.interner();
          auto& audio = *active.audio();
          if (audio.commands().size() != 1 || audio.commands().front().type != audio::AudioCommandType::PlaySound)
            throw std::runtime_error("expected one sound on tick " + std::to_string(trace.size() + 1));
          const auto count = active.profile()->get(":count", script::Value::nil(), names);
          trace.push_back({shell.currentScenePath(), args[0].number, std::string(names.resolve(args[1].id)),
                           args[2].boolean, args[3].number, count.number,
                           std::string(names.resolve(audio.commands().front().asset))});
          audio.flush();
          return args[0];
        }, 4, 4));
  });
}

} // namespace glyph::testing
