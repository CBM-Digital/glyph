#pragma once

#include "render/RenderCompiler.h"
#include <SDL.h>
#include <functional>
#include <string>
#include <vector>

namespace glyph::runtime { class RuntimeShell; class FrameProfiler; }
namespace glyph::script { class VM; }

namespace glyph::platform {

struct SDLState;

struct Color {
  Uint8 r = 255;
  Uint8 g = 255;
  Uint8 b = 255;
  Uint8 a = 255;
};

struct SDLPresentation {
  Color clearColor{0, 0, 0, 255};

  void present(SDLState& sdl, runtime::RuntimeShell& shell, bool blackBars, Uint64* viewEnd = nullptr);
  bool redraw(SDLState& sdl, runtime::RuntimeShell& shell, bool blackBars);
  void discard() { commands.discard(); }

private:
  render::FrameCommands commands;
  std::string lastProfileError;
  void draw(SDLState& sdl, runtime::RuntimeShell& shell, bool blackBars, runtime::FrameProfiler* profiler);
};

// AppKit can run an entire resize inside SDL_PollEvent. Replay the last
// frame on the render thread without ticking the game or consuming input.
class LiveResize {
  SDLState& sdl;
  std::function<void()> redraw;
  SDL_threadID thread = SDL_ThreadID();
  int width = 0, height = 0;
  bool polling = false;

  static int SDLCALL watch(void* data, SDL_Event* event);

public:
  LiveResize(SDLState& state, std::function<void()> draw);
  LiveResize(const LiveResize&) = delete;
  ~LiveResize();
  int poll(SDL_Event* event, int timeout = 0);
  void presented();
};

SDL_Rect fittedViewport(int width, int height, int logicalW, int logicalH, bool integerScale);
void renderCommands(SDLState& sdl, const StringInterner& interner,
                    const std::vector<render::DrawCommand>& commands);
void finishLetterbox(SDLState& sdl);
bool drawFrame(SDLState& sdl, bool logical, bool blackBars,
               const std::vector<render::DrawCommand>& commands, const std::function<void()>& draw);
void presentScene(SDLState& sdl, script::VM& vm, const std::vector<render::DrawCommand>& commands,
                  bool logicalSoftware, bool blackBars, const std::function<void()>& overlay,
                  runtime::FrameProfiler* profiler = nullptr, bool showProfiler = true);

} // namespace glyph::platform
