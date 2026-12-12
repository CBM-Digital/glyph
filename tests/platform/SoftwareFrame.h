// Included by SDLInputTests.cpp to exercise the production SDL adapter.
namespace {
struct FrameScene {
  script::VM vm;
  std::vector<render::DrawCommand> commands;
  size_t actors;

  explicit FrameScene(platform::SDLState& sdl) {
    using Type = render::DrawCommandType;
    const auto tile = vm.interner().intern(":tile");
    std::vector<Uint32> pixels;
    for (int y = 0; y < 32; ++y) for (int x = 0; x < 32; ++x) {
      const Uint32 alpha = (x+y)%7 == 0 ? 0 : (x^y)%3 ? 160 : 255;
      pixels.push_back((alpha << 24) | (x << 19) | (y << 11) | 192);
    }
    sdl.textures[tile] = platform::textureFromPixels(sdl.renderer, pixels, 32, 32);
    if (!sdl.textures[tile].texture) throw std::runtime_error(SDL_GetError());
    commands.push_back({.type=Type::BeginLighting, .pixelAligned=true,
      .filter=render::ColorFilter::fromOptions("#7090bc",0,1,0), .color="#7090bc"});
    commands.push_back({.type=Type::Clear, .color="#243860"});
    for (int y = 0; y < 360; y += 16) for (int x = 0; x < 640; x += 16)
      commands.push_back({.type=Type::Sprite, .x=double(x), .y=double(y), .image=tile});
    actors = commands.size();
    for (int i = 0; i < 64; ++i)
      commands.push_back({.type=Type::Sprite, .y=double(i*37%328), .image=tile});
    for (int i = 0; i < 12; ++i)
      commands.push_back({.type=Type::PointLight, .x=double(32+i*51), .y=double(60+i*71%240),
                          .r=56, .color="#ff9850"});
    commands.push_back({.type=Type::EndLighting});
    commands.push_back({.type=Type::Rect, .x=12, .y=12, .w=48, .h=20, .color="#ffffff"});
    commands.push_back({.type=Type::Sprite, .x=580, .y=310, .image=tile});
  }

  void move(int frame) {
    for (int i = 0; i < 64; ++i) commands[actors+i].x = (i*89 + frame*3)%608;
  }

  bool draw(platform::SDLState& sdl, bool logical, bool black = false) {
    return platform::drawFrame(sdl, logical, black, commands, [&] {
      platform::renderCommands(sdl, vm.interner(), commands);
    });
  }
};

void benchmarkFrames(bool logical) {
  SDL_SetMainReady();
  if (SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
  std::cout << SDL_GetCurrentVideoDriver() << " software, milliseconds through present\n";
  for (int scale : {1,2,4}) {
    platform::SDLState sdl;
    const int w = 640*scale, h = 360*scale;
    sdl.window = SDL_CreateWindow("Glyph benchmark", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w,h,0);
    sdl.renderer = SDL_CreateRenderer(sdl.window,-1,SDL_RENDERER_SOFTWARE);
    SDL_RendererInfo info{};
    int width, height;
    if (!sdl.renderer || SDL_GetRendererInfo(sdl.renderer,&info) || !(info.flags & SDL_RENDERER_SOFTWARE)
        || SDL_GetRendererOutputSize(sdl.renderer,&width,&height) || width != w || height != h
        || SDL_RenderSetLogicalSize(sdl.renderer,640,360)) throw std::runtime_error("software output unavailable");
    SDL_SetRenderDrawBlendMode(sdl.renderer, SDL_BLENDMODE_BLEND);
    FrameScene scene(sdl);
    for (bool moving : {false,true}) {
      std::vector<double> samples;
      for (int i = -20; i < 120; ++i) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) if (event.type == SDL_QUIT) throw std::runtime_error("quit");
        scene.move(moving ? i+20 : 0);
        const auto start = std::chrono::steady_clock::now();
        const bool used = scene.draw(sdl, logical);
        SDL_RenderPresent(sdl.renderer);
        const auto end = std::chrono::steady_clock::now();
        if (used != (logical && scale > 1)) throw std::runtime_error(SDL_GetError());
        if (i >= 0) samples.push_back(std::chrono::duration<double,std::milli>(end-start).count());
      }
      std::sort(samples.begin(),samples.end());
      std::cout << scale << "x " << (moving ? "moving" : "stationary") << " median "
                << (samples[59]+samples[60])/2 << " p95 " << samples[113] << std::endl;
    }
    SDL_DestroyRenderer(sdl.renderer);
    SDL_DestroyWindow(sdl.window);
  }
  SDL_Quit();
}
}
