#include "platform/SDLSession.h"
#include "platform/SDLInternal.h"

#include "render/DrawCommand.h"
#include "runtime/RuntimeShell.h"
#include "script/Error.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#endif
#if GLYPH_HAS_SDL_IMAGE
#include <SDL_image.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <span>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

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
  if (width != currentWidth || height != currentHeight) SDL_SetWindowSize(sdl.window, width, height);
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

static std::optional<std::vector<Uint32>> loadPPM(const std::filesystem::path& path, int& width, int& height) {
  std::ifstream input(path);
  if (!input) {
    return std::nullopt;
  }

  std::string magic;
  input >> magic;
  if (magic != "P3") {
    return std::nullopt;
  }

  input >> width >> height;
  int maxValue = 255;
  input >> maxValue;
  if (width <= 0 || height <= 0 || maxValue <= 0) {
    return std::nullopt;
  }

  std::vector<Uint32> pixels(static_cast<std::size_t>(width * height));
  for (int i = 0; i < width * height; ++i) {
    int r = 0;
    int g = 0;
    int b = 0;
    input >> r >> g >> b;
    r = std::clamp(r * 255 / maxValue, 0, 255);
    g = std::clamp(g * 255 / maxValue, 0, 255);
    b = std::clamp(b * 255 / maxValue, 0, 255);
    pixels[static_cast<std::size_t>(i)] =
        0xff000000u | (static_cast<Uint32>(r) << 16u) | (static_cast<Uint32>(g) << 8u) |
        static_cast<Uint32>(b);
  }
  return pixels;
}

TextureAsset textureFromPixels(SDL_Renderer* renderer, std::vector<Uint32> pixels, int width, int height) {
  auto* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, width, height);
  if (!texture || SDL_UpdateTexture(texture, nullptr, pixels.data(), width * sizeof(Uint32)) < 0) {
    SDL_DestroyTexture(texture);
    throw script::RuntimeError(std::string("unable to upload sprite texture: ") + SDL_GetError());
  }
  SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
  return TextureAsset{texture, width, height, std::move(pixels)};
}

static TextureAsset makeFallbackTexture(SDL_Renderer* renderer, StringId name) {
  constexpr int size = 32;
  std::vector<Uint32> pixels(size * size);
  const Uint8 r = static_cast<Uint8>(80 + (name * 53) % 160);
  const Uint8 g = static_cast<Uint8>(80 + (name * 97) % 160);
  const Uint8 b = static_cast<Uint8>(80 + (name * 31) % 160);
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      const bool border = x < 2 || y < 2 || x >= size - 2 || y >= size - 2;
      const bool checker = ((x / 8) + (y / 8)) % 2 == 0;
      const Uint8 shade = static_cast<Uint8>(border ? 255 : (checker ? 210 : 140));
      pixels[static_cast<std::size_t>(y * size + x)] =
          0xff000000u | (static_cast<Uint32>((r * shade) / 255) << 16u) |
          (static_cast<Uint32>((g * shade) / 255) << 8u) | static_cast<Uint32>((b * shade) / 255);
    }
  }
  return textureFromPixels(renderer, pixels, size, size);
}

