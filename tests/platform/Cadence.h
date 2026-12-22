#include "script/Error.h"
#include "platform/SDLQueuedWake.h"
#include <thread>

static void testCadence() {
  for (int hz : {30, 60, 90, 120}) {
    platform::SDLState sdl;
    runtime::RuntimeShell shell(GLYPH_SOURCE_DIR "/tests/benchmarks/scenarios/dense.glyph");
    profile::ImageStore images({}, ":dense");
    if (!platform::presentationDue(sdl, 0)) throw std::runtime_error("missing initial presentation");
    sdl.redrawRequested = false;
    int views = 0;
    for (int i = 1; i <= 2 * hz; ++i) {
      shell.beginFrame();
      platform::advanceSimulation(sdl, shell, images, {}, 1.0 / hz + (i == 1 ? 1e-10 : 0));
      if (platform::presentationDue(sdl, double(i) / hz)) {
        ++views;
        sdl.redrawRequested = false;
      }
      shell.endFrame();
      const int wait = platform::waitMilliseconds(sdl, shell, double(i) / hz, 0);
      if (wait < 1 || wait > 17 || platform::waitMilliseconds(sdl, shell, double(i) / hz, .020))
        throw std::runtime_error("spin or double wait");
    }
    if (shell.host().state().number != 120 || views != std::min(hz * 2, 120))
      throw std::runtime_error("fixed updates or duplicate views");
    bool running = true;
    SDL_Event event{};
    for (auto window : {SDL_WINDOWEVENT_RESIZED, SDL_WINDOWEVENT_EXPOSED, SDL_WINDOWEVENT_FOCUS_GAINED}) {
      event.type = SDL_WINDOWEVENT;
      event.window.event = window;
      platform::consumeEvent(sdl, shell, event, running);
      if (!platform::presentationDue(sdl, 2)) throw std::runtime_error("window redraw");
      sdl.redrawRequested = false;
    }
    for (auto type : {SDL_RENDER_DEVICE_RESET, SDL_RENDER_TARGETS_RESET}) {
      event.type = type;
      platform::consumeEvent(sdl, shell, event, running);
      if (!platform::presentationDue(sdl, 2)) throw std::runtime_error("reset redraw");
      sdl.redrawRequested = false;
    }
    sdl.png.handoff = std::make_shared<media::Transfer>();
    platform::advanceSimulation(sdl, shell, images, {}, 0);
    if (!platform::presentationDue(sdl, 2)) throw std::runtime_error("export redraw");
  }
}

static void testCadenceWake() {
  platform::SDLState sdl;
  runtime::RuntimeShell shell(GLYPH_SOURCE_DIR "/tests/benchmarks/scenarios/dense.glyph");
  profile::ImageStore images({}, ":dense");
  sdl.input.controllerId = 4;
  bool running = true;
  auto send = [&](Uint32 type, Uint8 window = 0) {
    SDL_Event e{};
    e.type = type;
    if (type == SDL_WINDOWEVENT) e.window.event = window;
    if (type == SDL_CONTROLLERBUTTONDOWN || type == SDL_CONTROLLERBUTTONUP) {
      e.cbutton.which = 4;
      e.cbutton.button = SDL_CONTROLLER_BUTTON_A;
    }
    if (type == SDL_MOUSEMOTION) e.motion.x = 23;
    sdl.redrawRequested = false;
    platform::consumeEvent(sdl, shell, e, running);
    if (!platform::presentationDue(sdl, 1)) throw std::runtime_error("event did not wake");
  };
  auto advance = [&](double dt) {
    platform::advanceSimulation(sdl, shell, images, {}, dt);
    shell.endFrame();
    shell.beginFrame();
  };
  const auto confirm = shell.host().vm().interner().intern(":confirm");
  shell.beginFrame();
  send(SDL_CONTROLLERBUTTONDOWN);
  advance(0);
  send(SDL_CONTROLLERBUTTONUP);
  advance(0);
  for (int i = 0; i < 3; ++i) {
    platform::advanceSimulation(sdl, shell, images, {}, game::GameHost::fixedDt);
    if (shell.input().pressed(confirm) != (i == 0) || shell.input().released(confirm) != (i == 1))
      throw std::runtime_error("controller edge lost or repeated");
    shell.endFrame();
    shell.beginFrame();
  }
  send(SDL_MOUSEBUTTONDOWN);
  advance(game::GameHost::fixedDt);
  send(SDL_MOUSEMOTION);
  advance(game::GameHost::fixedDt);
  if (!shell.input().pointerHeld() || shell.input().pointerPosition().x != 23)
    throw std::runtime_error("drag interrupted");
  send(SDL_WINDOWEVENT, SDL_WINDOWEVENT_HIDDEN);
  send(SDL_WINDOWEVENT, SDL_WINDOWEVENT_FOCUS_GAINED);
  send(SDL_WINDOWEVENT, SDL_WINDOWEVENT_MINIMIZED);
  send(SDL_WINDOWEVENT, SDL_WINDOWEVENT_SHOWN);
  send(SDL_APP_DIDENTERBACKGROUND);
  send(SDL_WINDOWEVENT, SDL_WINDOWEVENT_RESTORED);
  advance(20);
  if (!sdl.lifecycle.backgrounded || shell.input().pointerHeld() || shell.host().state().number != 5)
    throw std::runtime_error("background drag or tick");
  send(SDL_APP_DIDENTERFOREGROUND);
  if (!sdl.lifecycle.resetClock || sdl.lifecycle.backgrounded || !shell.paused())
    throw std::runtime_error("restoration clock or pause");
  platform::resumeFromMenu(sdl, shell);
  advance(20);
  if (shell.host().state().number != 20) throw std::runtime_error("foreground stall clamp");
}

