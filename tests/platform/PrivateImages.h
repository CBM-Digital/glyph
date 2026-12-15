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
  Value id;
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
    frame();
    frame();
    if (!restart) {
      for (int i = 0; i < 53; ++i) frame();
      frozen = frame(true);
      require(frozen[13*320+13] != 0xff2080, "UI captured");
      frame();
      frame(true);
      frame();
      frame();
      require(frame() == frozen && vm.capture->loaded, "save and reload changed pixels");
      expect("(= (count (:value (image-result (image-list)))) 1)");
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
      Value photo;
      photo.kind = script::ValueKind::Image;
      photo.image = vm.capture->live;
      vm.defineGlobal("photo", photo);
      vm.defineGlobal("second", vm.evalSource("(:value (image-result (image-save! photo)))"));
      expect("(= (:value (image-result (image-collect!))) 0)");
      expect("(:value (image-result (image-manifest-set! [second id])))");
      expect("(= (:value (image-result (image-manifest))) [second id])");
      expect("(:value (image-result (image-manifest-set! [second])))");
      expect("(:value (image-result (image-delete! id)))");
      expect("(= (:error (image-result (image-load id))) :missing)");
      require(frame() == pair, "delete invalidated loaded image");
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
  require(result.map->at(names.intern(":error")).id == names.intern(":quota"), "quota failure");
  fs::remove_all(dir);
}
}
