#include "runtime/AllocationProfile.h"
#include "runtime/RuntimeShell.h"

#include <cstdio>

int main(int argc, char** argv) {
  using namespace glyph;
  if (argc != 2) return 2;
  runtime::AllocationProfile profile;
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
