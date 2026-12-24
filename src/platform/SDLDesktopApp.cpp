#include "platform/SDLSession.h"
#include "platform/SDLInternal.h"

#include "script/Error.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#else
#include "platform/SDLQueuedWake.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace glyph::platform {
#ifdef __EMSCRIPTEN__
static void fitWebSurface(SDLState& sdl, int logicalWidth, int logicalHeight) {
  // The host page controls the displayed size. Render directly into its device
  // pixels so a sprite drawn at half scale can retain its original texels.
  double cssWidth = 0, cssHeight = 0;
  if (emscripten_get_element_css_size("#canvas", &cssWidth, &cssHeight) != EMSCRIPTEN_RESULT_SUCCESS ||
      cssWidth <= 0 || cssHeight <= 0) return;
  double density = emscripten_get_device_pixel_ratio();
  // A CPU framebuffer can still show texels from double-density art. Avoid
  // drawing those same texels dozens of times on large Retina displays.
  if (sdl.softwareSurface) density = std::min({density, 2 * logicalWidth / cssWidth,
                                               2 * logicalHeight / cssHeight});
  const int width = std::max(1, static_cast<int>(std::lround(cssWidth * density)));
  const int height = std::max(1, static_cast<int>(std::lround(cssHeight * density)));
  int currentWidth, currentHeight;
  SDL_GetWindowSize(sdl.window, &currentWidth, &currentHeight);
  if (width != currentWidth || height != currentHeight) {
    SDL_SetWindowSize(sdl.window, width, height);
    sdl.redrawRequested = true;
  }
}
#endif

int fitWindowScale(int width, int height, int requested, SDL_Rect usable) {
  // Leave room for window decorations above the content.
  if (usable.w <= 0 || usable.h <= 0) return std::min(requested, 3);
  return std::max(1, std::min({requested, usable.w / width, (usable.h - 32) / height}));
}

SDL_Window* createSceneWindow(const game::GameDefinition& scene, const SDLAppOptions& options) {
  const int width = static_cast<int>(scene.logicalSize.x);
  const int height = static_cast<int>(scene.logicalSize.y);
  if (width <= 0 || height <= 0) throw std::runtime_error("Invalid logical window size");
  int scale = 1;
  Uint32 flags = SDL_WINDOW_SHOWN;
#ifdef __EMSCRIPTEN__
  SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
#else
  flags |= SDL_WINDOW_ALLOW_HIGHDPI;
#if !defined(__ANDROID__) && !defined(__IPHONEOS__)
  if (!options.fullscreen && scene.windowScale > 1) {
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(0, &usable) != 0) usable = {};
    scale = fitWindowScale(width, height, scene.windowScale, usable);
  }
#endif
#endif
  if (options.resizableWindow) flags |= SDL_WINDOW_RESIZABLE;
  if (options.fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
  auto* window = SDL_CreateWindow(scene.title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  width * scale, height * scale, flags);
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(__IPHONEOS__)
  if (window && options.resizableWindow && scene.windowScale > 1 && !options.fullscreen)
    SDL_SetWindowMinimumSize(window, width, height);
#endif
  return window;
}

static void applySceneWindow(SDLState& sdl, const game::GameHost& host) {
  const int width = static_cast<int>(host.definition().logicalSize.x);
  const int height = static_cast<int>(host.definition().logicalSize.y);
  SDL_SetWindowTitle(sdl.window, host.definition().title.c_str());
#ifdef __EMSCRIPTEN__
  EM_ASM({ Module.sceneChanged(UTF8ToString($0), $1, $2); }, host.definition().title.c_str(), width, height);
  fitWebSurface(sdl, width, height);
#endif
  SDL_RenderSetLogicalSize(sdl.renderer, width, height);
}

static void activateScene(SDLState& sdl, runtime::RuntimeShell& shell) {
  loadSceneAssets(sdl, shell, true);
  applySceneWindow(sdl, shell.host());
  enqueueSceneMusic(shell.host());
}

