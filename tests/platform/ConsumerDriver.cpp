#define SDL_MAIN_HANDLED
#include "platform/SDLDesktopApp.cpp"

int main() {
  glyph::platform::SDLAppOptions options;
  return options.hotReload ? 1 : 0;
}
