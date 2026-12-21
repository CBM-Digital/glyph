// Included by SDLInputTests.cpp. The CLI writes reference data into a private
// copy of tests/parity before invoking this display-free SDL path.
static void testSimulationParity(const std::filesystem::path& root) {
  SDL_SetMainReady();
  SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
  SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) throw std::runtime_error(SDL_GetError());
  platform::SDLState sdl;
  sdl.window = SDL_CreateWindow("Root", 0, 0, 32, 32, SDL_WINDOW_HIDDEN);
  sdl.renderer = SDL_CreateRenderer(sdl.window, -1, SDL_RENDERER_SOFTWARE);
  if (!sdl.renderer) throw std::runtime_error(SDL_GetError());
  sdl.audioSpec.freq = 48000;
  sdl.audioSpec.format = AUDIO_F32SYS;
  sdl.audioSpec.channels = 2;
  sdl.audioSpec.samples = 1024;
#if GLYPH_HAS_SDL_MIXER
  if (Mix_OpenAudio(48000, AUDIO_S16SYS, 2, 1024)) throw std::runtime_error(Mix_GetError());
  Mix_ReserveChannels(1);
  sdl.mixerOpen = true;
#else
  // Leave the dummy device paused so queued samples remain observable.
  sdl.audioDevice = SDL_OpenAudioDevice(nullptr, 0, &sdl.audioSpec, nullptr, 0);
  if (!sdl.audioDevice) throw std::runtime_error(SDL_GetError());
#endif
  const auto read = [&](const char* path) {
    std::ifstream input(root / path);
    if (!input) throw std::runtime_error(path);
    return std::string(std::istreambuf_iterator<char>(input), {});
  };
  profile::ImageStore images({}, ":root");
  runtime::RuntimeShell shell;
  shell.setVMInitializer([](script::VM& vm) { vm.seedRandom(1); });
  bool running = true;
  const auto frame = [&](double elapsed, SDL_Keycode key = 0) {
    shell.beginFrame();
    if (key) {
      SDL_Event event{};
      event.type = SDL_KEYDOWN;
      event.key.keysym.sym = key;
      platform::consumeEvent(sdl, shell, event, running);
    }
    platform::advanceSimulation(sdl, shell, images, {}, elapsed);
    shell.endFrame();
  };
  constexpr double dt = game::GameHost::fixedDt;
  for (bool batch : {true, false}) {
    shell.setProfile(std::make_shared<profile::ProfileStore>());
    shell.loadGameBundle(root / "game.glyph");
    if (batch) {
      frame(0.05, SDLK_RETURN);
    } else {
      frame(dt, SDLK_RETURN);
      frame(dt, SDLK_ESCAPE);
      if (!shell.paused() || shell.host().state().number != 0)
        throw std::runtime_error("paused frame advanced the child");
      frame(0, SDLK_RETURN);
      frame(dt);
      frame(dt);
    }
    if (shell.sceneDepth() != 1 || std::string(SDL_GetWindowTitle(sdl.window)) != "Root")
      throw std::runtime_error("third tick did not restore parent");
    frame(dt);
    auto& names = shell.host().vm().interner();
    const auto expected = profile::decode(read("tests/trace.test.snapshots/steps.glyphdata"), names);
    if (!expected.vector() || expected.vector()->size() != 4 ||
        !script::valueEquals(expected, shell.host().state()) ||
        !script::valueEquals(expected, shell.profile().get(":trace", script::Value::nil(), names)))
      throw std::runtime_error("runner/SDL scene, input, RNG or profile trace mismatch");
#if GLYPH_HAS_SDL_MIXER
    if (Mix_Playing(-1) != 1) throw std::runtime_error("lost transition sound");
    Mix_HaltChannel(-1);
    frame(0);
    if (!sdl.finishingSounds.empty()) throw std::runtime_error("finished sound retained");
#else
    if (!SDL_GetQueuedAudioSize(sdl.audioDevice)) throw std::runtime_error("lost queued sound");
    SDL_ClearQueuedAudio(sdl.audioDevice);
#endif
  }
  for (auto [key, log] : {std::pair{SDLK_BACKSPACE, "cancel.log"}, {SDLK_x, "secondary.log"}}) {
    shell.loadGameBundle(root / "game.glyph");
    platform::clearControls(sdl, shell);
    frame(dt, key);
    if (shell.statusError().empty() || read(log).find(shell.statusError()) == std::string::npos)
      throw std::runtime_error("runner/SDL navigation diagnostic mismatch");
  }
  platform::clearLoadedAssets(sdl);
#if GLYPH_HAS_SDL_MIXER
  Mix_CloseAudio();
#else
  SDL_CloseAudioDevice(sdl.audioDevice);
#endif
  SDL_DestroyRenderer(sdl.renderer);
  SDL_DestroyWindow(sdl.window);
  SDL_Quit();
}
