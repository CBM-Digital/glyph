// Included by SDLInputTests.cpp. The CLI writes reference data into a private
// copy of tests/parity before invoking this display-free SDL path.
// Run against the same hidden renderer and disposable bundle as the parity cases.
static void testCaptureNavigation(platform::SDLState& sdl, const std::filesystem::path& root) {
  runtime::RuntimeShell shell(root / "game.glyph");
  profile::ImageStore images({}, ":root");
  const auto advance = [&] { platform::advanceSimulation(sdl, shell, images, {}, 0); };
  const auto present = [&](const char* world) {
    auto& vm = shell.host().vm();
    auto commands = render::RenderCompiler(vm.interner()).compile(vm.evalSource(world));
    platform::presentScene(sdl, vm, commands, false, false, [] {});
  };
  SDL_RenderSetLogicalSize(sdl.renderer, 32, 32);
  advance();
  present(R"((group (clear "#bb2244") (capture-boundary)))");
  auto& parent = shell.host().vm();
  parent.evalSource("(window/fps 15)");
  auto photo = parent.evalSource("(capture-frame)").image();
  if (!photo) throw std::runtime_error("missing parent capture");
  const auto pixels = parent.capture->read(photo);
  auto& png = parent.capture->png;
  const auto token = png.prepare(pixels, 1);
  png.step();
  png.routes = media::Share;
  const media::Control button{media::Share, 0, 0, 16, 16};
  if (!png.arm(token, button)) throw std::runtime_error("cannot arm parent export");
  platform::publishPNG(sdl, shell);
  auto transfer = sdl.png.handoff = png.begin(button);
  if (!transfer) throw std::runtime_error("cannot start parent export");

  shell.host().navigation().push("child.glyph");
  advance();
  present(R"((group (clear "#113355") (capture-boundary)))");
  auto& child = shell.host().vm();
  if (child.foregroundFps) throw std::runtime_error("new scene inherited foreground cap");
  child.evalSource("(window/fps 30)");
  auto& other = child.capture->png;
  if (other.prepare(pixels, 1) != token) throw std::runtime_error("expected same token across scenes");
  other.step();
  other.routes = media::Share;
  other.arm(token, button);
  shell.setActionDown(":confirm", true);
  transfer->result = media::Result::Unsupported;
  advance();
  if (sdl.png.handoff || other.status(token) != media::Result::Ready || other.controls.empty() ||
      !shell.input().held(child.interner().intern(":confirm")))
    throw std::runtime_error("late parent export disturbed child controls");

  shell.host().navigation().pop();
  advance();
  if (shell.host().vm().foregroundFps != 15) throw std::runtime_error("pop lost parent rate");
  if (png.status(token) != media::Result::Unsupported || parent.capture->live != photo ||
      pixels.rgba.empty() || parent.capture->read(photo).rgba != pixels.rgba)
    throw std::runtime_error("lost pinned frame or export result on return to parent");
  parent.defineGlobal("photo", script::Value::imageValue(photo));
  if (!parent.evalSource("(image-release! photo)").boolean || !parent.capture->read(photo).rgba.empty())
    throw std::runtime_error("released capture remained readable");

  // Shut down while the platform still owns a transfer and a stacked scene
  // has a live texture. A late callback may only update its own result.
  present(R"((group (clear "#997722") (capture-boundary)))");
  if (!parent.evalSource("(capture-frame)").image()) throw std::runtime_error("cannot retake capture");
  const auto retry = png.prepare(pixels, 1);
  png.step();
  png.routes = media::Share;
  if (!png.arm(retry, button)) throw std::runtime_error("cannot rearm export");
  platform::publishPNG(sdl, shell);
  auto late = sdl.png.handoff = png.begin(button);
  if (!late) throw std::runtime_error("missing pending export");
  shell.host().navigation().push("child.glyph");
  advance();
  present(R"((group (clear "#226699") (capture-boundary)))");
  auto& active = *shell.host().vm().capture;
  sdl.capture.reset();
  platform::closePNG(sdl);
  late->result = media::Result::Exported;
  if (sdl.png.handoff || sdl.capture.owner || sdl.capture.slots[0] || sdl.capture.slots[1] ||
      parent.capture->live || parent.capture->read || active.read || active.store ||
      png.status(retry) != media::Result::Stale || active.png.transfer || late.use_count() != 1)
    throw std::runtime_error("capture resources or result delivery survived shutdown");
  platform::clearLoadedAssets(sdl);
}

static void testResourceLifetime(platform::SDLState& sdl, const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  fs::copy_file(fs::path(GLYPH_SOURCE_DIR) / "examples/arcade/assets/fonts/NotoSans-Regular.ttf",
                root / "main.ttf");
  std::ofstream(root / "tile.ppm") << "P3\n1 1\n255\n255 0 0\n";
  std::ofstream(root / "assets.glyph") << R"(
    (game assets :title "Assets" :size [32 32] :logical-software-frame true :initial 0 :update step :view view
      :assets {:tile "tile.ppm" :main "main.ttf"})
    (defn step [dt n] n)
    (defn view [n]
      (group (clear "#000")
             (color-filter :brightness -0.5 (sprite :image :tile :x 0 :y 0))
             (text :font :main :value "A" :x 8 :y 8 :size 12 :color "#fff"))))";
  runtime::RuntimeShell shell(root / "game.glyph");
  profile::ImageStore images({}, ":root");
  const auto advance = [&] { platform::advanceSimulation(sdl, shell, images, {}, 0); };
  auto& assets = sdl.resources;
  sdl.reload.emplace();
  const auto checkReleased = [&] {
    if (sdl.presentation.redraw(sdl, shell, false) || !assets.textures.empty() || !assets.fonts.empty() || assets.softwareFrame ||
        assets.lighting.map || assets.lighting.radial || SDL_GetRenderTarget(sdl.renderer))
      throw std::runtime_error("previous scene retained renderer resources");
  };
  for (int cycle = 0; cycle < 3; ++cycle) {
    shell.host().navigation().push("assets.glyph");
    advance();
    for (int scale : {2, 3, 4}) {
      if (scale > 2) {
        sdl.reload->resetRequested = true;
        advance();
      }
      if (!shell.statusError().empty() || assets.textures.size() != 1 || assets.softwareFrame ||
          assets.textures.begin()->second.filtered)
        throw std::runtime_error("reload did not start with fresh sprite and frame resources");
      SDL_SetWindowSize(sdl.window, 32 * scale, 32 * scale);
      SDL_PumpEvents();
      if (sdl.presentation.redraw(sdl, shell, false))
        throw std::runtime_error("resize replayed commands from a previous scene");
      sdl.presentation.present(sdl, shell, false);
      if (!sdl.presentation.redraw(sdl, shell, false))
        throw std::runtime_error("resize lost current scene commands");
      if (!assets.softwareFrame || !assets.textures.begin()->second.filtered)
        throw std::runtime_error("resized scene did not populate render caches");
#if GLYPH_HAS_SDL_TTF
      if (assets.fonts.size() != 1 || !assets.fonts.begin()->second.fonts.at(12))
        throw std::runtime_error("scene font was not opened");
#endif
    }
    shell.host().navigation().pop();
    advance();
    checkReleased();
  }
  sdl.reload.reset();
  sdl.capture.reset();
  platform::clearLoadedAssets(sdl);
  platform::clearLoadedAssets(sdl);
  checkReleased();
  SDL_SetWindowSize(sdl.window, 32, 32);
}

static void testSimulationParity(const std::filesystem::path& root) {
  SDL_SetMainReady();
  SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
  SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) throw std::runtime_error(SDL_GetError());
  platform::SDLState sdl;
  sdl.window = SDL_CreateWindow("Root", 0, 0, 32, 32, SDL_WINDOW_HIDDEN);
  sdl.renderer = SDL_CreateRenderer(sdl.window, -1, SDL_RENDERER_SOFTWARE);
  if (!sdl.renderer) throw std::runtime_error(SDL_GetError());
  sdl.output.open(true);
#if GLYPH_HAS_SDL_MIXER
  if (!sdl.output.mixerOpen) throw std::runtime_error(Mix_GetError());
#else
  if (!sdl.output.audioDevice) throw std::runtime_error(SDL_GetError());
#endif
  platform::initializeGraphicsLibraries();
  testResourceLifetime(sdl, root);
  testCaptureNavigation(sdl, root);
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
  // Starting the pulse must still see the child. Activation cancels it
  // after audio has been submitted and before the parent updates again.
  std::vector<std::pair<std::string, Uint32>> effects;
  sdl.feedback.device = [&](SDL_GameController*, float, Uint32 ms) {
    effects.emplace_back(shell.currentScenePath(), ms);
    if (!ms) {
#if GLYPH_HAS_SDL_MIXER
      if (Mix_Playing(-1) != 1) throw std::runtime_error("sound missing at feedback cancellation");
#else
      if (!SDL_GetQueuedAudioSize(sdl.output.audioDevice))
        throw std::runtime_error("queued sound missing at feedback cancellation");
#endif
    }
  };
  for (bool batch : {true, false}) {
    effects.clear();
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
    if (effects != std::vector<std::pair<std::string, Uint32>>{{"child.glyph", 25}, {"game.glyph", 0}})
      throw std::runtime_error("outgoing feedback started late, duplicated or survived the pop");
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
    if (!sdl.output.finishingSounds.empty()) throw std::runtime_error("finished sound retained");
#else
    if (!SDL_GetQueuedAudioSize(sdl.output.audioDevice)) throw std::runtime_error("lost queued sound");
    SDL_ClearQueuedAudio(sdl.output.audioDevice);
#endif
  }
  for (auto [key, log] : {std::pair{SDLK_BACKSPACE, "cancel.log"}, {SDLK_x, "secondary.log"}}) {
    shell.loadGameBundle(root / "game.glyph");
    platform::clearControls(sdl, shell);
    frame(dt, key);
    if (shell.statusError().empty() || read(log).find(shell.statusError()) == std::string::npos)
      throw std::runtime_error("runner/SDL navigation diagnostic mismatch");
    if (key == SDLK_BACKSPACE) {
      if (shell.sceneDepth() != 1) throw std::runtime_error("failed push replaced root");
      frame(dt, SDLK_RETURN);
      if (shell.sceneDepth() != 2 || !shell.statusError().empty())
        throw std::runtime_error("valid push after failure did not recover");
    }
  }
  if (shell.sceneDepth() != 2) throw std::runtime_error("first navigation request did not win");
  frame(0, SDLK_ESCAPE);
  if (!shell.paused()) throw std::runtime_error("pause menu did not open");
  frame(0, SDLK_BACKSPACE);
  if (shell.paused() || shell.sceneDepth() != 1 || !shell.statusError().empty() ||
      std::string(SDL_GetWindowTitle(sdl.window)) != "Root")
    throw std::runtime_error("zero-tick pause menu pop did not restore root");

  // Temporarily remove the renderer to force a real SDL texture upload failure.
  std::ofstream(root / "pixel.ppm") << "P3\n1 1\n255\n255 0 0\n";
  std::ofstream(root / "sprite.glyph") << R"(
    (game sprite :title "Sprite" :size [32 32] :initial 0 :update step :view view :assets {:pixel "pixel.ppm"})
    (defn step [dt n] (+ n 1))
    (defn view [state] empty))";
  shell.host().navigation().push("sprite.glyph");
  auto* renderer = sdl.renderer;
  sdl.renderer = nullptr;
  frame(3 * dt);
  sdl.renderer = renderer;
  if (!sdl.lifecycle.activationPending || !shell.paused() || shell.host().state().number != 0 ||
      shell.statusError().find("upload sprite") == std::string::npos)
    throw std::runtime_error("failed resource activation did not block updates");
  frame(dt);
  if (sdl.lifecycle.activationPending || shell.paused() || !shell.statusError().empty() ||
      sdl.resources.textures.empty() || shell.host().state().number != 1)
    throw std::runtime_error("resource retry failed or replayed blocked ticks");
  platform::clearLoadedAssets(sdl);
  // Shut down with a live pitched sound, including the cached mixer variant.
  shell.loadGameBundle(root / "child.glyph");
  for (const auto& asset : shell.host().assets().assets())
    sdl.output.load(asset, shell.assetPath(asset.path));
  shell.host().vm().evalSource("(sound/play :ping :pitch 0.75)");
  sdl.output.process(shell.host());
  sdl.output.setPaused(true);
#if GLYPH_HAS_SDL_MIXER
  bool pitchFound = false;
  for (auto& row : sdl.inventory())
    if (row.kind == "pitch" && row.usage && row.usage->misses &&
        row.pcmBytes == sdl.output.pitched.begin()->second.chunk->alen) pitchFound = true;
  if (!pitchFound) throw std::runtime_error("missing pitch inventory");
  if (sdl.output.pitched.empty() || !Mix_Paused(-1)) throw std::runtime_error("active sound was not paused");
#else
  if (SDL_GetAudioDeviceStatus(sdl.output.audioDevice) != SDL_AUDIO_PAUSED ||
      !SDL_GetQueuedAudioSize(sdl.output.audioDevice))
    throw std::runtime_error("queued device was not paused");
#endif
  sdl.output.setFocusMuted(true);
#if !GLYPH_HAS_SDL_MIXER
  if (SDL_GetQueuedAudioSize(sdl.output.audioDevice)) throw std::runtime_error("mute retained queued audio");
#endif
  sdl.output.close();
  if (!sdl.output.queuedAssets.empty()) throw std::runtime_error("queued assets survived shutdown");
  if (sdl.output.audioDevice || sdl.output.nativeAudioPaused || sdl.output.focusMuted)
    throw std::runtime_error("audio state survived shutdown");
#if GLYPH_HAS_SDL_MIXER
  if (!sdl.output.pitched.empty() || !sdl.output.chunks.empty() || !sdl.output.finishingSounds.empty() ||
      sdl.output.mixerOpen || Mix_QuerySpec(nullptr, nullptr, nullptr))
    throw std::runtime_error("mixer survived shutdown");
#endif
  platform::closeGraphicsLibraries();
  SDL_DestroyRenderer(sdl.renderer);
  SDL_DestroyWindow(sdl.window);
  SDL_Quit();
}
