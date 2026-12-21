#pragma once

// Private to the SDL adapter and its display-free tests. Embedders use SDLSession.h.
#include "platform/SDLDesktopApp.h"
#include "runtime/RuntimeShell.h"

#include <SDL.h>
#ifdef GLYPH_DESKTOP_EXPORT
#include "platform/DesktopExport.h"
#endif
#if GLYPH_HAS_SDL_TTF
#include <SDL_ttf.h>
#endif
#if GLYPH_HAS_SDL_MIXER
#include <SDL_mixer.h>
#endif

#include <array>
#include <atomic>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace glyph::platform {

struct Color {
  Uint8 r = 255;
  Uint8 g = 255;
  Uint8 b = 255;
  Uint8 a = 255;
};

struct TextureAsset {
  SDL_Texture* texture = nullptr;
  int w = 0;
  int h = 0;
  std::vector<Uint32> pixels;
  SDL_Texture* filtered = nullptr;
  render::ColorFilter cachedFilter;
};

struct GlyphTexture {
  SDL_Texture* texture = nullptr;
  int w = 0;
  int h = 0;
  int bearingX = 0;
  int bearingY = 0;
  long advance = 0;
};

struct FontAsset {
#if GLYPH_HAS_SDL_TTF
  std::string path;
  std::map<int, TTF_Font*> fonts;
#endif
  std::map<std::pair<int, char>, GlyphTexture> glyphs;
};

struct AudioAsset {
  std::vector<float> samples;
};

struct Light {
  float x, y, radius;
  Uint8 red, green, blue, alpha;
  bool operator==(const Light&) const = default;
};

struct LightingCache {
  SDL_Texture* radial = nullptr;
  SDL_Texture* map = nullptr;
  int width = 0, height = 0;
  bool fallback = false;
  bool alignedMap = false;
  // At most eight reusable white masks. Colour, intensity and position can
  // animate without regenerating or uploading a texture.
  struct Mask { int size = 0; SDL_Texture* texture = nullptr; };
  std::array<Mask, 8> masks{};
  size_t nextMask = 0;
  std::string ambient;
  std::vector<Light> lights;

  bool prepare(SDL_Renderer* renderer, int w, int h, bool aligned = false);

  SDL_Texture* pixelMask(SDL_Renderer* renderer, int size);

  bool draw(SDL_Renderer* renderer, const Light& light, float sx, float sy, float gain, bool aligned = false);

  bool composite(SDL_Renderer* renderer, const std::string& tint, const std::vector<Light>& points);
};

struct CaptureTargets {
  std::shared_ptr<script::CaptureState> owner;
  SDL_Texture* slots[2]{};
  std::map<std::shared_ptr<script::ImageHandle>, SDL_Texture*> uploaded;
  Color margins[2]{};

  void reset();
};

enum class HapticTarget { None, Controller, Device };

struct LiveReload {
  std::string titleSuffix;
  double elapsed = 0;
  bool resetRequested = false;
};