void consumeEvent(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event, bool& running, bool runUnfocused) {
  // Events may change the overlay, focus, input visible to view, or render targets.
  sdl.redrawRequested = true;
  if (consumeLifecycleEvent(sdl, shell, event, runUnfocused)) return;
  switch (event.type) {
  case SDL_APP_LOWMEMORY:
    sdl.resources.trimFilters(0);
    sdl.capture.trimPreviews(0);
#if GLYPH_HAS_SDL_MIXER
    sdl.output.trimPitch(0);
#endif
    break;
  case SDL_RENDER_TARGETS_RESET:
    cancelPNG(sdl, shell);
    sdl.presentation.discard();
    sdl.capture.reset();
    sdl.resources.resetTargets();
    break;
  case SDL_RENDER_DEVICE_RESET:
    sdl.resources.invalidateTextures();
    cancelPNG(sdl, shell);
    sdl.presentation.discard();
    sdl.capture.reset();
    break;
  case SDL_QUIT:
    running = false;
    break;
  default:
    consumeInputEvent(sdl, shell, event, running);
    break;
  }
}

static void cleanup(SDLState& sdl) {
  stopFocusWatch(sdl);
  sdl.capture.reset();
  closeController(sdl);
  clearLoadedAssets(sdl);
  sdl.output.close();
  closeGraphicsLibraries();
  if (sdl.renderer) {
    SDL_DestroyRenderer(sdl.renderer);
  }
  closePNG(sdl);
  if (sdl.window) {
    SDL_DestroyWindow(sdl.window);
  }
  SDL_Quit();
}

struct SDLSession::Impl {
  runtime::RuntimeShell shell;
  SDLAppOptions options;
  Impl(runtime::RuntimeShell value, SDLAppOptions appOptions)
      : shell(std::move(value)), options(appOptions) {
    if (const char* enabled = std::getenv("GLYPH_PROFILER")) {
      sdl.consoleProfiler = std::string_view(enabled) == "console";
      if (sdl.consoleProfiler || std::string_view(enabled) == "1") sdl.profiler.emplace();
    }
    if (options.hotReload) sdl.reload = LiveReload{options.titleSuffix};
  }

  SDLState sdl;
  std::unique_ptr<profile::ImageStore> images;
  std::optional<LiveResize> resize;
  bool presented = false;
  bool trace = std::getenv("GLYPH_CADENCE_TRACE") != nullptr;
  Uint64 sleepTicks = 0;
  std::optional<SDL_Event> wakeEvent;
  Uint64 last = 0;
  double frequency = 0;

  void initialize();
  bool frame();
};

SDLSession::SDLSession(runtime::RuntimeShell shell, SDLAppOptions options)
    : impl_(std::make_unique<Impl>(std::move(shell), options)) {}

SDLSession::~SDLSession() { impl_->resize.reset(); cleanup(impl_->sdl); }

void SDLSession::initialize() { impl_->initialize(); }
bool SDLSession::frame() { return impl_->frame(); }
bool SDLSession::backgrounded() const { return impl_->sdl.lifecycle.backgrounded; }

void SDLSession::setProfilerEnabled(bool enabled) {
  impl_->sdl.redrawRequested = true;
  if (enabled) impl_->sdl.profiler.emplace();
  else impl_->sdl.profiler.reset();
}

void SDLSession::setBackgrounded(bool paused) {
  if (paused && impl_->sdl.profiler) impl_->sdl.profiler.emplace();
  impl_->sdl.redrawRequested = true;
  setLifecyclePaused(impl_->sdl, impl_->shell, paused);
  impl_->last = SDL_GetPerformanceCounter();
}

