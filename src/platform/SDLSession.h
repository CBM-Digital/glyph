#pragma once

#include "platform/SDLDesktopApp.h"
#include "runtime/RuntimeShell.h"

namespace glyph::platform {

// Owns SDL resources across frames. The caller supplies the frame clock.
class SDLSession {
public:
  SDLSession(runtime::RuntimeShell shell, SDLAppOptions options);
  ~SDLSession();
  // Native entry point for a caller-configured shell, including its profile.
#ifndef __EMSCRIPTEN__
  int run(int maxFrames = -1);
#endif
  void initialize();
  bool frame();
  void setProfilerEnabled(bool enabled);
  void setBackgrounded(bool paused);
  bool backgrounded() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace glyph::platform