static void testQueuedWake() {
  SDL_SetMainReady();
  if (SDL_Init(SDL_INIT_EVENTS)) throw std::runtime_error(SDL_GetError());
  {
    platform::SDLQueuedWake wake;
    SDL_Event event{};
    while (SDL_PollEvent(&event)) {}
    if (wake.wait(1)) throw std::runtime_error("idle pump triggered a wake");
    event.type = SDL_USEREVENT;
    if (SDL_PushEvent(&event) != 1 || !wake.wait(0))
      throw std::runtime_error("missed queued event");
    if (SDL_PollEvent(&event) != 1 || event.type != SDL_USEREVENT || SDL_PollEvent(&event))
      throw std::runtime_error("queued event lost or repeated");

    std::thread producer([] {
      SDL_Delay(5);
      SDL_Event event{};
      event.type = SDL_CONTROLLERBUTTONDOWN;
      SDL_PushEvent(&event);
    });
    const bool woke = wake.wait(1000);
    producer.join();
    if (!woke || SDL_PollEvent(&event) != 1 || event.type != SDL_CONTROLLERBUTTONDOWN ||
        SDL_PollEvent(&event) || wake.wait(1))
      throw std::runtime_error("producer wake lost or repeated");
  }
  SDL_Quit();
}

static void testWindowFps() {
  constexpr double dt = game::GameHost::fixedDt;
  for (int fps : {15, 30, 60}) {
    for (int hz : {30, 60, 90, 120}) {
      platform::SDLState sdl;
      runtime::RuntimeShell shell(GLYPH_SOURCE_DIR "/tests/benchmarks/scenarios/dense.glyph");
      profile::ImageStore images({}, ":dense");
      auto& vm = shell.host().vm();
      if (vm.foregroundFps) throw std::runtime_error("new scene must start automatic");
      const auto setRate = "(window/fps " + std::to_string(fps) + ")";
      auto frame = [&](double now, double elapsed) {
        shell.beginFrame();
        platform::advanceSimulation(sdl, shell, images, {}, elapsed);
        const bool draw = platform::presentationDue(sdl, now, vm.foregroundFps);
        if (draw) sdl.redrawRequested = false;
        shell.endFrame();
        return draw;
      };
      vm.evalSource(setRate);
      if (!frame(0, 0)) throw std::runtime_error("initial capped draw");
      int views = 0;
      for (int i = 1; i <= 2 * hz; ++i) {
        vm.evalSource(setRate);
        views += frame(double(i) / hz, 1.0 / hz + (i == 1 ? 1e-10 : 0));
      }
      if (views != 2 * std::min(hz, fps) || shell.host().state().number != 120)
        throw std::runtime_error("window/fps changed ticks or reset its deadline");
      vm.evalSource("(window/fps :auto)");
      if (!frame(2 + dt, dt) || vm.foregroundFps) throw std::runtime_error("auto reset");
    }
  }

  runtime::RuntimeShell shell(GLYPH_SOURCE_DIR "/tests/benchmarks/scenarios/dense.glyph");
  auto& host = shell.host();
  host.vm().evalSource("(window/fps 15)");
  for (auto args : {"", "0", "16", "30.5", ":slow", "true", "15 30"}) {
    try {
      host.vm().evalSource(std::string("(window/fps ") + args + ")");
      throw std::runtime_error("invalid window/fps accepted");
    } catch (const script::ScriptError&) {}
    if (host.vm().foregroundFps != 15) throw std::runtime_error("invalid call changed fps");
  }
  platform::SDLState sdl;
  profile::ImageStore images({}, ":dense");
  auto draw = [&](double now) {
    if (!platform::presentationDue(sdl, now, host.vm().foregroundFps)) return false;
    sdl.redrawRequested = false;
    return true;
  };
  if (!draw(0)) throw std::runtime_error("initial view missing");
  bool running = true;
  SDL_Event key{};
  key.type = SDL_KEYDOWN;
  key.key.keysym.sym = SDLK_SPACE;
  shell.beginFrame();
  platform::consumeEvent(sdl, shell, key, running);
  platform::advanceSimulation(sdl, shell, images, {}, 0);
  if (!draw(.005)) throw std::runtime_error("input delayed by cap");
  shell.endFrame();
  shell.beginFrame();
  platform::advanceSimulation(sdl, shell, images, {}, dt);
  if (!draw(dt) || !shell.input().pressed(host.vm().interner().intern(":confirm")))
    throw std::runtime_error("first interactive update delayed");
  shell.endFrame();
  platform::advanceSimulation(sdl, shell, images, {}, dt);
  if (draw(2 * dt)) throw std::runtime_error("wake leaked into ordinary frame");
  SDL_Event expose{};
  expose.type = SDL_WINDOWEVENT;
  expose.window.event = SDL_WINDOWEVENT_EXPOSED;
  platform::consumeEvent(sdl, shell, expose, running);
  if (!draw(.035)) throw std::runtime_error("expose throttled");
  sdl.png.handoff = std::make_shared<media::Transfer>();
  platform::advanceSimulation(sdl, shell, images, {}, 0);
  if (!draw(.040)) throw std::runtime_error("export throttled");
  sdl.png.handoff.reset();
  host.vm().evalSource("(window/unfocused :continue :fps 30 :mute true)");
  sdl.lifecycle.blurred = true;
  platform::syncWindow(sdl, shell);
  if (!draw(1) || draw(1 + dt) || !draw(1 + 2 * dt) || !sdl.output.focusMuted)
    throw std::runtime_error("unfocused policy precedence");
  sdl.lifecycle.blurred = false;
  platform::syncWindow(sdl, shell);
  platform::advanceSimulation(sdl, shell, images, {}, dt);
  if (!draw(2) || host.vm().foregroundFps != 15) throw std::runtime_error("focus restore");
  if (host.reloadSourcePreservingState("(window/fps 30) (").success || host.vm().foregroundFps != 15)
    throw std::runtime_error("failed reload changed fps");
  const std::string source = R"(
    (game dense :title "Reload" :size [32 32] :initial 0 :update step :view draw)
    (defn step [dt n] (do (window/fps 30) (+ n 1)))
    (defn draw [n] (clear "#000")))";
  if (!host.reloadSourcePreservingState(source).success || host.vm().foregroundFps)
    throw std::runtime_error("preserving reload inherited fps");
  shell.tick(dt);
  if (host.vm().foregroundFps != 30 ||
      !host.reloadSource("(window/fps 60)\n" + source, game::ReloadMode::Reset).success ||
      host.vm().foregroundFps != 60)
    throw std::runtime_error("update or reset rate");
}

