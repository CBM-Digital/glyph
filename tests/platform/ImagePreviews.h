// Included by SDLInputTests.cpp. Exercise the same scene on both SDL drivers.
namespace {
void testImagePreviews(platform::SDLState& sdl) {
  namespace fs = std::filesystem;
  auto dir = fs::temp_directory_path() / ("glyph-preview-" + std::to_string(std::random_device{}()));
  if (!fs::create_directory(dir)) throw std::runtime_error("temporary preview profile");
  auto root = fs::path(GLYPH_SOURCE_DIR) / "examples/image-previews";
  runtime::RuntimeShell shell(root / "game.glyph");
  auto& vm = shell.host().vm();
  auto& names = vm.interner();
  auto* renderer = sdl.renderer;
  auto icon = names.intern(":pin");
  sdl.resources.textures[icon] = platform::loadTexture(renderer, root / "pin.ppm", icon);
  profile::ImageStore store(dir / "save", "contact-sheet");
  platform::bindImages(sdl, vm, store);
  auto require = [](bool ok, const char* text) { if (!ok) throw std::runtime_error(text); };
  auto expect = [&](const char* expr) { require(vm.evalSource(expr).boolean, expr); };
  auto size = [&](int scale) {
    SDL_SetWindowSize(sdl.window, 640 * scale, 360 * scale);
    SDL_PumpEvents();
    SDL_RenderSetLogicalSize(renderer, 640, 360);
  };
  size(1);
  for (int i = 0; i < 150 && vm.capture->previews.size() < 5; ++i) {
    shell.beginFrame();
    shell.tick(game::GameHost::fixedDt);
    platform::presentScene(sdl, vm, shell.renderView(), true, false, [] {});
    shell.endFrame();
  }
  require(vm.capture->previews.size() == 5 && vm.capture->loaded && vm.capture->live, "preview slots");
  int previews = 0, uploaded = 0, captures = 0;
  std::uint64_t uploadBytes = 0;
  for (auto& row : sdl.inventory()) {
    if (row.kind == "preview" && row.usage && row.usage->decodeMs && row.decodedBytes == 4ULL * row.width * row.height) ++previews;
    if (row.kind == "image_upload" && row.textureBytes == 4ULL * row.width * row.height) ++uploaded;
    if (row.kind == "image_upload") uploadBytes += *row.textureBytes;
    if (row.kind == "capture" && row.textureBytes == 640 * 360 * 4) ++captures;
  }
  require(uploadBytes == 392832, "contact sheet byte inventory");
  require(previews == 5 && uploaded == 5 && captures, "preview inventory");
  vm.defineGlobal("album", shell.host().state());
  vm.defineGlobal("card", vm.evalSource("(first (:cards album))"));
  vm.defineGlobal("id", vm.evalSource("(first (:ids album))"));
  const auto uploads = [&] {
    std::map<std::shared_ptr<script::ImageHandle>, SDL_Texture*> result;
    for (const auto& [handle, texture] : sdl.capture.uploaded) result.emplace(handle, texture.get());
    return result;
  };
  auto cache = uploads();
  require(cache.size() == 5, "expected five uploads");
  std::vector<Uint32> base;
  for (int scale : {1, 2, 4}) {
    size(scale);
    int w = 640 * scale, h = 360 * scale;
    std::vector<Uint32> pixels(w * h);
    platform::presentScene(sdl, vm, shell.renderView(), true, false, [&] {
      require(!SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888,
                                   pixels.data(), w * 4), "preview readback");
    });
    require(cache == uploads(), "resize replaced preview textures");
    if (scale == 1) {
      base = pixels;
      require((base[20*640+25] & 0xffffff) == 0x4e7f8f, "lost thin line");
      require((base[16*640+15] & 0xffffff) == 0xfff3c9, "missing sprite");
      require((base[121*640+216] & 0xffffff) == 0xa55111, "misplaced transformed preview");
    }
    for (int i = 0; i < w*h; ++i)
      require(pixels[i] == base[i/w/scale*640 + i%w/scale], "preview scaling");
  }
  size(1);
  // Move an existing texture through a camera without any store binding.
  vm.capture->store = nullptr;
  for (int i = 0; i < 12; ++i) {
    auto commands = render::RenderCompiler(names).compile(vm.evalSource(
        R"((group (clear "#88aacc") (camera :x 7 :y 0 (draw-image card :x 20))))"));
    commands[1].x += i;
    platform::presentScene(sdl, vm, commands, true, false, [] {});
    require(cache == uploads(), "motion replaced textures");
  }
  platform::bindImages(sdl, vm, store);
  auto original = vm.capture->pixels.rgba;
  auto encode = [&] {
    auto token = vm.evalSource("(png-prepare (:full album) 3)").number;
    auto& png = vm.capture->png;
    auto pending = shell.vmResources();
    require(pending.size() == 1 && pending[0].kind == "png_source" &&
            pending[0].decodedBytes == original.size(), "PNG pixel ownership");
    while (png.status(token) == media::Result::Preparing) png.step();
    require(png.status(token) == media::Result::Ready, "full export");
    require(shell.vmResources().empty(), "released PNG source still counted");
    auto bytes = png.bytes;
    png.release(token);
    return bytes;
  };
  auto png = encode();
  platform::setLifecyclePaused(sdl, shell, true);
  platform::setLifecyclePaused(sdl, shell, false);
  expect("(image-valid? card)");
  expect("(= (:error (image-result (image-preview id 0 90))) :invalid-size)");
  expect("(= (:error (image-result (image-preview id 160.5 90))) :invalid-size)");
  expect("(= (:error (image-result (image-preview id 321 180))) :invalid-size)");
  expect("(= (:error (image-result (image-preview nil 160 90))) :invalid-image)");
  expect("(= (:error (image-result (image-preview \"0123456789abcdef0123456789abcdef\" 160 90))) :missing)");
  for (int i = 0; i < 3; ++i)
    expect("(image-valid? (:value (image-result (image-preview (:full album) 160 90))))");
  expect("(= (:error (image-result (image-preview id 160 90))) :preview-limit)");
  expect("(image-release! card)");
  expect("(not (image-release! card))");
  expect("(not (image-valid? card))");
  expect("(image-valid? (:value (image-result (image-preview id 160 90))))");
  require(vm.capture->pixels.rgba == original && encode() == png, "preview changed full export");
  expect("(image-release! (:photo album))");
  expect("(image-valid? (last (:cards album)))");
  expect("(= (:error (image-result (image-preview (:photo album) 160 90))) :invalid-image)");
  platform::presentScene(sdl, vm, shell.renderView(), true, false, [] {});
  require(sdl.capture.uploaded.size() == 4, "released preview still cached");
  expect("(= (capture-error) :invalid-image)");
  // Mirror SDLSession::Impl::frame after each renderer loss. Rebuild from
  // durable IDs and a fresh presentation, never from a stale renderer handle.
  auto present = [&](const char* expr) {
    auto commands = render::RenderCompiler(names).compile(vm.evalSource(expr));
    platform::presentScene(sdl, vm, commands, true, false, [] {});
  };
  vm.defineGlobal("oldCard", vm.evalSource("(last (:cards album))"));
  vm.defineGlobal("oldFull", vm.evalSource("(:full album)"));
  vm.defineGlobal("oldLive", vm.evalSource("(capture-frame)"));
  std::size_t steady = 0;
  for (int cycle = 0; cycle < 100; ++cycle) {
    auto type = cycle % 2 ? SDL_RENDER_TARGETS_RESET : SDL_RENDER_DEVICE_RESET;
    expect("(and (image-valid? oldCard) (image-valid? oldFull) (image-valid? oldLive))");
    SDL_Event reset{};
    reset.type = type;
    bool running = true;
    platform::consumeEvent(sdl, shell, reset, running);
    expect("(= (capture-error) :context-lost)");
    for (auto& row : sdl.inventory())
      require(row.kind != "capture" && row.kind != "preview" && row.kind != "image_upload", "stale inventory");
    require(sdl.capture.uploaded.empty(), "reset retained preview texture");
    platform::bindImages(sdl, vm, store);
    present(R"((group (clear "#88aacc") (capture-boundary :tag [11 12])))");
    expect("(= (:value (image-result (image-manifest))) (:ids album))");
    vm.defineGlobal("fresh", vm.evalSource("(:value (image-result (image-preview id 160 90)))"));
    vm.defineGlobal("full", vm.evalSource("(:value (image-result (image-load id)))"));
    vm.defineGlobal("live", vm.evalSource("(capture-frame)"));
    vm.defineGlobal("small", vm.evalSource("(:value (image-result (image-preview live 192 108)))"));
    expect("(and (image-valid? fresh) (image-valid? full) (image-valid? live) (image-valid? small))");
    expect("(and (= (capture-tag live) [11 12]) (= (capture-tag small) nil) (= (capture-tag oldLive) nil))");
    expect("(not (or (image-valid? oldCard) (image-valid? oldFull) (image-valid? oldLive)))");
    expect("(= (:error (image-result (image-preview oldLive 160 90))) :invalid-image)");
    vm.defineGlobal("angle", script::Value::numberValue(cycle % 2 ? 60 : 120));
    auto commands = render::RenderCompiler(names).compile(vm.evalSource(R"(
      (group (clear "#000") (draw-image fresh) (draw-image small :x 200)
        (color-filter :hue angle (sprite :image :pin :x 400 :y 30))))"));
    auto draw = [&] {
      std::vector<Uint32> pixels(640 * 360);
      platform::presentScene(sdl, vm, commands, true, false, [&] {
        require(!SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888,
                                      pixels.data(), 640 * 4), "pressure readback");
      });
      return pixels;
    };
    const auto expected = draw();
    require(sdl.capture.uploaded.size() == 2 && sdl.resources.filteredBytes, "missing derivatives");
    if (!cycle) steady = sdl.inventory().size();
    require(sdl.inventory().size() == steady, "residency drift");
    vm.defineGlobal("pending", vm.evalSource("(png-prepare full 2)"));
    require(!shell.vmResources().empty(), "missing export source");
    SDL_Event pressure{};
    pressure.type = SDL_APP_LOWMEMORY;
    platform::consumeEvent(sdl, shell, pressure, running);
    require(!sdl.resources.filteredBytes && sdl.capture.uploaded.empty(), "pressure eviction");
    expect("(png-release! pending)");
    require(shell.vmResources().empty(), "export survived cancellation");
    expect("(and (image-valid? fresh) (image-valid? full) (image-valid? live) (image-valid? small))");
    require(vm.capture->read(vm.capture->live).rgba.size() == 640 * 360 * 4, "lost capture");
    auto filters = sdl.filterBudget, previews = sdl.previewBudget;
    sdl.filterBudget = sdl.previewBudget = 1;
    require(draw() == expected, "recreated pixels changed");
    require(!sdl.resources.filteredBytes && sdl.capture.uploaded.empty(), "byte ceiling");
    sdl.filterBudget = filters;
    sdl.previewBudget = previews;
    vm.defineGlobal("oldCard", vm.evalSource("fresh"));
    vm.defineGlobal("oldFull", vm.evalSource("full"));
    vm.defineGlobal("oldLive", vm.evalSource("live"));
  }
  sdl.capture.reset();
  fs::remove_all(dir);
}
}