void SDLSession::Impl::initialize() {
  SDL_SetMainReady();
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(__IPHONEOS__)
  SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
#endif
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER) != 0) {
    throw std::runtime_error(std::string("SDL_Init failed: ") + SDL_GetError());
  }

  selectController(sdl);
  initializeGraphicsLibraries();
  startFocusWatch(sdl);
  const auto& initialHost = shell.host();
  images = std::make_unique<profile::ImageStore>(shell.profile().path(),
      std::string(shell.host().vm().interner().resolve(initialHost.definition().id)));
  sdl.window = createSceneWindow(initialHost.definition(), options);
  if (sdl.window) {
#ifdef __EMSCRIPTEN__
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
#endif
    sdl.renderer = SDL_CreateRenderer(sdl.window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!sdl.renderer) {
      sdl.renderer = SDL_CreateRenderer(sdl.window, -1, SDL_RENDERER_SOFTWARE);
#ifdef __EMSCRIPTEN__
      sdl.softwareSurface = true;
#endif
    }
  }
  if (!sdl.window || !sdl.renderer) {
    throw std::runtime_error(std::string("SDL window/renderer creation failed: ") + SDL_GetError());
  }
  applySceneWindow(sdl, initialHost);
  if (!options.title.empty() || !options.titleSuffix.empty())
    SDL_SetWindowTitle(sdl.window, ((options.title.empty() ? initialHost.definition().title : options.title) + options.titleSuffix).c_str());
  SDL_SetRenderDrawBlendMode(sdl.renderer, SDL_BLENDMODE_BLEND);

  sdl.output.open(options.lowLatencyAudio);
  initializeWindowFocus(sdl, shell);
  loadSceneAssets(sdl, shell);
  if (options.resizableWindow && !options.fullscreen)
    resize.emplace(sdl, [this] {
      sdl.presentation.redraw(sdl, shell, options.blackLetterbox);
    });
  last = SDL_GetPerformanceCounter();
  frequency = static_cast<double>(SDL_GetPerformanceFrequency());
}

void pollReload(SDLState& sdl, runtime::RuntimeShell& shell, double dt) {
  if (!sdl.reload) return;
  auto& reload = *sdl.reload;
  const bool reset = std::exchange(reload.resetRequested, false);
  reload.elapsed += dt;
  if (!reset && reload.elapsed < 0.25) return;
  reload.elapsed = 0;
  try {
    const auto result = reset ? shell.reload(game::ReloadMode::Reset) : shell.reloadIfChanged();
    if (!result) return;
    sdl.redrawRequested = true;
    if (!result->success) throw script::RuntimeError(result->error);
    if (reset) clearDeviceControls(sdl, shell);
    else {
      stopHaptics(sdl);
      cancelPNG(sdl, shell);
    }
    shell.clearStatusError();
    loadSceneAssets(sdl, shell);
    SDL_SetWindowTitle(sdl.window, (shell.host().definition().title + reload.titleSuffix).c_str());
    SDL_RenderSetLogicalSize(sdl.renderer, static_cast<int>(shell.host().definition().logicalSize.x),
                             static_cast<int>(shell.host().definition().logicalSize.y));
    std::cerr << "reloaded " << shell.currentSceneFile().string() << '\n';
  } catch (const script::ScriptError& error) {
    sdl.redrawRequested = true;
    shell.setStatusError(error.what());
    std::cerr << "reload failed: " << shell.statusError() << '\n';
  }
}

