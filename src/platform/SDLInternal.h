#pragma once

// Private to the SDL adapter and its display-free tests. Embedders use SDLSession.h.
#include "platform/SDLDesktopApp.h"
#include "platform/SDLLifecycle.h"
#include "platform/SDLInput.h"
#include "platform/SDLAudio.h"
#include "platform/SDLFeedback.h"
#include "platform/SDLCapture.h"
#include "platform/SDLPresentation.h"
#include "platform/SDLResources.h"
#include "runtime/RuntimeShell.h"

#include <SDL.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace glyph::platform {

struct Transform {
  float a = 1.0f;
  float b = 0.0f;
  float c = 0.0f;
  float d = 1.0f;
  float tx = 0.0f;
  float ty = 0.0f;
};

struct CaptureTargets {
  std::shared_ptr<script::CaptureState> owner;
  Texture slots[2];
  runtime::ResourceUse slotUse[2];
  struct Upload {
    Texture texture;
    runtime::ResourceUse usage;
    SDL_Texture* get() const { return texture.get(); }
  };
  std::map<std::shared_ptr<script::ImageHandle>, Upload> uploaded;
  Color margins[2]{};
  void inventory(runtime::Inventory& result) const;

  void activate(const std::shared_ptr<script::CaptureState>& scene);
  void releaseUnusedImages();
  void trimPreviews(std::uint64_t limit);
  void reset();

private:
  struct PinnedFrame {
    std::weak_ptr<script::CaptureState> scene;
    Texture texture;
    Color margin;
    runtime::ResourceUse usage;
  };
  std::vector<PinnedFrame> suspended;
  void releaseTextures();
};

struct LiveReload {
  std::string titleSuffix;
  double elapsed = 0;
  bool resetRequested = false;
};

struct SDLState {
  // One contact sheet and one 640x360 RGBA filter working set.
  std::uint64_t previewBudget = 392832, filterBudget = 640 * 360 * 4;
  std::uint64_t nextPresentation = 1;
  bool redrawRequested = true;
  bool consoleProfiler = false;
  runtime::Inventory inventory() const;
  std::optional<runtime::FrameProfiler> profiler;
  std::optional<LiveReload> reload;
  CaptureTargets capture;
  PNGSession png;
  SDL_Window* window = nullptr;
  SDL_Renderer* renderer = nullptr;
#ifdef __EMSCRIPTEN__
  bool softwareSurface = false;
#endif
  SDLPresentation presentation;
  std::vector<Transform> transforms;
  std::vector<Light> lightPoints;
  SDLAudio output;
  SDLInput input;
  SDLLifecycle lifecycle;
  SDLFeedback feedback;
  SDLResources resources;
};

int fitWindowScale(int width, int height, int requested, SDL_Rect usable);
SDL_Window* createSceneWindow(const game::GameDefinition& scene, const SDLAppOptions& options);

void advanceSimulation(SDLState& sdl, runtime::RuntimeShell& shell, profile::ImageStore& images,
                       const SDLAppOptions& options, double dt);
void pollReload(SDLState& sdl, runtime::RuntimeShell& shell, double dt);
void consumeEvent(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event, bool& running, bool runUnfocused = false);
SDL_Texture* imageTexture(SDLState& sdl, const std::shared_ptr<script::ImageHandle>& handle);
void bindImages(SDLState& sdl, script::VM& vm, profile::ImageStore& store);

} // namespace glyph::platform
