// Test-only SDL input and frame capture for a locally signed Mac app.
#include <SDL.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

static void send_key(SDL_Keycode key, int pressed) {
  SDL_Event event = {0};
  event.type = pressed ? SDL_KEYDOWN : SDL_KEYUP;
  event.key.state = pressed ? SDL_PRESSED : SDL_RELEASED;
  event.key.keysym.sym = key;
  event.key.keysym.scancode = SDL_GetScancodeFromKey(key);
  if (SDL_PushEvent(&event) != 1) _exit(70);
}

static void present(SDL_Renderer *renderer) {
  static int frame;
  static SDL_Keycode release;
  static FILE *route;
  static int next;
  static char action[64];
  if (!frame) {
    route = fopen(getenv("GLYPH_VISIT"), "r");
    if (!route) _exit(71);
  }
  ++frame;
  if (release) {
    send_key(release, 0);
    release = 0;
  }
  if (!next && fscanf(route, "%d %63s", &next, action) != 2) next = -1;
  if (next == frame) {
    if (!strcmp(action, "capture")) {
      int w, h;
      if (SDL_GetRendererOutputSize(renderer, &w, &h)) _exit(72);
      SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
      char path[64];
      snprintf(path, sizeof(path), "frame-%d.bmp", frame);
      // NULL reads the current viewport. Include the margins in a full-window BMP.
      int lw, lh;
      SDL_RenderGetLogicalSize(renderer, &lw, &lh);
      if (!surface || SDL_RenderSetLogicalSize(renderer, 0, 0) ||
          SDL_RenderReadPixels(renderer, NULL, SDL_PIXELFORMAT_ARGB8888, surface->pixels, surface->pitch) ||
          SDL_RenderSetLogicalSize(renderer, lw, lh) ||
          SDL_SaveBMP(surface, path)) _exit(73);
      SDL_FreeSurface(surface);
    } else {
      release = SDL_GetKeyFromName(action);
      if (release == SDLK_UNKNOWN) _exit(74);
      send_key(release, 1);
    }
    next = 0;
  }
  SDL_RenderPresent(renderer);
}

// The dummy driver emits a synthetic hidden window on startup. A headless
// input test has no WindowServer to regain focus. Preserve real window events.
static int poll_event(SDL_Event *event) {
  while (SDL_PollEvent(event)) {
    if (event && event->type == SDL_WINDOWEVENT &&
        (event->window.event == SDL_WINDOWEVENT_HIDDEN ||
         event->window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
         event->window.event == SDL_WINDOWEVENT_MINIMIZED) &&
        !strcmp(SDL_GetCurrentVideoDriver(), "dummy")) continue;
    return 1;
  }
  return 0;
}

__attribute__((used, section("__DATA,__interpose")))
static const struct { const void *replacement, *original; } mapping[] = {
  {present, SDL_RenderPresent}, {poll_event, SDL_PollEvent}
};
