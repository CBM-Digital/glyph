#pragma once

#if GLYPH_HAS_SDL_TTF
static void testTextCache(bool benchmark) {
  auto check = [](bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
  };
  using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)>;
  using Renderer = std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)>;
  Surface image(SDL_CreateRGBSurfaceWithFormat(0, 320, 180, 32, SDL_PIXELFORMAT_ARGB8888), SDL_FreeSurface);
  check(bool(image), "text surface");
  Renderer renderer(SDL_CreateSoftwareRenderer(image.get()), SDL_DestroyRenderer);
  check(bool(renderer), "text renderer");
  SDL_RenderSetLogicalSize(renderer.get(), 320, 180);
  platform::SDLState sdl;
  sdl.renderer = renderer.get();
  auto& cache = sdl.resources.text;
  const auto font = GLYPH_SOURCE_DIR "/examples/arcade/assets/fonts/NotoSans-Regular.ttf";
  sdl.resources.fonts[1].path = font;
  sdl.resources.fonts[2].path = font;
  std::vector<render::DrawCommand> commands(1);
  auto& cmd = commands.front();
  cmd.type = render::DrawCommandType::Text;
  cmd.font = 1;
  cmd.scale = 20;
  cmd.color = "#fff";
  cmd.text = "Score 123";
  StringInterner names;
  auto draw = [&] { platform::renderCommands(sdl, names, commands); };
  auto pixels = [&] {
    std::vector<Uint32> data(320 * 180);
    check(!SDL_RenderReadPixels(renderer.get(), nullptr, SDL_PIXELFORMAT_ARGB8888, data.data(), 320 * 4),
          "read cached text");
    return data;
  };
  SDL_SetRenderDrawColor(renderer.get(), 0, 0, 0, 255);
  SDL_RenderClear(renderer.get());
  draw();
  const auto reference = pixels();
  SDL_RenderClear(renderer.get());
  draw();
  check(pixels() == reference && cache.hits == 1 && cache.misses == 1, "cache must preserve pixels");
  cmd.x = 48;
  draw();
  check(cache.hits == 2 && pixels() != reference, "moving a label reuses its upload");
  cmd.color = "#00ff00";
  draw();
  cmd.scale = 24;
  draw();
  cmd.font = 2;
  draw();
  cmd.text += "!";
  draw();
  check(cache.misses == 5, "color, size, font and text distinguish cache entries");
  for (int i = 0; i < 180; ++i) {
    cmd.text = std::to_string(i);
    draw();
  }
  check(cache.labels.size() == cache.maxEntries, "bounded label count");
  for (int i = 0; i < 32; ++i) {
    cmd.text = std::string(160, 'X') + std::to_string(i);
    draw();
  }
  check(cache.bytes <= cache.maxBytes && cache.labels.size() < 32, "bounded pixel/key bytes");
  sdl.resources.invalidateTextures();
  check(!cache.bytes && cache.labels.empty(), "renderer reset drops text uploads");
  cmd.text = "Start game";
  draw();
  check(cache.misses == 1 && cache.labels.size() == 1, "reupload after reset");
  script::VM vm;
  runtime::FrameProfiler profiler;
  platform::presentScene(sdl, vm, commands, false, false, [] {});

  const auto game = pixels();
  for (int i = 0; i < 2; ++i)
    platform::presentScene(sdl, vm, commands, false, false, [] {}, &profiler);
  check(profiler.size() == 1 && profiler.last.textHits == 1 && !profiler.last.textMisses &&
        profiler.last.textBytes == cache.bytes && pixels() != game, "HUD displays per-frame cache activity");
  if (benchmark) {
    using Clock = std::chrono::steady_clock;
    for (bool cold : {true, false}) {
      const auto begin = Clock::now();
      for (int i = 0; i < 4000; ++i) {
        if (cold) cache = {};
        draw();
      }
      const auto elapsed = std::chrono::duration<double, std::micro>(Clock::now() - begin);
      std::cout << (cold ? "cold" : "warm") << " us/label " << elapsed.count() / 4000 << '\n';
    }
  }
  sdl.resources.release();
  check(cache.labels.empty(), "scene change drops text uploads");
}
#endif
