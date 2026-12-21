// Isolate allocation instrumentation from the player and other tests.
#include "runtime/RuntimeShell.h"

#include <cstdio>
#include <cstdlib>
#include <new>

namespace {
thread_local std::size_t requests, bytes;
}

void* operator new(std::size_t size) {
  if (auto* ptr = std::malloc(size ? size : 1)) {
    ++requests;
    bytes += size;
    return ptr;
  }
  throw std::bad_alloc();
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  glyph::runtime::RuntimeShell shell(argv[1]);
  glyph::render::FrameCommands commands;
  constexpr int frames = 120;
  for (int i = -frames; i < frames; ++i) {
    if (i == 0) requests = bytes = 0;
    shell.beginFrame();
    shell.tick(1.0 / 60);
    shell.host().renderFrame(commands);
    if (commands.current().size() != 121) return 1;
    shell.endFrame();
  }
  std::printf("Dots per frame: %zu ordinary new calls, %zu bytes requested\n",
              requests / frames, bytes / frames);
  // Allow for STL variation while catching a return to per-element callback
  // vectors or a tree allocation per field. Debug iterators add extra nodes.
#if defined(NDEBUG) && !defined(_GLIBCXX_DEBUG) && (!defined(_ITERATOR_DEBUG_LEVEL) || !_ITERATOR_DEBUG_LEVEL)
  if (!requests || requests > 220 * frames || bytes > 120 * 1024 * frames) return 1;
#endif
}