TextureAsset loadTexture(SDL_Renderer* renderer, const std::filesystem::path& path, StringId name) {
  int w = 0;
  int h = 0;
#if GLYPH_HAS_SDL_IMAGE
  SDL_Surface* surface = IMG_Load(path.string().c_str());
#else
  SDL_Surface* surface = nullptr;
#endif
  if (!surface) {
    if (auto ppm = loadPPM(path, w, h))
      return textureFromPixels(renderer, std::move(*ppm), w, h);
    surface = SDL_LoadBMP(path.string().c_str());
  }
  if (surface) {
    SDL_Surface* argb = SDL_ConvertSurfaceFormat(surface, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(surface);
    if (argb) {
      w = argb->w;
      h = argb->h;
      std::vector<Uint32> pixels(static_cast<std::size_t>(w) * h);
      for (int y = 0; y < h; ++y)
        std::memcpy(pixels.data() + static_cast<std::size_t>(y) * w,
                    static_cast<Uint8*>(argb->pixels) + static_cast<std::size_t>(y) * argb->pitch,
                    w * sizeof(Uint32));
      SDL_FreeSurface(argb);
      return textureFromPixels(renderer, std::move(pixels), w, h);
    }
  }

  std::cerr << "warning: using fallback texture for " << path << '\n';
  return makeFallbackTexture(renderer, name);
}

static FontAsset loadFont(const std::filesystem::path& path, SDLState& sdl) {
  FontAsset font;
#if GLYPH_HAS_SDL_TTF
  font.path = path.string();
#else
  (void)path;
#endif
  (void)sdl;
  return font;
}

static void loadSDLAssets(SDLState& sdl, runtime::RuntimeShell& shell) {
  for (const auto& asset : shell.host().assets().assets()) {
    const auto path = shell.assetPath(asset.path);
    switch (asset.type) {
    case assets::AssetType::Texture:
      sdl.textures[asset.name] = loadTexture(sdl.renderer, path, asset.name);
      break;
    case assets::AssetType::Font:
      sdl.fonts[asset.name] = loadFont(path, sdl);
      break;
    case assets::AssetType::Sound:
    case assets::AssetType::Music:
      sdl.output.load(asset, path);
      break;
    case assets::AssetType::Script:
    case assets::AssetType::Unknown:
      break;
    }
  }
}

void clearLoadedAssets(SDLState& sdl, bool keepPlayingSounds) {
  for (auto& [_, texture] : sdl.textures) {
    SDL_DestroyTexture(texture.filtered);
    if (texture.texture) {
      SDL_DestroyTexture(texture.texture);
    }
  }
  sdl.textures.clear();
  for (auto& [_, font] : sdl.fonts) {
    for (auto& [__, glyph] : font.glyphs) {
      if (glyph.texture) {
        SDL_DestroyTexture(glyph.texture);
      }
    }
#if GLYPH_HAS_SDL_TTF
    for (auto& [__, ttf] : font.fonts) {
      if (ttf) {
        TTF_CloseFont(ttf);
      }
    }
#endif
  }
  sdl.fonts.clear();
  sdl.output.clearAssets(keepPlayingSounds);
}

static void activateScene(SDLState& sdl, runtime::RuntimeShell& shell) {
  clearLoadedAssets(sdl, true);
  loadSDLAssets(sdl, shell);
  applySceneWindow(sdl, shell.host());
  enqueueSceneMusic(shell.host());
}

void consumeEvent(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event, bool& running, bool runUnfocused) {
  if (consumeLifecycleEvent(sdl, shell, event, runUnfocused)) return;
  switch (event.type) {
  case SDL_RENDER_TARGETS_RESET:
    cancelPNG(sdl, shell);
    sdl.capture.reset();
    sdl.lighting.ambient.clear();
    break;
  case SDL_RENDER_DEVICE_RESET:
    cancelPNG(sdl, shell);
    sdl.capture.reset();
    SDL_DestroyTexture(sdl.softwareFrame);
    sdl.softwareFrame = nullptr;
    SDL_DestroyTexture(sdl.lighting.radial);
    SDL_DestroyTexture(sdl.lighting.map);
    for (auto mask : sdl.lighting.masks) SDL_DestroyTexture(mask.texture);
    sdl.lighting = {};
    break;
  case SDL_QUIT:
    running = false;
    break;
  default:
    consumeInputEvent(sdl, shell, event, running);
    break;
  }
}

// AppKit can run an entire resize inside SDL_PollEvent. Replay the last
// frame on the render thread without ticking the game or consuming input.
class LiveResize {
  SDLState& sdl;
  std::function<void()> redraw;
  SDL_threadID thread = SDL_ThreadID();
  int width = 0, height = 0;
  bool polling = false;

  static int SDLCALL watch(void* data, SDL_Event* event) {
    auto& self = *static_cast<LiveResize*>(data);
    if (event->type != SDL_WINDOWEVENT || event->window.event != SDL_WINDOWEVENT_EXPOSED ||
        SDL_ThreadID() != self.thread || !self.polling || self.sdl.lifecycle.backgrounded ||
        event->window.windowID != SDL_GetWindowID(self.sdl.window)) return 0;
    int w, h;
    if (SDL_GetRendererOutputSize(self.sdl.renderer, &w, &h) == 0 &&
        (w != self.width || h != self.height)) {
      self.polling = false;
      self.width = w;
      self.height = h;
      try { self.redraw(); }
      catch (const std::exception& e) { SDL_Log("Resize redraw failed: %s", e.what()); }
      self.polling = true;
    }
    return 0;
  }

public:
  LiveResize(SDLState& state, std::function<void()> draw) : sdl(state), redraw(std::move(draw)) {
    SDL_AddEventWatch(watch, this);
  }
  LiveResize(const LiveResize&) = delete;
  ~LiveResize() { SDL_DelEventWatch(watch, this); }

  int poll(SDL_Event* event) {
    polling = true;
    const int result = SDL_PollEvent(event);
    polling = false;
    return result;
  }

  void presented() { SDL_GetRendererOutputSize(sdl.renderer, &width, &height); }
};

static void cleanup(SDLState& sdl) {
  stopFocusWatch(sdl);
  sdl.capture.reset();
  closeController(sdl);
  clearLoadedAssets(sdl);
  sdl.output.close();
#if GLYPH_HAS_SDL_TTF
  TTF_Quit();
#endif
#if GLYPH_HAS_SDL_IMAGE
  IMG_Quit();
#endif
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
    if (options.hotReload) sdl.reload = LiveReload{options.titleSuffix};
  }

  SDLState sdl;
  std::unique_ptr<profile::ImageStore> images;
  SDLPresentation presentation;
  std::optional<LiveResize> resize;
  bool presented = false;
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

void SDLSession::setBackgrounded(bool paused) {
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
#if GLYPH_HAS_SDL_IMAGE
  const int imageFlags = IMG_INIT_PNG | IMG_INIT_JPG;
  if ((IMG_Init(imageFlags) & IMG_INIT_PNG) == 0) {
    std::cerr << "warning: SDL_image PNG initialization failed: " << IMG_GetError() << '\n';
  }
#endif
#if GLYPH_HAS_SDL_TTF
  if (TTF_Init() != 0) {
    std::cerr << "warning: SDL_ttf initialization failed; using built-in bitmap text: " << TTF_GetError()
              << '\n';
  }
#endif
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
  if (!options.titleSuffix.empty())
    SDL_SetWindowTitle(sdl.window, (initialHost.definition().title + options.titleSuffix).c_str());
  SDL_SetRenderDrawBlendMode(sdl.renderer, SDL_BLENDMODE_BLEND);

  sdl.output.open(options.lowLatencyAudio);
  initializeWindowFocus(sdl, shell);
  loadSDLAssets(sdl, shell);
  if (options.resizableWindow && !options.fullscreen)
    resize.emplace(sdl, [this] {
      if (!presentation.commands.empty()) presentation.present(sdl, shell, options.blackLetterbox);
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
    if (!result->success) throw script::RuntimeError(result->error);
    if (reset) clearDeviceControls(sdl, shell);
    else {
      stopHaptics(sdl);
      cancelPNG(sdl, shell);
    }
    shell.clearStatusError();
    clearLoadedAssets(sdl);
    loadSDLAssets(sdl, shell);
    SDL_SetWindowTitle(sdl.window, (shell.host().definition().title + reload.titleSuffix).c_str());
    SDL_RenderSetLogicalSize(sdl.renderer, static_cast<int>(shell.host().definition().logicalSize.x),
                             static_cast<int>(shell.host().definition().logicalSize.y));
    std::cerr << "reloaded " << shell.currentSceneFile().string() << '\n';
  } catch (const script::ScriptError& error) {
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
  advancePNG(sdl, shell);
  prepareFrameInput(sdl, shell);

  const auto drain = [&] {
    processHaptics(sdl, shell);
    sdl.output.process(shell.host());
  };
  const auto activate = [&] {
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
    if (!options.titleSuffix.empty())
      SDL_SetWindowTitle(sdl.window, (shell.host().definition().title + options.titleSuffix).c_str());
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
        if (sdl.lifecycle.blurred) syncWindow(sdl, shell, options.runUnfocused);
        if (!shell.host().navigation().commands().empty()) drain();
      },
      .onSceneActivated = activate,
      .onNavigationDiagnostic = [](const std::string& message) {
        std::cerr << "navigation: " << message << '\n';
      }});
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
  SDL_Event event;
  while (resize ? resize->poll(&event) : SDL_PollEvent(&event)) {
    consumeEvent(sdl, shell, event, running, options.runUnfocused);
  }

  if (sdl.lifecycle.blurred && !sdl.lifecycle.backgrounded) syncWindow(sdl, shell, options.runUnfocused);
  if (sdl.lifecycle.backgrounded) {
    shell.endFrame();
    return running;
  }

  advanceSimulation(sdl, shell, *images, options, dt);
  if (sdl.lifecycle.activationPending || sdl.lifecycle.backgrounded || !presentationDue(sdl, now / static_cast<double>(frequency))) {
    shell.endFrame();
    // Skipping vsync must not turn the event loop into a busy spin.
    SDL_Delay(1);
    return running;
  }
  presentation.commands = shell.renderView();
  presentation.present(sdl, shell, options.blackLetterbox);
  publishPNG(sdl, shell);
  presented = true;
  if (resize) resize->presented();
  shell.endFrame();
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
  int frames = 0;
  while (frame()) {
    if (backgrounded()) SDL_Delay(50);
    else if (impl_->presented && maxFrames >= 0 && ++frames >= maxFrames) break;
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
