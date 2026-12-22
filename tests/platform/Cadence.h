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

#include "platform/SDLQueuedWake.h"
#include <thread>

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
