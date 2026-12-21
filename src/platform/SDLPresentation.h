#pragma once

#include "render/DrawCommand.h"
#include <SDL.h>
#include <functional>
#include <string>
#include <vector>

namespace glyph::runtime { class RuntimeShell; }
namespace glyph::script { class VM; }

namespace glyph::platform {

struct SDLState;

struct SDLPresentation {
  std::vector<render::DrawCommand> commands;
  std::string lastProfileError;

  void present(SDLState& sdl, runtime::RuntimeShell& shell, bool blackBars);
};

SDL_Rect fittedViewport(int width, int height, int logicalW, int logicalH, bool integerScale);
void renderCommands(SDLState& sdl, const StringInterner& interner,
                    const std::vector<render::DrawCommand>& commands);
void finishLetterbox(SDLState& sdl);
bool drawFrame(SDLState& sdl, bool logical, bool blackBars,
               const std::vector<render::DrawCommand>& commands, const std::function<void()>& draw);
void presentScene(SDLState& sdl, script::VM& vm, const std::vector<render::DrawCommand>& commands,
                  bool logicalSoftware, bool blackBars, const std::function<void()>& overlay);

} // namespace glyph::platform
