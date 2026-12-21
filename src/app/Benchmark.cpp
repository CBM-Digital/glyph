#include "app/Benchmark.h"

#if GLYPH_HAS_SDL
#include "platform/SDLInternal.h"
#endif

namespace glyph {
#if GLYPH_HAS_SDL
namespace {
class Display final : public BenchmarkDisplay {
  platform::SDLState sdl;
  runtime::FrameProfiler profiler;
  std::string name;

public:
  void initialize(runtime::RuntimeShell& game) {
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO) != 0) throw std::runtime_error(SDL_GetError());
    platform::initializeGraphicsLibraries();
    sdl.window = platform::createSceneWindow(game.host().definition(), {});
    if (sdl.window) sdl.renderer = SDL_CreateRenderer(sdl.window, -1, 0);
    SDL_RendererInfo info{};
    if (!sdl.renderer || SDL_GetRendererInfo(sdl.renderer, &info) != 0)
      throw std::runtime_error(SDL_GetError());
    name = std::string("sdl/") + info.name;
    SDL_SetRenderDrawBlendMode(sdl.renderer, SDL_BLENDMODE_BLEND);
    activate(game);
  }

  ~Display() override {
    sdl.capture.reset();
    platform::clearLoadedAssets(sdl);
    platform::closeGraphicsLibraries();
    if (sdl.renderer) SDL_DestroyRenderer(sdl.renderer);
    if (sdl.window) SDL_DestroyWindow(sdl.window);
    SDL_Quit();
  }

  std::string backend() const override { return name; }

  void activate(runtime::RuntimeShell& game) override {
    const auto size = game.host().definition().logicalSize;
    if (SDL_RenderSetLogicalSize(sdl.renderer, int(size.x), int(size.y)) != 0)
      throw std::runtime_error(SDL_GetError());
    platform::loadSceneAssets(sdl, game);
  }

  void present(runtime::RuntimeShell& game, const std::vector<render::DrawCommand>& commands,
               runtime::FrameProfile& stages) override {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_QUIT || (event.type == SDL_WINDOWEVENT &&
          event.window.event == SDL_WINDOWEVENT_CLOSE)) throw std::runtime_error("benchmark cancelled");
    }
    platform::presentScene(sdl, game.host().vm(), commands, game.host().definition().logicalSoftwareFrame,
                           false, [] {}, &profiler, false);
    stages.draw = profiler.last.draw;
    stages.present = profiler.last.present;
  }
};
} // namespace
#endif

std::unique_ptr<BenchmarkDisplay> openBenchmarkDisplay(runtime::RuntimeShell& game) {
#if GLYPH_HAS_SDL
  auto display = std::make_unique<Display>();
  display->initialize(game);
  return display;
#else
  throw std::runtime_error("SDL benchmark requires an SDL build");
#endif
}
} // namespace glyph
