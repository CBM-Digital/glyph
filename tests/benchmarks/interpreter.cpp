// Fixed simulation time, no display, audio or sleeps. Run beside game.glyph.
#include "runtime/RuntimeShell.h"

#include <chrono>
#include <cstdio>
#include <stdexcept>

int main() try {
  glyph::runtime::RuntimeShell shell("game.glyph");
  using Clock = std::chrono::steady_clock;
  int frame = 0;
  for (int batch = 0; batch <= 5; ++batch) {
    Clock::duration update{}, view{};
    for (int i = 0; i < 120; ++i) {
      shell.beginFrame();
      const auto start = Clock::now();
      shell.tick(1.0 / 60);
      const auto middle = Clock::now();
      const auto commands = shell.renderView();
      const auto end = Clock::now();
      shell.endFrame();
      update += middle - start;
      view += end - middle;
      ++frame;
      if (commands.size() != 121 || commands[1].x != frame % 360)
        throw std::runtime_error("unexpected dots frame");
    }
    if (batch) {
      using Milliseconds = std::chrono::duration<double, std::milli>;
      std::printf("ms/frame %.4f %.4f\n", Milliseconds(update).count() / 120,
                  Milliseconds(view).count() / 120);
    }
  }
  return 0;
} catch (const std::exception& error) {
  std::fprintf(stderr, "%s\n", error.what());
  return 1;
}
