// Included by SDLInputTests.cpp to exercise the production SDL adapter.
#include <chrono>

namespace {
struct FrameScene {
  script::VM vm;
  std::vector<render::DrawCommand> commands;
  std::size_t actors;

  explicit FrameScene(platform::SDLState& sdl) {
    using Type = render::DrawCommandType;
    const auto tile = vm.interner().intern(":tile");
    std::vector<Uint32> pixels;
    for (int y = 0; y < 32; ++y)
      for (int x = 0; x < 32; ++x) {
        const Uint32 alpha = (x + y) % 7 == 0 ? 0 : (x ^ y) % 3 ? 160 : 255;
        pixels.push_back((alpha << 24) | (x << 19) | (y << 11) | 192);
      }
    sdl.resources.textures[tile] = platform::textureFromPixels(sdl.renderer, pixels, 32, 32);
    if (!sdl.resources.textures[tile].texture) throw std::runtime_error(SDL_GetError());
    commands.push_back({.type = Type::BeginLighting,
                        .pixelAligned = true,
                        .filter = render::ColorFilter::fromOptions("#7090bc", 0, 1, 0),
                        .color = "#7090bc"});
    commands.push_back({.type = Type::Clear, .color = "#243860"});
    for (int y = 0; y < 360; y += 16)
      for (int x = 0; x < 640; x += 16)
        commands.push_back({.type = Type::Sprite, .x = double(x), .y = double(y), .image = tile});
    actors = commands.size();
    for (int i = 0; i < 64; ++i)
      commands.push_back({.type = Type::Sprite, .y = double(i * 37 % 328), .image = tile});
    for (int i = 0; i < 12; ++i)
      commands.push_back({.type = Type::PointLight,
                          .x = double(32 + i * 51),
                          .y = double(60 + i * 71 % 240),
                          .r = 56,
                          .color = "#ff9850"});
    commands.push_back({.type = Type::EndLighting});
    commands.push_back({.type = Type::Rect, .x = 12, .y = 12, .w = 48, .h = 20, .color = "#ffffff"});
    commands.push_back({.type = Type::Sprite, .x = 580, .y = 310, .image = tile});
  }

  void move(int frame) {
    for (int i = 0; i < 64; ++i)
      commands[actors + i].x = (i * 89 + frame * 3) % 608;
  }

