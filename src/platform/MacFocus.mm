#import <AppKit/AppKit.h>
#include <SDL.h>
#include <SDL_syswm.h>
#include <deque>

namespace glyph::platform {

// SDL2 dispatches its watches synchronously, before copying the event into
// the queue. At poll time AppKit may already be processing another event.
static bool isActivationClick(Uint32 windowId) {
  NSEvent* source = NSApp.currentEvent;
  if (source.type != NSEventTypeLeftMouseDown && source.type != NSEventTypeRightMouseDown &&
      source.type != NSEventTypeOtherMouseDown) return false;

  SDL_SysWMinfo info{};
  SDL_VERSION(&info.version);
  SDL_Window* window = SDL_GetWindowFromID(windowId);
  return window && SDL_GetWindowWMInfo(window, &info) && info.subsystem == SDL_SYSWM_COCOA &&
         source.window == info.info.cocoa.window &&
         NSPointInRect(source.locationInWindow, source.window.contentView.frame);
}

// SDL2-compat passes a temporary event to watchers. Keep the causes in
// focus-event order instead of changing that temporary copy.
int SDLCALL recordMacFocus(void* data, SDL_Event* event) {
  if (event->type == SDL_WINDOWEVENT && event->window.event == SDL_WINDOWEVENT_FOCUS_GAINED &&
      [NSThread isMainThread]) {
    static_cast<std::deque<bool>*>(data)->push_back(isActivationClick(event->window.windowID));
  }
  return 0;
}

} // namespace glyph::platform
