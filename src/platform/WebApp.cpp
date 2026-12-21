#include "platform/SDLSession.h"

#include <emscripten.h>

namespace {
std::unique_ptr<glyph::platform::SDLSession> session;

void disposeSession() {
  EM_ASM({
    Module.contextController?.abort();
    Module.contextController = null;
    Module.removeLifecycle?.();
  });
  session.reset();
}

void frame() {
  try {
    if (EM_ASM_INT({ return !!Module.glyphContextLost; }))
      throw std::runtime_error("Graphics context lost. Reload to restart.");
    if (session->frame()) return;
  } catch (const std::exception& error) {
    EM_ASM({ Module.reportError(UTF8ToString($0)); }, error.what());
  }
  emscripten_cancel_main_loop();
  disposeSession();
  EM_ASM({ Module.finished(); });
}
} // namespace

extern "C" EMSCRIPTEN_KEEPALIVE const char* glyph_inspect_profile(
    const char* bytes, unsigned size, const char* key, int schema) {
  using namespace glyph::profile;
  switch (inspectProfile(std::string(bytes, size), key, schema)) {
    case Status::Ready: return "valid";
    case Status::Future: return "future";
    default: return "damaged";
  }
}

extern "C" EMSCRIPTEN_KEEPALIVE int glyph_start(const char* entry, const char* profilePath) {
  if (session) {
    emscripten_cancel_main_loop();
    disposeSession();
  }
  try {
    glyph::runtime::RuntimeShell shell;
    shell.setProfile(std::make_shared<glyph::profile::ProfileStore>(profilePath, [] {
      EM_ASM({ Module.saveProgress(); });
    }));
    shell.loadGameBundle(std::make_shared<glyph::assets::FilesystemAssetSource>("/game"), entry);
    session = std::make_unique<glyph::platform::SDLSession>(std::move(shell), glyph::platform::SDLAppOptions{});
    session->initialize();
    EM_ASM({
      // Direct glyph_start embedders may never install the optional lifecycle.
      Module.glyphContextLost = false;
      Module.contextController = new AbortController();
      Module.canvas.addEventListener("webglcontextlost", () => {
        Module.glyphContextLost = true;
      }, {once: true, signal: Module.contextController.signal});
    });
    emscripten_set_main_loop(frame, 0, false);
    return 1;
  } catch (const std::exception& error) {
    disposeSession();
    EM_ASM({ Module.reportError(UTF8ToString($0) + ": " + UTF8ToString($1)); }, entry, error.what());
    return 0;
  }
}

extern "C" EMSCRIPTEN_KEEPALIVE void glyph_background(int hidden) {
  if (session) session->setBackgrounded(hidden != 0);
}

extern "C" EMSCRIPTEN_KEEPALIVE void glyph_profiler(int enabled) {
  if (session) session->setProfilerEnabled(enabled != 0);
}