void advanceSimulation(SDLState& sdl, runtime::RuntimeShell& shell, profile::ImageStore& images,
                       const SDLAppOptions& options, double dt) {
  if (sdl.lifecycle.backgrounded) return;
  pollReload(sdl, shell, dt);
  const auto bindScene = [&] { bindImages(sdl, shell.host().vm(), images); };
  bindScene();
  auto& png = shell.host().vm().capture->png;
  if (exportPending(sdl) || png.status(png.token) == media::Result::Preparing)
    sdl.redrawRequested = true;
  advancePNG(sdl, shell);
  prepareFrameInput(sdl, shell);

  const auto drain = [&] {
    processHaptics(sdl, shell);
    sdl.output.process(shell.host(), sdl.nextPresentation);
  };
  const auto activate = [&] {
    sdl.redrawRequested = true;
    clearControls(sdl, shell);
    bindScene();
    try {
      activateScene(sdl, shell);
    } catch (const script::ScriptError& error) {
      // The stack already changed. Stop catch-up until resources are ready.
      if (!sdl.lifecycle.activationPending) std::cerr << "scene activation failed: " << error.what() << '\n';
      shell.setStatusError(error.what());
      setActivationPending(sdl, shell, true);
      return;
    }
    if (sdl.lifecycle.activationPending) {
      shell.clearStatusError();
      setActivationPending(sdl, shell, false);
    }
    syncWindow(sdl, shell, options.runUnfocused);
    if (!options.title.empty() || !options.titleSuffix.empty())
      SDL_SetWindowTitle(sdl.window, ((options.title.empty() ? shell.host().definition().title : options.title) + options.titleSuffix).c_str());
    std::cerr << "activated scene " << shell.currentScenePath() << '\n';
  };
  if (sdl.lifecycle.activationPending && shell.host().navigation().commands().empty()) {
    activate();
    if (sdl.lifecycle.activationPending) return;
  }
  // Manual navigation can replace the current host even on a zero-tick frame.
  if (!shell.host().navigation().commands().empty()) drain();
  shell.advance(std::min(dt, 0.25), {
      .afterUpdate = [&] {
        sdl.lifecycle.tickPending = true;
        if (std::exchange(sdl.lifecycle.inputPending, false)) sdl.redrawRequested = true;
        if (sdl.lifecycle.blurred) syncWindow(sdl, shell, options.runUnfocused);
        if (!shell.host().navigation().commands().empty()) drain();
      },
      .onSceneActivated = activate,
      .onNavigationDiagnostic = [](const std::string& message) {
        std::cerr << "navigation: " << message << '\n';
      },
      .profile = sdl.profiler ? &sdl.profiler->pending : nullptr});
  // Keep the normal per-frame coalescing of feedback and drain initial music
  // even when a transition lands on the last fixed step.
  if (!sdl.lifecycle.activationPending) drain();
}

bool SDLSession::Impl::frame() {
  presented = false;
#ifdef __EMSCRIPTEN__
  const auto logical = shell.host().definition().logicalSize;
  fitWebSurface(sdl, static_cast<int>(logical.x), static_cast<int>(logical.y));
#endif
  bool running = true;
  const Uint64 now = SDL_GetPerformanceCounter();
  const double dt = static_cast<double>(now - last) / frequency;
  last = now;

  shell.beginFrame();
  if (wakeEvent) {
    consumeEvent(sdl, shell, *wakeEvent, running, options.runUnfocused);
    wakeEvent.reset();
  }
  SDL_Event event;
  while (resize ? resize->poll(&event) : SDL_PollEvent(&event)) {
    consumeEvent(sdl, shell, event, running, options.runUnfocused);
  }

  if (sdl.lifecycle.blurred && !sdl.lifecycle.backgrounded) syncWindow(sdl, shell, options.runUnfocused);
  const auto inputEnd = trace ? SDL_GetPerformanceCounter() : 0;
  if (sdl.lifecycle.backgrounded) {
    if (sdl.profiler) sdl.profiler.emplace();
  } else {
    // SDL can block inside the event pump for the entire suspension, even
    // delivering both transitions in one batch. Discard both intervals.
    const bool restored = std::exchange(sdl.lifecycle.resetClock, false);
    if (restored) last = SDL_GetPerformanceCounter();
    advanceSimulation(sdl, shell, *images, options, restored ? 0 : dt);
  }
  const auto simEnd = trace ? SDL_GetPerformanceCounter() : 0;
  auto viewEnd = simEnd;
  if (!sdl.lifecycle.activationPending && !sdl.lifecycle.backgrounded &&
      presentationDue(sdl, now / frequency, shell.host().vm().foregroundFps)) {
    sdl.redrawRequested = false;
    sdl.presentation.present(sdl, shell, options.blackLetterbox, trace ? &viewEnd : nullptr);
    publishPNG(sdl, shell);
    presented = true;
    if (resize) resize->presented();
  }
  shell.endFrame();
  if (trace) {
    const double ms = 1000 / frequency;
    std::cerr << "cadence dt=" << dt * 1000 << " sleep=" << sleepTicks * ms
              << " input=" << (inputEnd - now) * ms << " simulation=" << (simEnd - inputEnd) * ms
              << " view=" << (viewEnd - simEnd) * ms
              << " presentation=" << (presented ? (SDL_GetPerformanceCounter() - viewEnd) * ms : 0)
              << " presented=" << presented << '\n';
  }
  return running;
}

