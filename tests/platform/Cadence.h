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
