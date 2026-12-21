#include "runtime/AllocationProfile.h"
#include "runtime/RuntimeShell.h"

#include "script/FunctionProfile.h"
#include "script/Error.h"
#include <cstdio>
#include <thread>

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

static int soak(const char* path) {
  using namespace glyph;
  using namespace std::chrono;
  runtime::AllocationProfile allocations;
  script::FunctionProfile functions;
  script::FunctionProfile::Session session(functions);
  runtime::FrameProfiler profiler;
  runtime::RuntimeShell shell(path);
  const auto start = steady_clock::now();
  std::size_t baseline = 0, sites = 0;
  for (int i = 1; i <= 108000; ++i) {
    shell.beginFrame();
    shell.advance(1.0 / 60, {.profile = &profiler.pending});
    shell.renderView(&profiler.pending);
    shell.endFrame();
    std::this_thread::sleep_until(start + microseconds(i * 1000000LL / 60));
    profiler.finish(steady_clock::now());
    if (i % 3600) continue;
    std::size_t live = allocations.snapshot().total.live;
    std::printf("%d frames %.3f seconds %zu intervals %zu sites %llu overflow %zu live\n",
                i, duration<double>(steady_clock::now() - start).count(), profiler.size(),
                functions.functions.size(), (unsigned long long)functions.overflow.calls, live);
    std::fflush(stdout);
    if (!baseline) {
      baseline = live;
      sites = functions.functions.size();
    }
    if (profiler.size() != runtime::FrameProfiler::capacity || functions.functions.size() != sites ||
        functions.overflow.calls || live != baseline) return 1;
  }
  return 0;
}

int main(int argc, char** argv) {
  using namespace glyph;
  if (argc == 3 && std::string_view(argv[2]) == "--soak") return soak(argv[1]);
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