struct SDLState {
  std::optional<LiveReload> reload;
  CaptureTargets capture;
#ifdef GLYPH_DESKTOP_EXPORT
  std::unique_ptr<DesktopExport> exporter;
#endif
  std::shared_ptr<media::Transfer> handoff;
  std::optional<media::Control> pngDown;
  std::optional<SDL_FingerID> pngFinger;
  unsigned pngToken = 0;
  Uint64 ignorePNGUntil = 0;
  LightingCache lighting;
  SDL_Texture* softwareFrame = nullptr;
  SDL_Window* window = nullptr;
  SDL_Renderer* renderer = nullptr;
#ifdef __EMSCRIPTEN__
  bool softwareSurface = false;
#endif
  Color clearColor{0, 0, 0, 255};
  SDL_AudioDeviceID audioDevice = 0;
  std::function<void(SDL_AudioDeviceID, int)> pauseDevice = SDL_PauseAudioDevice;
  std::function<void(SDL_AudioDeviceID)> clearQueue = SDL_ClearQueuedAudio;
  SDL_AudioSpec audioSpec {};
  std::optional<SDL_FingerID> activeFinger;
  bool backgrounded = false;
  bool blurred = false;
  bool mobileFocusLost = false;
  bool hidden = false;
  bool minimized = false;
  bool suspended = false;
  std::optional<std::deque<bool>> nativeFocusClicks;
  bool guardFocusClick = false;
  Uint32 focusTime = 0;
  std::atomic<bool> focusMuted{false};
  int presentationFps = 0;
  double nextPresent = 0;
  bool userPaused = false;
  bool activationPending = false;
  bool pendingSuspend = false;
  float musicVolume = 0.2f;
  SDL_GameController* controller = nullptr;
  SDL_JoystickID controllerId = -1;
  HapticTarget hapticTarget = HapticTarget::None;
  std::set<SDL_Keycode> keys;
  std::set<Uint8> controllerButtons;
  float controllerX = 0, controllerY = 0;
  std::optional<SDL_FingerID> steeringFinger;
  Vec2 steeringOrigin{};
  float touchX = 0, touchY = 0;
  bool touchJump = false;
  bool mouseDown = false;
  bool nativeAudioPaused = false;
  std::unordered_map<StringId, TextureAsset> textures;
  std::unordered_map<StringId, FontAsset> fonts;
  std::unordered_map<StringId, AudioAsset> audio;
#if GLYPH_HAS_SDL_MIXER
  bool mixerOpen = false;
  std::vector<Mix_Chunk*> finishingSounds;
  std::unordered_map<StringId, Mix_Chunk*> chunks;
  std::unordered_map<StringId, Mix_Music*> music;
  std::map<std::pair<StringId,int>, Mix_Chunk*> pitched;
#endif
};

int fitWindowScale(int width, int height, int requested, SDL_Rect usable);
SDL_Window* createSceneWindow(const game::GameDefinition& scene, const SDLAppOptions& options);

TextureAsset textureFromPixels(SDL_Renderer* renderer, std::vector<Uint32> pixels, int width, int height);
TextureAsset loadTexture(SDL_Renderer* renderer, const std::filesystem::path& path, StringId name);
void clearLoadedAssets(SDLState& sdl, bool keepPlayingSounds = false);
#if GLYPH_HAS_SDL_MIXER
void SDLCALL filterOutput(void* data, Uint8* stream, int length);
#endif

bool openController(SDLState& sdl, int deviceIndex);
void closeController(SDLState& sdl);
void processHaptics(SDLState& sdl, runtime::RuntimeShell& shell);

void updatePause(SDLState& sdl, runtime::RuntimeShell& shell);
void clearControls(SDLState& sdl, runtime::RuntimeShell& shell);
void syncWindow(SDLState& sdl, runtime::RuntimeShell& shell, bool preview = false);
void setLifecyclePaused(SDLState& sdl, runtime::RuntimeShell& shell, bool paused, bool preview = false);
void mobileWindowEvent(SDLState& sdl, runtime::RuntimeShell& shell, Uint8 event);
bool presentationDue(SDLState& sdl, double now);
void requestPause(SDLState& sdl, runtime::RuntimeShell& shell, bool disconnected = false);
void deliverPendingSuspend(SDLState& sdl, runtime::RuntimeShell& shell);

void advanceSimulation(SDLState& sdl, runtime::RuntimeShell& shell, profile::ImageStore& images,
                       const SDLAppOptions& options, double dt);
void pollReload(SDLState& sdl, runtime::RuntimeShell& shell, double dt);
void consumeEvent(SDLState& sdl, runtime::RuntimeShell& shell, const SDL_Event& event, bool& running, bool runUnfocused = false);
void publishPNG(SDLState& sdl, runtime::RuntimeShell& shell);
void bindImages(SDLState& sdl, script::VM& vm, profile::ImageStore& store);

SDL_Rect fittedViewport(int width, int height, int logicalW, int logicalH, bool integerScale);
void renderCommands(SDLState& sdl, const StringInterner& interner,
                    const std::vector<render::DrawCommand>& commands);
void finishLetterbox(SDLState& sdl);
bool drawFrame(SDLState& sdl, bool logical, bool blackBars,
               const std::vector<render::DrawCommand>& commands, const std::function<void()>& draw);
void presentScene(SDLState& sdl, script::VM& vm, const std::vector<render::DrawCommand>& commands,
                  bool logicalSoftware, bool blackBars, const std::function<void()>& overlay);

} // namespace glyph::platform