  bool draw(platform::SDLState& sdl, bool logical, bool black = false) {
    return platform::drawFrame(sdl, logical, black, commands,
                               [&] { platform::renderCommands(sdl, vm.interner(), commands); });
  }
};

void benchmarkFrames(bool logical) {
  SDL_SetMainReady();
  if (SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
  std::cout << SDL_GetCurrentVideoDriver() << " software " << (logical ? "logical" : "direct")
            << ", milliseconds through present\n";
  for (int scale : {1, 2, 4}) {
    platform::SDLState sdl;
    const int w = 640 * scale, h = 360 * scale;
    sdl.window = SDL_CreateWindow("Glyph benchmark", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, 0);
    sdl.renderer = SDL_CreateRenderer(sdl.window, -1, SDL_RENDERER_SOFTWARE);
    SDL_RendererInfo info{};
    int width, height;
    if (!sdl.renderer || SDL_GetRendererInfo(sdl.renderer, &info) || !(info.flags & SDL_RENDERER_SOFTWARE) ||
        SDL_GetRendererOutputSize(sdl.renderer, &width, &height) || width != w || height != h ||
        SDL_RenderSetLogicalSize(sdl.renderer, 640, 360))
      throw std::runtime_error("software output unavailable");
    SDL_SetRenderDrawBlendMode(sdl.renderer, SDL_BLENDMODE_BLEND);
    FrameScene scene(sdl);
    for (bool moving : {false, true}) {
      std::vector<double> samples;
      for (int i = -20; i < 120; ++i) {
        SDL_Event event;
        while (SDL_PollEvent(&event))
          if (event.type == SDL_QUIT) throw std::runtime_error("quit");
        scene.move(moving ? i + 20 : 0);
        const auto start = std::chrono::steady_clock::now();
        const bool used = scene.draw(sdl, logical);
        SDL_RenderPresent(sdl.renderer);
        const auto end = std::chrono::steady_clock::now();
        if (used != (logical && scale > 1)) throw std::runtime_error(SDL_GetError());
        if (i >= 0) samples.push_back(std::chrono::duration<double, std::milli>(end - start).count());
      }
      std::sort(samples.begin(), samples.end());
      std::cout << scale << "x " << (moving ? "moving" : "stationary") << " median "
                << (samples[59] + samples[60]) / 2 << " p95 " << samples[113] << std::endl;
    }
    sdl.resources.release();
    SDL_DestroyRenderer(sdl.renderer);
    SDL_DestroyWindow(sdl.window);
  }
  SDL_Quit();
}

void testCapture(platform::SDLState& sdl) {
  runtime::RuntimeShell shell(std::filesystem::path(GLYPH_SOURCE_DIR) / "examples/capture/game.glyph");
  auto& vm = shell.host().vm();
  auto* renderer = sdl.renderer;
  SDL_RenderSetLogicalSize(renderer, 320, 180);
  auto require = [](bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
  };
  auto tick = [&](bool down) {
    shell.beginFrame();
    shell.input().setPointerDown(down, {100, 90});
    shell.tick(game::GameHost::fixedDt);
    shell.endFrame();
  };
  auto present = [&](const char* view = nullptr) {
    int w, h;
    SDL_GetRendererOutputSize(renderer, &w, &h);
    std::vector<Uint32> pixels(w * h);
    auto commands = view ? render::RenderCompiler(vm.interner()).compile(vm.evalSource(view)) : shell.renderView();
    platform::presentScene(sdl, vm, commands, true, true, [&] {
      // Read the complete display buffer, never the retained target.
      sdl.presentation.clearColor = {0, 0, 0, 255};
      platform::finishLetterbox(sdl);
      if (SDL_GetRenderTarget(renderer) || SDL_RenderSetLogicalSize(renderer, 0, 0) ||
          SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, pixels.data(), w * 4) ||
          SDL_RenderSetLogicalSize(renderer, 320, 180)) throw std::runtime_error(SDL_GetError());
    });
    for (auto& pixel : pixels) pixel &= 0xffffff;
    return pixels;
  };
  require(vm.evalSource("(do (capture-frame) (= (capture-error) :no-frame))").boolean, "premature capture");
  // Save the command list, skip several simulation presentations, then
  // replay it at a different size just before the confirm edge.
  SDL_SetWindowSize(sdl.window, 640, 360);
  SDL_PumpEvents();
  tick(false);
  sdl.presentation.present(sdl, shell, true);
  auto x = shell.host().state().field(vm.interner().intern(":x"))->number;
  for (int i = 0; i < 4; ++i) tick(false);
  SDL_SetWindowSize(sdl.window, 320, 180);
  SDL_PumpEvents();
  require(sdl.presentation.redraw(sdl, shell, true), "missing resize replay");
  shell.beginFrame();
  shell.setActionDown(":confirm", true);
  shell.tick(3 * game::GameHost::fixedDt);
  shell.endFrame();
  vm.defineGlobal("photo", *shell.host().state().field(vm.interner().intern(":photo")));
  vm.defineGlobal("shown", script::Value::numberValue(x));
  require(vm.evalSource("(= (capture-tag photo) [shown 80])").boolean, "tag used later update");
  require(shell.host().state().field(vm.interner().intern(":x"))->number > x, "simulation not ahead");
  auto marked = present();
  for (int i = 0; i < 320; ++i) {
    const bool square = i >= x && i < x + 20;
    auto pixel = marked[90*320+i];
    require((marked[74*320+i] == 0x00ff00) == square && ((pixel >> 16) > (pixel & 255)) == square,
            "tag marker and captured square differ");
  }
  present(R"((group (clear "#fff") (capture-boundary :tag {:x 11})))");
  require(vm.evalSource("(do (capture-frame) (and (= (capture-error) :busy) (= (capture-tag photo) [shown 80])))").boolean,
          "busy retagged the pinned image");
  require(vm.evalSource("(do (image-release! photo) (= (capture-tag photo) nil))").boolean, "released tag");
  require(vm.evalSource("(let [h (capture-frame)] (and (= (capture-tag h) {:x 11}) (image-release! h)))").boolean,
          "latest eligible presentation");
  present(R"((group (clear "#fff") (capture-boundary)))");
  require(vm.evalSource("(let [h (capture-frame)] (and (= (capture-tag h) nil) (image-release! h)))").boolean,
          "untagged boundary inherited a tag");
  present(R"((clear "#fff"))");
  require(vm.evalSource("(and (= (capture-tag (capture-frame)) nil) (= (capture-error) :no-frame))").boolean,
          "omitted boundary remained eligible");
  shell.setActionDown(":confirm", false);
  for (int i = 0; i < 61; ++i) tick(false);
  for (auto [w, h] : {std::pair{320, 180}, {773, 491}, {640, 360}}) {
    SDL_SetWindowSize(sdl.window, w, h);
    SDL_PumpEvents();
    auto earlier = present();
    tick(false);
    auto world = present();
    require(vm.evalSource("(capture-supported?)").boolean, "missing capture support");
    require(earlier != world, "world did not move");
    tick(true);
    tick(false);
    auto frozen = present();
    require(vm.evalSource("(do (capture-frame) (= (capture-error) :busy))").boolean, "second capture");
    int removed = 0;
    for (size_t i = 0; i < world.size(); ++i) {
      if (world[i] == 0xff2080) {
        ++removed;
        require(frozen[i] == frozen[w * (i / w) + w / 4], "overlay not removed");
      } else if (world[i] != frozen[i]) throw std::runtime_error("capture mismatch at " + std::to_string(w) + " wide, pixel " + std::to_string(i));
    }
    require(removed > 0, "missing overlay");
    if (w == 320) {
      require(frozen[90 * w + 160] != frozen[90 * w + 8], "missing light");
      auto icon = vm.interner().intern(":icon");
      sdl.resources.textures[icon] = platform::textureFromPixels(renderer, std::vector<Uint32>(64, 0xff00ff00), 8, 8);
      auto photo = shell.host().state().map()->at(vm.interner().intern(":photo"));
      vm.defineGlobal("photo", photo);
      auto controls = present(R"((group (draw-image photo)
          (rect :x 12 :y 12 :w 32 :h 8 :color "#ff2080")
          (camera :x 10 :y 0 :zoom 1 (sprite :image :icon :x 70 :y 20))))");
      require(controls[12*w + 12] == 0xff2080 && controls[22*w + 62] == 0x00ff00, "missing playback UI");
      present(R"((group (camera :x 0 :y 0 (clear "#fff")) (capture-boundary)
                         (camera :x 0 :y 0 (sprite :image :icon :x 70 :y 20))))");
      require(frozen == present(), "another world or UI mutated pinned pixels");
      int tw, th;
      require(!SDL_QueryTexture(sdl.capture.slots[vm.capture->pinned].get(), nullptr, nullptr, &tw, &th)
              && tw == 320 && th == 180, "wrong retained dimensions");
    }
    platform::setLifecyclePaused(sdl, shell, true);
    platform::setLifecyclePaused(sdl, shell, false);
    tick(false);
    require(frozen == present(), "resume changed capture");
    tick(true);
    tick(false);
    require(!vm.capture->live && present() != frozen, "release failed");
    require(vm.evalSource("(and (not (image-valid? photo)) (not (image-release! photo)))").boolean,
            "stale handle accepted");
  }
  tick(true);
  require(bool(vm.capture->live), "retake failed");
  vm.defineGlobal("beforeReset", script::Value::imageValue(vm.capture->live));
  require(vm.evalSource("(capture-tag beforeReset)").vector(), "missing retake tag");
  SDL_Event reset{};
  reset.type = SDL_RENDER_TARGETS_RESET;
  bool running = true;
  platform::consumeEvent(sdl, shell, reset, running);
  require(vm.evalSource("(= (capture-tag beforeReset) nil)").boolean, "reset retained tag");
  require(!vm.capture->live && vm.evalSource("(= (capture-error) :context-lost)").boolean, "stale handle");
  present();
  require(bool(vm.evalSource("(capture-frame)").image()), "capture after reset");
  sdl.capture.reset();
}

void testFrames(const std::string& driver) {
  SDL_SetMainReady();
  const bool software = driver == "software";
  if (software) SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
  SDL_SetHint(SDL_HINT_RENDER_DRIVER, driver.c_str());
  if (SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
  platform::SDLState sdl;
  sdl.window = SDL_CreateWindow("Frame test", 0, 0, 640, 360, SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
  auto* renderer = sdl.renderer =
      SDL_CreateRenderer(sdl.window, -1, software ? SDL_RENDERER_SOFTWARE : SDL_RENDERER_ACCELERATED);
  SDL_RendererInfo info{};
  if (!renderer || SDL_GetRendererInfo(renderer, &info) || driver != info.name)
    throw std::runtime_error("requested renderer unavailable");
  SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
  SDL_RenderSetLogicalSize(renderer, 640, 360);
  FrameScene scene(sdl);
  std::map<int, std::vector<Uint32>> reference;
  SDL_Texture* cached = nullptr;
  for (auto [w, h] : {std::pair{640, 360}, {1280, 720}, {2560, 1440}, {1351, 731}, {957, 827}, {480, 270}}) {
    SDL_SetWindowSize(sdl.window, w, h);
    SDL_PumpEvents();
    int width, height;
    if (SDL_GetRendererOutputSize(renderer, &width, &height) || width != w || height != h)
      throw std::runtime_error("resize failed");
    const auto fit = platform::fittedViewport(w, h, 640, 360, false);
    for (int frame : {0, 17}) {
      scene.move(frame);
      auto capture = [&](bool logical) {
        const bool used = scene.draw(sdl, logical, frame != 0);
        if (used != (logical && software && fit.w > 640) || SDL_GetRenderTarget(renderer))
          throw std::runtime_error("unexpected render path");
        if (used) {
          if (cached && cached != sdl.resources.softwareFrame.get()) throw std::runtime_error("frame target not reused");
          cached = sdl.resources.softwareFrame.get();
        }
        int lw, lh;
        SDL_RenderGetLogicalSize(renderer, &lw, &lh);
        if (lw != 640 || lh != 360) throw std::runtime_error("logical size changed");
        float x, y;
        SDL_RenderWindowToLogical(renderer, fit.x + fit.w / 4, fit.y + fit.h * 3 / 4, &x, &y);
        if (std::abs(x - 160) > 2 || std::abs(y - 270) > 2) throw std::runtime_error("pointer drift");
        std::vector<Uint32> pixels(w * h);
        if (SDL_RenderSetLogicalSize(renderer, 0, 0) ||
            SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, pixels.data(), w * 4) ||
            SDL_RenderSetLogicalSize(renderer, 640, 360))
          throw std::runtime_error(SDL_GetError());
        SDL_RenderPresent(renderer);
        return pixels;
      };
      auto direct = capture(false);
      auto logical = capture(true);
      if (!software || w <= 640) {
        if (logical != direct) throw std::runtime_error("bypass changed output");
        if (w == 640) {
          if ((direct[12 * w + 12] & 0xffffff) != 0xffffff) throw std::runtime_error("tinted control");
          if (frame && direct == reference.at(0)) throw std::runtime_error("sprites did not move");
          reference[frame] = direct;
        }
        continue;
      }
      if (w % 640 == 0) {
        const int scale = w / 640;
        int changed = 0, delta = 0;
        for (int i = 0; i < w * h; ++i) {
          auto original = reference.at(frame)[i / w / scale * 640 + i % w / scale];
          if (logical[i] != direct[i]) {
            ++changed;
            for (int shift : {0, 8, 16, 24})
              delta = std::max(delta, std::abs(int(logical[i] >> shift & 255) - int(direct[i] >> shift & 255)));
          }
          if (logical[i] != original) {
            std::cerr << w << " at " << i % w << "," << i / w << " " << std::hex << original << " " << direct[i]
                      << " " << logical[i] << std::dec << '\n';
            throw std::runtime_error("integer pixel mismatch");
          }
        }
        if (delta > 1) throw std::runtime_error("direct blend difference exceeds rounding");
        std::cout << scale << "x changed " << changed << " max " << delta << std::endl;
      } else {
        const Uint32 bar = frame ? 0 : 0x102047; // black or ambient-filtered clear
        for (int y = 0; y < h; ++y)
          for (int x = 0; x < w; ++x) {
            SDL_Point p{x, y};
            if (!SDL_PointInRect(&p, &fit)) {
              if ((logical[y * w + x] & 0xffffff) != bar) throw std::runtime_error("incorrect margin");
            } else {
              // SDL software stretch can truncate its 16.16 sampling step.
              // Permit either adjacent texel only within that accumulated error.
              const double u = (x - fit.x + 0.5) * 640 / fit.w;
              const double v = (y - fit.y + 0.5) * 360 / fit.h;
              bool matched = false;
              for (int j = int(v - fit.h / 65536.); j <= int(v); ++j)
                for (int i = int(u - fit.w / 65536.); i <= int(u); ++i)
                  matched |= logical[y * w + x] == reference.at(frame)[j * 640 + i];
              if (!matched) throw std::runtime_error("fractional sampling mismatch");
            }
          }
      }
    }
  }
  if (software) {
    SDL_RenderSetLogicalSize(renderer, 320, 180);
    if (!scene.draw(sdl, true)) throw std::runtime_error("logical resize failed");
    int tw, th;
    if (SDL_QueryTexture(sdl.resources.softwareFrame.get(), nullptr, nullptr, &tw, &th) || tw != 320 || th != 180)
      throw std::runtime_error("wrong target size");
    struct PaintFailure {};
    try {
      platform::drawFrame(sdl, true, false, scene.commands, [&] {
        if (!SDL_GetRenderTarget(renderer)) throw std::runtime_error("expected offscreen repaint");
        throw PaintFailure{};
      });
      throw std::runtime_error("paint failure was swallowed");
    } catch (const PaintFailure&) {
      if (SDL_GetRenderTarget(renderer)) throw std::runtime_error("failed repaint left target bound");
    }
    // Force a real SDL target bind failure with a non-target texture.
    sdl.resources.softwareFrame.reset(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 320, 180));
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    if (!sdl.resources.softwareFrame || scene.draw(sdl, true) || SDL_GetRenderTarget(renderer))
      throw std::runtime_error("unsafe target fallback");
    SDL_Rect control{25, 25, 1, 1};
    Uint32 pixel;
    if (SDL_RenderReadPixels(renderer, &control, SDL_PIXELFORMAT_ARGB8888, &pixel, 4) ||
        (pixel & 0xffffff) != 0xffffff)
      throw std::runtime_error("fallback did not draw");
    sdl.resources.softwareFrame = nullptr;
    scene.commands.erase(scene.commands.begin() + 1);
    if (scene.draw(sdl, true) || sdl.resources.softwareFrame) throw std::runtime_error("uncleared frame redirected");
  } else if (sdl.resources.softwareFrame)
    throw std::runtime_error("accelerated renderer allocated software target");
  testCapture(sdl);
  testPrivateImages(sdl);
  testImagePreviews(sdl);
  sdl.resources.release();
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(sdl.window);
  SDL_Quit();
}
} // namespace
