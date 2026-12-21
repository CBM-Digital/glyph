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
    sprite.forFilter(sdl.renderer, filter, 1);
    sprite.forFilter(sdl.renderer, filter, 2);
    sprite.forFilter(sdl.renderer, filter.after(filter), 3);
    platform::ensureFrameTarget(assets.softwareFrame, sdl.renderer, 8, 4);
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
    sprite.forFilter(sdl.renderer, {}, 4);
    if (sdl.inventory()[0].textureBytes != 24) throw std::runtime_error("lazy reupload");
    platform::clearLoadedAssets(sdl);
    if (!sdl.inventory().empty()) throw std::runtime_error("inventory survived unload");
  }
  SDL_DestroyRenderer(sdl.renderer);
  SDL_FreeSurface(surface);
}
