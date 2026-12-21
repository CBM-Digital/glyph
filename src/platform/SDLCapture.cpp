#include "platform/SDLInternal.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace glyph::platform {
#if defined(__MACOSX__) || defined(__IPHONEOS__)
void appleExport(SDL_Window*, media::Control, const profile::Bytes&, std::shared_ptr<media::Transfer>);
#elif defined(__ANDROID__)
bool androidCanShare();
void androidShare(const profile::Bytes&, media::Transfer&);
void androidPoll(media::Transfer&);
#endif

bool exportPending(const SDLState& sdl) {
  bool exporting = bool(sdl.png.handoff);
#ifdef __EMSCRIPTEN__
  // The browser can blur synchronously inside share(), before the next tick.
  exporting |= EM_ASM_INT({ return !!Module.png?.result; });
#endif
  return exporting;
}

void cancelPNG(SDLState& sdl, runtime::RuntimeShell& shell) {
#ifdef GLYPH_DESKTOP_EXPORT
  if (sdl.png.exporter) sdl.png.exporter->cancelActivation();
#endif
  sdl.png.pressed.reset();
  sdl.png.finger.reset();
  shell.host().vm().capture->png.disarm();
#ifdef __EMSCRIPTEN__
  EM_ASM({ Module.png?.clear(); });
#endif
}

void closePNG(SDLState& sdl) {
#ifdef __EMSCRIPTEN__
  EM_ASM({
    if (Module.png) {
      Module.png.clear();
      Module.png.file = null;
    }
  });
#endif
  sdl.png = {};
}

static media::Control normalizedControl(SDLState& sdl, media::Control c) {
  int w, h, width, height;
  SDL_RenderGetLogicalSize(sdl.renderer, &w, &h);
  if (!w || !h || SDL_GetRendererOutputSize(sdl.renderer, &width, &height) || !width || !height)
    return {};
  auto fit = fittedViewport(width, height, w, h, SDL_RenderGetIntegerScale(sdl.renderer));
  return {c.route, (fit.x + c.x * fit.w / w) / width, (fit.y + c.y * fit.h / h) / height,
          c.w * fit.w / w / width, c.h * fit.h / h / height};
}

#ifdef __EMSCRIPTEN__
// The browser has one File per canvas. Rebuild it on return to a stacked
// scene even if both scenes issued the same numeric request token.
static void bindWebFile(PNGSession& session, const std::shared_ptr<script::CaptureState>& scene) {
  auto& png = scene->png;
  session.owner = scene;
  session.token = png.token;
  png.routes = EM_ASM_INT({
    const bridge = Module.png;
    if (!bridge || typeof File === 'undefined') return 0;
    bridge.file = new File([HEAPU8.subarray($0, $0 + $1)], "Image.png", {type:"image/png", lastModified:0});
    return bridge.routes(bridge.file);
  }, png.bytes.data(), png.bytes.size());
}
#endif

void advancePNG(SDLState& sdl, runtime::RuntimeShell& shell) {
  using namespace media;
  auto& png = shell.host().vm().capture->png;
#ifdef __EMSCRIPTEN__
  int status = EM_ASM_INT({ return Module.png?.result || 0; });
  if (status) {
    if (!sdl.png.handoff) {
      sdl.png.handoff = std::make_shared<Transfer>();
      if (auto owner = sdl.png.owner.lock(); owner && owner->png.token == sdl.png.token)
        owner->png.transfer = sdl.png.handoff;
    }
    if (status != int(Result::Busy)) {
      sdl.png.handoff->result = Result(status);
      EM_ASM({ Module.png.result = 0; });
    }
  }
#elif defined(__ANDROID__)
  if (sdl.png.handoff) androidPoll(*sdl.png.handoff);
#endif
#ifdef GLYPH_DESKTOP_EXPORT
  auto& session = sdl.png;
  const auto& scene = shell.host().vm().capture;
  const bool changed = session.owner.lock() != scene || session.token != png.token;
  if (session.exporter) {
    if (changed || !png.encoded()) session.exporter->cancelActivation();
    session.exporter->poll();
  }
  if (session.exporter && png.encoded()) {
    session.exporter->updateRoutes(png, changed);
    session.owner = scene;
    session.token = png.token;
  }
#endif
  if (sdl.png.handoff && sdl.png.handoff->result != Result::Busy) {
#ifdef GLYPH_DESKTOP_EXPORT
    if (png.transfer == sdl.png.handoff && sdl.png.handoff->result == Result::Unsupported)
      png.routes &= ~unsigned(png.lastRoute);
#endif
    // Equal numeric tokens in different VMs do not identify the same export.
    if (png.transfer == sdl.png.handoff) {
      clearControls(sdl, shell);
      sdl.png.ignoreUntil = SDL_GetTicks64() + 350;
    }
    sdl.png.handoff.reset();
  }
#ifdef __EMSCRIPTEN__
  if (png.routes && !sdl.png.handoff) {
    if (sdl.png.owner.lock() != shell.host().vm().capture || sdl.png.token != png.token)
      bindWebFile(sdl.png, shell.host().vm().capture);
    else
      png.routes = EM_ASM_INT({ return Module.png?.routes(Module.png.file) || 0; });
  }
#endif
  if (png.encoded() || png.status(png.token) != Result::Preparing) return;
  png.step();
  if (png.status(png.token) != Result::Ready) return;
#ifdef __EMSCRIPTEN__
  bindWebFile(sdl.png, shell.host().vm().capture);
#elif defined(__MACOSX__)
  png.routes = Share | File;
#elif defined(__IPHONEOS__)
  png.routes = Share;
#elif defined(__ANDROID__)
  png.routes = androidCanShare() ? Share : None;
#elif defined(GLYPH_DESKTOP_EXPORT)
  if (!session.exporter) session.exporter = desktopExport(sdl.window);
  if (session.exporter) {
    session.owner = scene;
    session.token = png.token;
    session.exporter->updateRoutes(png, true);
    return;
  }
#endif
  if (!png.routes) png.unsupported();
}