static void testCappedPixelsAndSound() {
  SDL_SetMainReady();
  SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
  if (SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
  platform::SDLState sdl;
  sdl.window = SDL_CreateWindow("FPS", 0, 0, 320, 180, SDL_WINDOW_HIDDEN);
  sdl.renderer = SDL_CreateRenderer(sdl.window, -1, SDL_RENDERER_SOFTWARE);
  if (!sdl.renderer) throw std::runtime_error(SDL_GetError());
  SDL_RenderSetLogicalSize(sdl.renderer, 320, 180);
  for (auto scene : {"moving", "still", "update"}) {
    std::vector<Uint32> reference;
    for (auto rate : {":auto", "15", "30", "60"}) {
      runtime::RuntimeShell shell(std::filesystem::path(GLYPH_SOURCE_DIR "/tests/benchmarks/scenarios") /
                                  (std::string("cadence-") + scene + ".glyph"));
      auto& host = shell.host();
      host.vm().evalSource(std::string("(window/fps ") + rate + ")");
      sdl.lifecycle = {};
      sdl.redrawRequested = true;
      const int cap = host.vm().foregroundFps;
      const auto first = sdl.nextPresentation;
      for (int tick = 0; tick <= 120; ++tick) {
        shell.beginFrame();
        if (tick) {
          shell.tick(game::GameHost::fixedDt);
          sdl.lifecycle.tickPending = true;
          if (host.audio().commands().size() != (tick % 60 == 1 ? 1u : 0u))
            throw std::runtime_error("capped sound command drift");
          host.audio().flush();
        }
        if (platform::presentationDue(sdl, tick / 60.0, cap)) {
          sdl.presentation.present(sdl, shell, false);
          sdl.redrawRequested = false;
        }
        shell.endFrame();
      }
      if (host.state().number != 120 || sdl.nextPresentation - first != 1u + 2u * (cap ? cap : 60))
        throw std::runtime_error("capped presentation count or state");
      std::vector<Uint32> pixels(320 * 180);
      if (SDL_RenderReadPixels(sdl.renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, pixels.data(), 320 * 4))
        throw std::runtime_error(SDL_GetError());
      if (reference.empty()) reference = pixels;
      else if (pixels != reference) throw std::runtime_error("capped pixels changed");
      sdl.capture.reset();
    }
  }
  SDL_DestroyRenderer(sdl.renderer);
  SDL_DestroyWindow(sdl.window);
  SDL_Quit();
}
