// Exercise direct drawing and the game's logical capture slot after resizing
// and invalidating both kinds of SDL resource.
static void testGridPixels(const std::string& driver, const char* game, const char* reference) {
  constexpr int w = 320, h = 180;
  std::vector<unsigned char> expected(w * h * 3);
  if (!std::ifstream(reference, std::ios::binary).read(reinterpret_cast<char*>(expected.data()), expected.size()))
    throw std::runtime_error("missing grid reference");
  SDL_SetMainReady();
  if (driver == "software") SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
  SDL_SetHint(SDL_HINT_RENDER_DRIVER, driver.c_str());
  if (SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
  platform::SDLState sdl;
  sdl.window = SDL_CreateWindow("Grid pixels", 0, 0, w, h, SDL_WINDOW_HIDDEN);
  sdl.renderer = SDL_CreateRenderer(sdl.window, -1,
      driver == "software" ? SDL_RENDERER_SOFTWARE : SDL_RENDERER_ACCELERATED);
  SDL_RendererInfo info{};
  if (!sdl.renderer || SDL_GetRendererInfo(sdl.renderer, &info) || driver != info.name)
    throw std::runtime_error("requested grid renderer unavailable");
  runtime::RuntimeShell shell(game);
  platform::loadSceneAssets(sdl, shell);
  auto check = [&](int scale) {
    std::vector<Uint32> pixels(w * h * scale * scale);
    SDL_Rect area{0, 0, w * scale, h * scale};
    if (SDL_RenderReadPixels(sdl.renderer, &area, SDL_PIXELFORMAT_ARGB8888, pixels.data(), area.w * 4))
      throw std::runtime_error(SDL_GetError());
    for (int y = 0; y < area.h; ++y)
      for (int x = 0; x < area.w; ++x) {
        auto i = 3 * (y / scale * w + x / scale);
        Uint32 rgb = expected[i] * 65536 + expected[i+1] * 256 + expected[i+2];
        if ((pixels[y * area.w + x] & 0xffffff) != rgb)
          throw std::runtime_error(driver + " grid mismatch at " + std::to_string(x) + "," + std::to_string(y));
      }
  };
  for (int scale : {1, 2, 1}) {
    SDL_SetWindowSize(sdl.window, w * scale, h * scale);
    SDL_PumpEvents();
    if (SDL_RenderSetLogicalSize(sdl.renderer, w, h)) throw std::runtime_error(SDL_GetError());
    platform::renderCommands(sdl, shell.host().vm().interner(), shell.renderView());
    check(scale);
    sdl.presentation.present(sdl, shell, false);
    auto slot = shell.host().vm().capture->presented;
    if (slot < 0 || SDL_SetRenderTarget(sdl.renderer, sdl.capture.slots[slot].get()))
      throw std::runtime_error("grid capture unavailable");
    check(1);
    SDL_SetRenderTarget(sdl.renderer, nullptr);
    SDL_Event reset{};
    reset.type = scale == 1 ? SDL_RENDER_TARGETS_RESET : SDL_RENDER_DEVICE_RESET;
    bool running = true;
    platform::consumeEvent(sdl, shell, reset, running);
  }
  platform::clearLoadedAssets(sdl);
  SDL_DestroyRenderer(sdl.renderer);
  SDL_DestroyWindow(sdl.window);
  SDL_Quit();
}