#ifndef __EMSCRIPTEN__
int runSDLAppWithShell(runtime::RuntimeShell shell, int maxFrames, const SDLAppOptions& options) {
  if(const char* overridePath=std::getenv("GLYPH_PROFILE_PATH")) {
    shell.openProfile(overridePath);
  } else if(char* pref=SDL_GetPrefPath("Glyph","Arcade")) {
    shell.openProfile(std::filesystem::path(pref)/"profile.glyphdata");
    SDL_free(pref);
  } else {
    shell.openProfile({});
  }
  return SDLSession(std::move(shell), options).run(maxFrames);
}

int SDLSession::run(int maxFrames) {
  initialize();
  std::optional<SDLQueuedWake> queued;
  int frames = 0;
  while (frame()) {
    auto& app = *impl_;
    if (app.presented && maxFrames >= 0 && ++frames >= maxFrames) break;
    // A bounded desktop run must also terminate on a static pause overlay.
    if (maxFrames >= 0 && app.shell.paused()) app.sdl.redrawRequested = true;
    const auto start = SDL_GetPerformanceCounter();
    const int timeout = waitMilliseconds(app.sdl, app.shell, start / app.frequency,
                                         (start - app.last) / app.frequency);
    app.sleepTicks = 0;
    const auto& life = app.sdl.lifecycle;
    if (life.hidden || life.minimized || life.suspended) {
      if (!queued) queued.emplace();
    } else {
      queued.reset();
    }
    if (timeout) {
      if (!queued || queued->wait(timeout)) {
        // The watch runs just before enqueue. Allow the producer to finish.
        const int wait = queued ? 1 : timeout;
        SDL_Event event;
        if (app.resize ? app.resize->poll(&event, wait) : SDL_WaitEventTimeout(&event, wait))
          app.wakeEvent = event;
      }
      if (app.trace) app.sleepTicks = SDL_GetPerformanceCounter() - start;
    }
  }
  return 0;
}

int runSDLApp(const std::string& gameFileString, int maxFrames, const SDLAppOptions& options) {
  return runSDLAppWithShell(runtime::RuntimeShell(std::filesystem::path(gameFileString)), maxFrames, options);
}

int runSDLApp(std::shared_ptr<assets::IAssetSource> assetSource, const std::string& entryPath, int maxFrames,
              const SDLAppOptions& options) {
  return runSDLAppWithShell(runtime::RuntimeShell(std::move(assetSource), entryPath), maxFrames, options);
}

std::string bundledDemoPath() {
  std::filesystem::path base;
  if(char* value=SDL_GetBasePath()) { base=value; SDL_free(value); }
  for(const auto& path : {base/"arcade/demo.glyph", base/"../Resources/arcade/demo.glyph", std::filesystem::path("examples/arcade/demo.glyph")}) {
    if(std::filesystem::exists(path)) return path.string();
  }
  throw script::RuntimeError("Demo assets missing. Install the arcade directory beside the executable.");
}

int runSDLDesktop(const std::string& gameFile, int maxFrames) {
  SDLAppOptions options;
  options.hotReload = true;
  options.resizableWindow = true;
  return runSDLApp(gameFile, maxFrames, options);
}

#endif

} // namespace glyph::platform
