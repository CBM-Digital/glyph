#include "script/Native.h"
#include <ctime>
#include <thread>

// Diagnostic only. Drive the same shell and software presenter against absolute
// deadlines. Keep cap selection and synthetic time out of the shipped player.
static void benchmarkCadence(std::string scene, std::string mode) {
  using Clock = std::chrono::steady_clock;
  const int cap = mode == "auto" || mode == "stock" || mode == "stock60" ? 0 : std::stoi(mode);
  if (cap && cap != 15 && cap != 30 && cap != 60) throw std::runtime_error("invalid cap");
  SDL_SetMainReady();
  SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
  if (SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
  platform::SDLState sdl;
  sdl.window = SDL_CreateWindow("Cadence", 0, 0, 320, 180, SDL_WINDOW_HIDDEN);
  sdl.renderer = SDL_CreateRenderer(sdl.window, -1, SDL_RENDERER_SOFTWARE);
  if (!sdl.renderer) throw std::runtime_error(SDL_GetError());
  SDL_RenderSetLogicalSize(sdl.renderer, 320, 180);
  runtime::RuntimeShell shell(std::filesystem::path(GLYPH_SOURCE_DIR "/tests/benchmarks/scenarios") /
                               ("cadence-" + scene + ".glyph"));
  auto& vm = shell.host().vm();
  vm.seedRandom(42);
  int slot = 0;
  script::installClock(vm, [&] { return std::time_t(slot / 120); }, true);
  auto action = vm.interner().intern(":confirm");
  int ticks = 0, edges = 0, sounds = 0, views = 0;
  std::clock_t cpu = 0;
  auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
  auto start = Clock::now(), previous = start;
  std::cout << "slot,work,interval,wake,audio\n";
  for (slot = 1; slot <= 2640; ++slot) {
    if (mode == "stock60" && slot % 2) continue;
    auto due = start + std::chrono::nanoseconds(slot * 1000000000LL / 120);
    std::this_thread::sleep_until(due);
    const auto before = Clock::now();
    if (slot > 240 && !cpu) cpu = std::clock();
    shell.beginFrame();
    // Alternate press/release halfway between ticks every half second.
    const int edgeSlot = slot - (mode == "stock60");
    const bool edge = edgeSlot % 60 == 31;
    if (edge) shell.setActionDown(":confirm", edgeSlot % 120 == 31);
    double audio = -1;
    shell.advance(1.0 / (mode == "stock60" ? 60 : 120), {.afterUpdate = [&] {
      ++ticks;
      if (shell.input().pressed(action) || shell.input().released(action)) ++edges;
      if (!shell.host().audio().commands().empty()) {
        if (ticks != 60 * sounds + 1) throw std::runtime_error("audio drift");
        ++sounds;
        audio = ms(Clock::now() - due);
        shell.host().audio().flush();
      }
      sdl.redrawRequested = true;
    }});
    const bool draw = edge || (cap ? slot % (120 / cap) == 0 :
        mode != "auto" || platform::presentationDue(sdl, slot / 120.0));
    if (draw) {
      sdl.presentation.present(sdl, shell, false);
      sdl.redrawRequested = false;
      if (slot > 240) ++views;
    }
    shell.endFrame();
    auto end = Clock::now();
    std::cout << slot << ',' << ms(end - before) << ',' << (draw ? ms(end - previous) : -1)
              << ',' << (edge ? ms(end - due) + (slot - edgeSlot) * 1000.0 / 120 : -1)
              << ',' << audio << '\n';
    if (draw) previous = end;
  }
  const double seconds = double(std::clock() - cpu) / CLOCKS_PER_SEC;
  std::vector<Uint32> pixels(320 * 180);
  if (SDL_RenderReadPixels(sdl.renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, pixels.data(), 320 * 4))
    throw std::runtime_error(SDL_GetError());
  Uint32 hash = 0;
  for (auto pixel : pixels) hash = hash * 31 + pixel;
  if (ticks != 1320 || shell.host().state().number != ticks || edges != 44 || sounds != 22 ||
      vm.evalSource("(:epoch (time/now))").number != 22)
    throw std::runtime_error("cadence parity");
  std::cerr << scene << ' ' << mode << ' ' << seconds << ' ' << views << ' ' << hash << '\n';
  sdl.capture.reset();
  SDL_DestroyRenderer(sdl.renderer);
  SDL_DestroyWindow(sdl.window);
  SDL_Quit();
}

// Compare idle event-pump cost without a renderer or a game. Normalize by
// elapsed time because the host can coalesce timer wakeups.
static void benchmarkIdleWait() {
  using Clock = std::chrono::steady_clock;
  SDL_SetMainReady();
  SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)) throw std::runtime_error(SDL_GetError());
  {
    platform::SDLQueuedWake wake;
    SDL_Event event;
    std::cout << "timeout_ms,method,elapsed_s,cpu_s_per_s\n";
    for (int timeout : {12, 50}) {
      for (int pair = 0; pair < 3; ++pair) {
        for (bool queued : {false, true}) {
          while (SDL_PollEvent(&event)) {}
          const auto start = Clock::now();
          const auto cpu = std::clock();
          for (int i = 0; i < 1200 / timeout; ++i) {
            const bool interrupted = queued ? wake.wait(timeout) : SDL_WaitEventTimeout(&event, timeout);
            if (interrupted || SDL_PollEvent(&event))
              throw std::runtime_error("event interrupted idle benchmark");
          }
          const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
          const double used = double(std::clock() - cpu) / CLOCKS_PER_SEC;
          std::cout << timeout << ',' << (queued ? "queued" : "SDL") << ','
                    << seconds << ',' << used / seconds << '\n';
        }
      }
    }
  }
  SDL_Quit();
}