void publishPNG(SDLState& sdl, runtime::RuntimeShell& shell) {
  auto& png = shell.host().vm().capture->png;
  if (shell.paused() || sdl.lifecycle.blurred || sdl.lifecycle.backgrounded || sdl.png.handoff) png.disarm();
  png.visible = png.controls;
#ifdef __EMSCRIPTEN__
  if (!png.routes) sdl.png.owner.reset();
  else if (sdl.png.owner.lock() != shell.host().vm().capture || sdl.png.token != png.token)
    bindWebFile(sdl.png, shell.host().vm().capture);
  EM_ASM({
    if (Module.png) {
      Module.png.controls = [];
      if (!$0) Module.png.file = null;
    }
  }, png.routes);
  for (auto c : png.visible) {
    auto r = normalizedControl(sdl, c);
    EM_ASM({ Module.png.controls.push({route:$0,x:$1,y:$2,w:$3,h:$4}); }, int(r.route), r.x,r.y,r.w,r.h);
  }
#endif
}

#ifndef __EMSCRIPTEN__
static void beginPNGExport(SDLState& sdl, runtime::RuntimeShell& shell, media::Control hit) {
  auto& png = shell.host().vm().capture->png;
  auto done = png.begin(hit);
  if (!done) return;
  sdl.png.handoff = done;
  clearControls(sdl, shell);
#if defined(__MACOSX__) || defined(__IPHONEOS__)
  appleExport(sdl.window, normalizedControl(sdl, hit), png.bytes, done);
#elif defined(__ANDROID__)
  androidShare(png.bytes, *done);
#elif defined(GLYPH_DESKTOP_EXPORT)
  if (sdl.png.exporter) sdl.png.exporter->start(hit.route, png.bytes, done);
  else done->result = media::Result::Unsupported;
#else
  done->result = media::Result::Unsupported;
#endif
}
#endif

#ifndef __EMSCRIPTEN__
bool pngPointer(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event) {
  bool mouse = event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP;
  bool touch = event.type == SDL_FINGERDOWN || event.type == SDL_FINGERUP;
  if (!mouse && !touch) return false;
  if (SDL_GetTicks64() < sdl.png.ignoreUntil) return true;
  if (mouse && (event.button.button != SDL_BUTTON_LEFT || event.button.which == SDL_TOUCH_MOUSEID))
    return false;
  auto& png = shell.host().vm().capture->png;
  Vec2 pos = mouse ? Vec2{float(event.button.x), float(event.button.y)}
                   : normalizedTouchToLogical(sdl, event.tfinger.x, event.tfinger.y);
  auto hit = png.hit(pos.x, pos.y);
  const auto finger = mouse ? std::optional<SDL_FingerID>{} : std::optional{event.tfinger.fingerId};
  if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_FINGERDOWN) {
    if (sdl.png.pressed) return true;
    if (!hit || sdl.lifecycle.userPaused || sdl.input.mouseDown || sdl.input.activeFinger) return false;
    sdl.png.owner = shell.host().vm().capture;
    sdl.png.pressed = hit;
    sdl.png.token = png.token;
    sdl.png.finger = finger;
    return true;
  }
  if (!sdl.png.pressed) return false;
  if (sdl.png.finger != finger) return true;
  auto pressed = sdl.png.pressed;
  sdl.png.pressed.reset();
  if (pressed == hit && png.token == sdl.png.token && sdl.png.owner.lock() == shell.host().vm().capture)
    beginPNGExport(sdl, shell, *hit);
  return true;
}
#endif

} // namespace glyph::platform
