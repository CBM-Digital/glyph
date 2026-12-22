// Included by SDLInputTests.cpp. Exercise real request natives and SDL textures.
namespace {
void testPrivateImages(platform::SDLState& sdl) {
  namespace fs = std::filesystem;
  using script::Value;
  const auto dir = fs::temp_directory_path() / ("glyph-images-" + std::to_string(std::random_device{}()));
  if (!fs::create_directory(dir)) throw std::runtime_error("cannot create test directory");
  const auto path = dir / "save";
  const auto entry = fs::path(GLYPH_SOURCE_DIR) / "examples/private-images/game.glyph";
  const auto require = [](bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
  };
  SDL_SetWindowSize(sdl.window, 320, 180);
  SDL_PumpEvents();
  SDL_RenderSetLogicalSize(sdl.renderer, 320, 180);
  std::vector<Uint32> frozen;
  profile::Bytes encoded;
  Value id, legacy, tag;
  for (bool restart : {false, true}) {
    runtime::RuntimeShell shell(entry);
    shell.openProfile(path);
    auto& vm = shell.host().vm();
    auto& names = vm.interner();
    const auto game = std::string(names.resolve(shell.host().definition().id));
    profile::ImageStore store(path, game);
    platform::bindImages(sdl, vm, store);
    auto frame = [&](bool down = false, int x = 240) {
      shell.beginFrame();
      shell.input().setPointerDown(down, {float(x), 90});
      shell.tick(game::GameHost::fixedDt);
      std::vector<Uint32> pixels(320 * 180);
      platform::presentScene(sdl, vm, shell.renderView(), true, false, [&] {
        if (SDL_RenderReadPixels(sdl.renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, pixels.data(), 320 * 4))
          throw std::runtime_error(SDL_GetError());
      });
      shell.endFrame();
      for (auto& pixel : pixels) pixel &= 0xffffff;
      return pixels;
    };
    auto expect = [&](const char* expr) {
      if (!vm.evalSource(expr).boolean) throw std::runtime_error(expr);
    };
    if (restart) {
      vm.defineGlobal("legacy", legacy);
      expect("(let [h (:value (image-result (image-load legacy)))] (and (image-valid? h) (= (capture-tag h) nil) (image-release! h)))");
      expect("(= (:value (image-result (image-collect!))) 1)");
    }
    frame();
    frame();
    if (!restart) {
      for (int i = 0; i < 53; ++i) frame();
      frozen = frame(true);
      require(frozen[13*320+13] != 0xff2080, "UI captured");
      vm.defineGlobal("source", shell.host().state().map()->at(names.intern(":photo")));
      tag = vm.evalSource("(capture-tag source)");
      require(tag.vector() && tag.vector()->size() == 3, "missing source tuple");
      expect("(= (:error (image-result (image-save! source :tag [:bad]))) :invalid-tag)");
      expect("(= (:error (image-result (image-save! source :tag (range 33)))) :invalid-tag)");
      legacy = vm.evalSource("(:value (image-result (image-save! source)))");
      require(legacy.text.size() == 32, "legacy save");
      expect("(= (png-status (png-prepare source 1.5)) :failed)");
      vm.defineGlobal("p", vm.evalSource("(png-prepare source 3)"));
      for (int i = 0; i < 6; ++i) {
        expect("(= (png-status p) :preparing)");
        vm.capture->png.step();
      }
      expect("(= (png-status p) :ready)");
      encoded = vm.capture->png.bytes;
      expect("(png-release! p)");
      expect("(= (png-status p) :stale)");
      frame();
      frame(true);
      frame();
      frame();
      require(frame() == frozen && vm.capture->loaded, "save and reload changed pixels");
      expect("(= (count (:value (image-result (image-list)))) 2)");
      expect("(let [m (first (:value (image-result (image-list))))] (and (= (:width m) 320) (= (:height m) 180) (> (:bytes m) 8)))");
      id = vm.evalSource("(first (:value (image-result (image-manifest))))");
      require(shell.host().vm().profile()->set(":last", id, names), "ID serialization");
      // A torn replacement must never become authoritative.
      for (auto& file : fs::directory_iterator(dir)) {
        const auto name = file.path().filename().string();
        if (name.starts_with("save.images-") && !name.ends_with(".lock") && !name.ends_with(".tmp"))
          std::ofstream(file.path().string()+".tmp") << "torn";
      }
    } else {
      require(frame() == frozen && vm.capture->loaded, "restart changed pixels");
      vm.defineGlobal("id", id);
      vm.defineGlobal("source", shell.host().state().map()->at(names.intern(":old")));
      vm.defineGlobal("expected", tag);
      expect("(= (capture-tag source) expected)");
      vm.defineGlobal("cancelled", vm.evalSource("(:value (image-result (image-save! source :tag [2 -0.75 123.125])))"));
      expect("(:value (image-result (image-delete! cancelled)))");
      expect("(= (:value (image-result (image-manifest))) [id])");
      vm.defineGlobal("p", vm.evalSource("(png-prepare source 3)"));
      auto& png = vm.capture->png;
      for (int i = 0; i < 6; ++i) png.step();
      require(encoded == png.bytes, "reloaded PNG differs");
      png.routes = media::Share;
      expect("(not (png-control! p :file 50 50 20 20))");
      expect("(png-control! p :share 50 50 20 20)");
      platform::publishPNG(sdl, shell);
      SDL_Event down{};
      down.type = SDL_MOUSEBUTTONDOWN;
      down.button.button = SDL_BUTTON_LEFT;
      down.button.x = 55;
      down.button.y = 55;
      bool running = true;
      platform::consumeEvent(sdl, shell, down, running);
      require(bool(sdl.png.pressed), "press missed");
      platform::setLifecyclePaused(sdl, shell, true);
      platform::setLifecyclePaused(sdl, shell, false);
      down.type = SDL_MOUSEBUTTONUP;
      platform::consumeEvent(sdl, shell, down, running);
      require(!sdl.png.pressed && !sdl.png.handoff && !shell.input().pointerReleased(), "orphan export release");
      expect("(png-control! p :share 50 50 20 20)");
      platform::publishPNG(sdl, shell);
      auto control = png.hit(55, 55).value();
      auto active = png.begin(control);
      require(active && !png.begin(control), "double handoff");
      expect("(= (png-status p) :busy)");
      active->result = media::Result::Cancelled;
      expect("(= (png-status p) :cancelled)");
      expect("(png-control! p :share 50 50 20 20)");
      platform::publishPNG(sdl, shell);
      auto retry = png.begin(control);
      require(retry && retry != active, "cannot retry");
      expect("(png-release! p)");
      retry->result = media::Result::HandedOff;
      expect("(= (png-status p) :stale)");
      expect("(= id (profile/get :last nil))");
      expect("(= (:error (image-result (image-load id))) :busy)");
      expect("(= (:error (image-result (image-delete! id))) :referenced)");
      expect("(= (:error (image-result (image-manifest-set! [id id]))) :invalid-manifest)");
      expect("(= (:error (image-result (image-manifest-set! [\"0123456789abcdef0123456789abcdef\"]))) :missing)");
      expect("(= (:value (image-result (image-manifest))) [id])");
      frame(true);
      for (int i = 0; i < 8; ++i) frame();
      auto other = frame(true);
      frame();
      auto pair = frame(true, 60);
      require(pair[155*320+150] == 0xff2080 && other != frozen, "comparison controls");
      for (int y = 0; y < 90; ++y) for (int x = 0; x < 320; ++x) {
        const auto& original = x < 160 ? other : frozen;
        bool match = false;
        for (int dy : {0, 1}) for (int dx : {0, 1})
          match |= pair[(y+45)*320+x] == original[(2*y+dy)*320+2*(x%160)+dx];
        require(match, "comparison sampling");
      }
      Value photo = Value::imageValue(vm.capture->live);
      vm.defineGlobal("photo", photo);
      vm.defineGlobal("second", vm.evalSource("(:value (image-result (image-save! photo)))"));
      expect("(= (:value (image-result (image-collect!))) 0)");
      expect("(:value (image-result (image-manifest-set! [second id])))");
      expect("(= (:value (image-result (image-manifest))) [second id])");
      expect("(:value (image-result (image-manifest-set! [second])))");
      expect("(:value (image-result (image-delete! id)))");
      expect("(= (:error (image-result (image-load id))) :missing)");
      require(frame() == pair, "delete invalidated loaded image");
      expect("(= (capture-tag source) expected)");
      expect("(image-release! source)");
      expect("(= (capture-tag source) nil)");
      expect("(let [h (:value (image-result (image-load second)))] (and (image-valid? h) (= (capture-tag h) nil) (image-release! h)))");
      vm.defineGlobal("replacement", vm.evalSource("(:value (image-result (image-save! photo :tag [2 -0.75 123.125])))"));
      expect("(:value (image-result (image-manifest-set! [replacement])))");
      expect("(= (:value (image-result (image-collect!))) 1)");
      expect("(let [h (:value (image-result (image-load replacement)))] (and (= (capture-tag h) [2 -0.75 123.125]) (image-release! h)))");
      expect("(:value (image-result (image-manifest-set! [])))");
      expect("(= (:value (image-result (image-collect!))) 1)");
      expect("(empty? (:value (image-result (image-list))))");
      expect("(image-release! photo)");
      expect("(= (:error (image-result (image-save! photo))) :invalid-image)");
    }
    if (!restart) {
      for (int i = 0; i < 4; ++i) {
        profile::ImageStore isolated(i == 0 ? dir / "other" : i == 1 ? fs::path{} : path,
                                     i == 2 ? ":different" : game);
        platform::bindImages(sdl, vm, isolated);
        if (i == 0 || i == 2) expect("(empty? (:value (image-result (image-list))))");
        else expect("(= (:error (image-result (image-list))) :unavailable)");
      }
    }
    sdl.capture.reset();
  }
  profile::ImageStore full(path, ":quota");
  StringInterner names;
  auto token = full.request("save", {Value::nil()}, [](auto) {
    profile::Pixels image{2048, 2048, profile::Bytes(2048 * 2048 * 4)};
    for (size_t i = 0; i < image.rgba.size(); i += 8) image.rgba[i] = 255;
    return image;
  });
  auto result = full.result(token, names, {});
  require(result.map()->at(names.intern(":error")).id == names.intern(":quota"), "quota failure");
  fs::remove_all(dir);
}
}
