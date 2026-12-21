#include "runtime/AllocationProfile.h"
#include "runtime/RuntimeShell.h"

#include "script/FunctionProfile.h"
#include "script/Error.h"
#include <cstdio>

static bool tree() {
  using namespace glyph::script;
  VM vm;
  auto root = vm.evalSource(R"(
(defn recur [n] (if (= n 0) [n] (recur (- n 1))))
(defn root [] (recur 3))
root)", "tree.glyph");
  FunctionProfile profile;
  FunctionProfile::Session session(profile);
  vm.call(root, {});
  FunctionCost sum, outer;
  std::map<std::string, int> calls;
  for (auto& [key, function] : profile.functions) {
    const auto& [name, file, line, column] = key;
    if (name == "root") {
      if (file != "tree.glyph" || line != 3 || column != 1) return false;
      outer = function.inclusive;
    }
    calls[name] += function.calls;
    sum.add(function.self);
  }
  if (calls != std::map<std::string, int>{{"root",1},{"recur",4},{"=",4},{"-",3}} ||
      !outer.requests || !outer.bytes || sum.bytes != outer.bytes || sum.requests != outer.requests ||
      !outer.ns || sum.ns != outer.ns) return false;
  try {
    vm.evalSource("(defn bad [] (+ 1 [])) (bad)");
    return false;
  } catch (const RuntimeError&) {}
  vm.call(root, {});
  if (profile.functions.at({"bad", "<input>", 1, 1}).calls != 1 ||
      profile.functions.at({"root", "tree.glyph", 3, 1}).calls != 2) return false;
  auto before = profile.functions.size();
  for (std::size_t i = 0; i < profile.capacity; ++i)
    vm.evalSource("((fn [] 0))", std::to_string(i));
  return profile.functions.size() == profile.capacity && profile.overflow.calls == before;
}

int main(int argc, char** argv) {
  using namespace glyph;
  if (argc != 2) return 2;
  runtime::AllocationProfile profile;
  if (!tree()) return 1;
  {
    auto retained = script::Value::vectorValue(std::vector<script::Value>(1024));
    auto live = profile.total.live;
    auto alias = retained;
    retained = {};
    if (live < 1024 * sizeof(script::Value) || profile.total.live != live) return 1;
  }
  if (profile.total.live) return 1;
  {
    runtime::RuntimeShell shell(argv[1]);
    runtime::Bytes start;
    for (int i = -120; i < 120; ++i) {
      if (!i) start = profile.total;
      shell.beginFrame();
      shell.tick(1.0 / 60);
      if (shell.renderView().size() != 121) return 1;
      shell.endFrame();
    }
    std::printf("Dots per frame: %llu ordinary new calls, %llu bytes requested\n",
                (unsigned long long)(profile.total.requests - start.requests) / 120,
                (unsigned long long)(profile.total.requested - start.requested) / 120);
    for (auto& bytes : profile.groups)
      if (!bytes.requests || !bytes.peak || bytes.peak > bytes.requested) return 1;
  }
  for (auto& bytes : profile.groups) if (bytes.live) return 1;
  return 0;
}
