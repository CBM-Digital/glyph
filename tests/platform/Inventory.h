static void testInventory() {
  auto* surface = SDL_CreateRGBSurfaceWithFormat(0, 16, 16, 32, SDL_PIXELFORMAT_ARGB8888);
  platform::SDLState sdl;
  sdl.renderer = SDL_CreateSoftwareRenderer(surface);
  if (!sdl.renderer) throw std::runtime_error(SDL_GetError());
  auto& assets = sdl.resources;
  for (int load = 0; load < 2; ++load) {
    auto& sprite = assets.textures[7];
    sprite = platform::textureFromPixels(sdl.renderer, std::vector<Uint32>(6), 2, 3);
    auto filter = render::ColorFilter::fromOptions("#ffffff", 60, 1, 0);
    sprite.forFilter(sdl.renderer, filter, 1, assets.filteredBytes);
    sprite.forFilter(sdl.renderer, filter, 2, assets.filteredBytes);
    sprite.forFilter(sdl.renderer, filter.after(filter), 3, assets.filteredBytes);
    platform::ensureFrameTarget(assets.softwareFrame, sdl.renderer, 8, 4, assets.softwareUse, 1);
    sdl.output.queuedAssets[9].samples.resize(100);
    auto rows = sdl.inventory();
    if (rows.size() != 4 || rows[0].decodedBytes != 24 || rows[0].textureBytes != 24 ||
        rows[0].id != "7" || rows[0].width != 2 || rows[0].height != 3 ||
        rows[1].textureBytes != 24 || !rows[1].usage || rows[1].usage->lastUse != 3 ||
        rows[1].usage->hits != 1 || rows[1].usage->misses != 2 || rows[1].usage->evictions != 1 ||
        !rows[1].usage->uploadMs || rows[2].textureBytes != 128 || rows[3].pcmBytes != 400)
      throw std::runtime_error("inventory disagrees with texture, target or PCM owners");
    assets.invalidateTextures();
    rows = sdl.inventory();
    if (rows.size() != 3 || rows[0].decodedBytes != 24 || rows[0].textureBytes != 0 ||
        rows[1].textureBytes != 0 || rows[1].usage->evictions != 2)
      throw std::runtime_error("device reset inventory");
    sprite.forFilter(sdl.renderer, {}, 4, assets.filteredBytes);
    if (sdl.inventory()[0].textureBytes != 24) throw std::runtime_error("lazy reupload");
    platform::clearLoadedAssets(sdl);
    if (!sdl.inventory().empty()) throw std::runtime_error("inventory survived unload");
  }
  auto hue = render::ColorFilter::fromOptions("#ffffff", 60, 1, 0);
  for (int id : {1, 2}) {
    auto& sprite = assets.textures[id];
    sprite = platform::textureFromPixels(sdl.renderer, std::vector<Uint32>(640 * 360), 640, 360);
    sprite.forFilter(sdl.renderer, hue, id, assets.filteredBytes);
  }
  assets.textures.at(1).forFilter(sdl.renderer, hue, 3, assets.filteredBytes);
  if (assets.filteredBytes != 1843200) throw std::runtime_error("filter peak");
  assets.trimFilters(sdl.filterBudget);
  if (assets.filteredBytes != 921600 || !assets.textures.at(1).filtered || assets.textures.at(2).filtered)
    throw std::runtime_error("filter recency");
  assets.invalidateTextures();
  if (assets.filteredBytes) throw std::runtime_error("filter reset");
  assets.release();
  SDL_DestroyRenderer(sdl.renderer);
  SDL_FreeSurface(surface);
}

static void testConsoleCapture() {
  using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)>;
  using Renderer = std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)>;
  Surface image(SDL_CreateRGBSurfaceWithFormat(0, 320, 180, 32, SDL_PIXELFORMAT_ARGB8888), SDL_FreeSurface);
  Renderer renderer(SDL_CreateSoftwareRenderer(image.get()), SDL_DestroyRenderer);
  if (!renderer || SDL_RenderSetLogicalSize(renderer.get(), 320, 180)) throw std::runtime_error(SDL_GetError());
  platform::SDLState sdl;
  sdl.renderer = renderer.get();
  runtime::RuntimeShell shell(std::filesystem::path(GLYPH_SOURCE_DIR) / "tests/benchmarks/scenarios/resources.glyph");
  platform::loadSceneAssets(sdl, shell);
  auto read = [&](SDL_Texture* target) {
    std::vector<Uint32> pixels(320 * 180);
    if (SDL_SetRenderTarget(renderer.get(), target) ||
        SDL_RenderReadPixels(renderer.get(), nullptr, SDL_PIXELFORMAT_ARGB8888, pixels.data(), 320 * 4) ||
        SDL_SetRenderTarget(renderer.get(), nullptr)) throw std::runtime_error(SDL_GetError());
    return pixels;
  };
  sdl.presentation.present(sdl, shell, false);
  auto plain = read(nullptr);
  sdl.profiler.emplace();
  for (int i = 0; i < 2; ++i) {
    sdl.profiler->pending.ticks = i * 3;
    sdl.presentation.present(sdl, shell, false);
  }
  auto& last = sdl.profiler->last;
  auto slot = shell.host().vm().capture->presented;
  if (slot < 0 || last.presentations != 3 || last.commands != 3 || last.ticks != 3 ||
      last.intervalMs != sdl.profiler->interval(0) || plain != read(nullptr) ||
      plain != read(sdl.capture.slots[slot].get()))
    throw std::runtime_error("console diagnostics changed canvas, capture or completed frame");
  sdl.capture.reset();
  platform::clearLoadedAssets(sdl);
}
