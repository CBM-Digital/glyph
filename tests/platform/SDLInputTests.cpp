// Exercise the real SDL event adapter with synthetic events, without a display.
#include "platform/SDLInternal.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>
using namespace glyph;

#if SDL_VERSION_ATLEAST(2, 24, 0)
static int SDLCALL recordRumble(void* data, Uint16 low, Uint16 high) {
  *static_cast<std::pair<Uint16, Uint16>*>(data) = {low, high};
  // SDL2-compat forwards this callback to SDL3, which expects boolean success.
  SDL_version version{};
  SDL_GetVersion(&version);
  if (version.minor == 32 && version.patch >= 50) return 1;
  return 0;
}
#endif

static void testControllerRouting(platform::SDLState& sdl, runtime::RuntimeShell& shell,
                                  SDL_JoystickID active, SDL_JoystickID other) {
  bool running = true;
  auto send = [&](Uint32 type, SDL_JoystickID id, Uint8 button = 0) {
    SDL_Event event{};
    event.type = type;
    if (type == SDL_CONTROLLERAXISMOTION) {
      event.caxis.which = id;
      event.caxis.axis = SDL_CONTROLLER_AXIS_LEFTX;
      event.caxis.value = 32767;
    } else if (type == SDL_CONTROLLERDEVICEREMOVED) {
      event.cdevice.which = id;
    } else {
      event.cbutton.which = id;
      event.cbutton.button = button;
    }
    platform::consumeEvent(sdl, shell, event, running);
  };
  auto axis = shell.host().vm().interner().intern(":move-x");
  auto confirm = shell.host().vm().interner().intern(":confirm");
  send(SDL_CONTROLLERAXISMOTION, other);
  send(SDL_CONTROLLERBUTTONDOWN, other, SDL_CONTROLLER_BUTTON_A);
  send(SDL_CONTROLLERBUTTONDOWN, other, SDL_CONTROLLER_BUTTON_START);
  send(SDL_CONTROLLERDEVICEREMOVED, other);
  if (shell.paused() || shell.input().axis(axis) || shell.input().held(confirm) || sdl.input.controllerId != active)
    throw std::runtime_error("inactive controller changed gameplay");
  send(SDL_CONTROLLERAXISMOTION, active);
  send(SDL_CONTROLLERBUTTONDOWN, active, SDL_CONTROLLER_BUTTON_A);
  send(SDL_CONTROLLERBUTTONUP, other, SDL_CONTROLLER_BUTTON_A);
  if (shell.input().axis(axis) != 1 || !shell.input().held(confirm))
    throw std::runtime_error("active controller lost input");
  send(SDL_CONTROLLERBUTTONUP, active, SDL_CONTROLLER_BUTTON_A);
  if (shell.input().held(confirm)) throw std::runtime_error("active release ignored");
}

static void testHaptics() {
  runtime::RuntimeShell shell(std::filesystem::path(GLYPH_SOURCE_DIR) / "examples/window-focus/game.glyph");
  platform::SDLState sdl;
  auto& vm = shell.host().vm();
  const auto play = [&] {
    vm.evalSource("(haptic/play 0.5 :duration 1)");
    platform::processHaptics(sdl, shell);
    if (vm.pendingHaptic) throw std::runtime_error("haptic request was retained");
  };
  std::vector<Uint32> pulses;
  sdl.feedback.device = [&](SDL_GameController* controller, float strength, Uint32 duration) {
    if (duration && (controller != sdl.input.controller || strength != 0.5f))
      throw std::runtime_error("device fallback lost controller or strength");
    pulses.push_back(duration);
  };
  play(); // No controller attached.
  if (pulses != std::vector<Uint32>{1000}) throw std::runtime_error("missing device fallback");
  platform::closeController(sdl);
  platform::closeController(sdl);
  if (pulses != std::vector<Uint32>{1000, 0}) throw std::runtime_error("cancel fallback once on shutdown");
  play();
#if !SDL_VERSION_ATLEAST(2, 24, 0)
  sdl.input.controllerId = 42;
  testControllerRouting(sdl, shell, 42, 43);
#endif
#if SDL_VERSION_ATLEAST(2, 24, 0)
  if (SDL_Init(SDL_INIT_GAMECONTROLLER) < 0) throw std::runtime_error(SDL_GetError());
  std::pair<Uint16, Uint16> motors{};
  SDL_VirtualJoystickDesc desc{};
  desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
  desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
  desc.naxes = SDL_CONTROLLER_AXIS_MAX;
  desc.nbuttons = SDL_CONTROLLER_BUTTON_MAX;
  desc.userdata = &motors;
  desc.Rumble = recordRumble;
  const int index = SDL_JoystickAttachVirtualEx(&desc);
  if (platform::openController(sdl, -1) || sdl.input.controller || sdl.input.controllerId != -1)
    throw std::runtime_error("invalid device must leave selection empty");
  if (index < 0 || !platform::openController(sdl, index))
    throw std::runtime_error(SDL_GetError());
  if (sdl.input.controllerId != SDL_JoystickGetDeviceInstanceID(index) || platform::openController(sdl, index))
    throw std::runtime_error("controller selection must retain one instance");
  std::pair<Uint16, Uint16> otherMotors{};
  desc.userdata = &otherMotors;
  const int otherIndex = SDL_JoystickAttachVirtualEx(&desc);
  if (otherIndex < 0) throw std::runtime_error(SDL_GetError());
  testControllerRouting(sdl, shell, sdl.input.controllerId, SDL_JoystickGetDeviceInstanceID(otherIndex));
  play();
  if (otherMotors.first || otherMotors.second) throw std::runtime_error("inactive controller rumbled");
  if (motors.first != 32768 || motors.second != 32768) throw std::runtime_error("controller strength");
  if (pulses != std::vector<Uint32>{1000, 0, 1000, 0})
    throw std::runtime_error("controller did not replace device pulse");
  // Fail the next start, but let SDL stop the previous virtual controller pulse.
  sdl.feedback.rumble = [](SDL_GameController* pad, Uint16 low, Uint16 high, Uint32 ms) {
    return ms ? -1 : SDL_GameControllerRumble(pad, low, high, ms);
  };
  play();
  if (motors.first || motors.second || pulses.back() != 1000 ||
      sdl.feedback.target != platform::HapticTarget::Device)
    throw std::runtime_error("failed rumble did not replace controller with device");
  sdl.feedback.rumble = SDL_GameControllerRumble;
  play();
  if (pulses.back() != 0 || !motors.first) throw std::runtime_error("rumble recovery");
  vm.evalSource("(haptic/stop)");
  platform::processHaptics(sdl, shell);
  if (motors.first || motors.second) throw std::runtime_error("controller stop");
  play();
  sdl.lifecycle.blurred = true;
  platform::syncWindow(sdl, shell);
  if (motors.first || motors.second) throw std::runtime_error("rumble on blur");
  play();
  if (motors.first || motors.second) throw std::runtime_error("rumble while blurred");
  sdl.lifecycle.blurred = false;
  platform::syncWindow(sdl, shell);
  sdl.lifecycle.userPaused = false;
  platform::updatePause(sdl, shell);
  // Only test automatic selection in an isolated virtual device list. Never
  // send test rumble to a physical controller attached to the test machine.
  if (index == 0 && otherIndex == 1 && SDL_NumJoysticks() == 2) {
    bool running = true;
    const auto deviceEvent = [&](Uint32 type, Sint32 which) {
      SDL_Event event{};
      event.type = type;
      event.cdevice.which = which;
      platform::consumeEvent(sdl, shell, event, running);
    };
    const auto first = sdl.input.controllerId;
    const auto second = SDL_JoystickGetDeviceInstanceID(otherIndex);
    testControllerRouting(sdl, shell, first, second);
    play();
    if (SDL_JoystickDetachVirtual(index) < 0) throw std::runtime_error(SDL_GetError());
    deviceEvent(SDL_CONTROLLERDEVICEREMOVED, first);
    if (!shell.paused() || sdl.input.controllerId != second || sdl.input.controllerX ||
        shell.input().axis(vm.interner().intern(":move-x")) ||
        sdl.feedback.target != platform::HapticTarget::None)
      throw std::runtime_error("disconnect should clear input, pause and select the remaining controller");
    sdl.lifecycle.userPaused = false;
    platform::updatePause(sdl, shell);
    play();
    if (otherMotors.first != 32768 || otherMotors.second != 32768)
      throw std::runtime_error("replacement controller did not rumble");
    // Removing index zero shifted the second controller to index zero.
    if (SDL_JoystickDetachVirtual(0) < 0) throw std::runtime_error(SDL_GetError());
    deviceEvent(SDL_CONTROLLERDEVICEREMOVED, second);
    if (sdl.input.controller || sdl.input.controllerId != -1) throw std::runtime_error("stale controller selection");
    int reconnected = SDL_JoystickAttachVirtualEx(&desc);
    if (reconnected < 0) throw std::runtime_error(SDL_GetError());
    deviceEvent(SDL_CONTROLLERDEVICEADDED, reconnected);
    if (!sdl.input.controller || sdl.input.controllerId != SDL_JoystickGetDeviceInstanceID(reconnected) || !shell.paused())
      throw std::runtime_error("reconnect must select the new instance without resuming");
    platform::closeController(sdl);
    SDL_JoystickDetachVirtual(reconnected);
  } else {
    platform::closeController(sdl);
    SDL_JoystickDetachVirtual(otherIndex);
    SDL_JoystickDetachVirtual(index);
  }
  SDL_Quit();
#endif
}

static void testPauseReasons() {
  runtime::RuntimeShell shell(std::filesystem::path(GLYPH_SOURCE_DIR) / "examples/window-focus/game.glyph");
  platform::SDLState sdl;
  std::vector<int> transitions;
  int mutes = 0;
  sdl.output.audioDevice = 1;
  sdl.output.pauseDevice = [&](SDL_AudioDeviceID, int paused) { transitions.push_back(paused); };
  sdl.output.clearQueue = [&](SDL_AudioDeviceID) { ++mutes; };
  shell.host().vm().evalSource("(window/unfocused :continue :mute true)");
  sdl.lifecycle.blurred = true;
  platform::syncWindow(sdl, shell);
  platform::syncWindow(sdl, shell);
  if (!sdl.output.focusMuted || mutes != 1 || !transitions.empty())
    throw std::runtime_error("visible blur mutes once without pausing playback");
  sdl.lifecycle.blurred = false;
  platform::syncWindow(sdl, shell);
  platform::requestPause(sdl, shell);
  platform::setLifecyclePaused(sdl, shell, true);
  platform::setLifecyclePaused(sdl, shell, true);
  platform::setLifecyclePaused(sdl, shell, false);
  if (!shell.paused() || !shell.host().audio().paused() || transitions != std::vector<int>{1})
    throw std::runtime_error("foreground must retain manual pause");
  platform::requestPause(sdl, shell);
  platform::updatePause(sdl, shell);
  if (shell.paused() || transitions != std::vector<int>{1, 0})
    throw std::runtime_error("one native resume per manual pause");

  shell.host().loadSource(R"(
    (game policy :title "Policy" :size [32 32] :pause :game :initial 0 :update step :view view)
    (defn step [dt n] (+ n (if (pressed? :suspend) 1 0)))
    (defn view [n] empty))");
  const auto mobile = [&](Uint8 event) { platform::mobileWindowEvent(sdl, shell, event); };
  mobile(SDL_WINDOWEVENT_FOCUS_LOST);
  mobile(SDL_WINDOWEVENT_HIDDEN);
  platform::setLifecyclePaused(sdl, shell, true);
  mobile(SDL_WINDOWEVENT_FOCUS_GAINED);
  platform::setLifecyclePaused(sdl, shell, false);
  if (!shell.paused() || !sdl.lifecycle.backgrounded || transitions != std::vector<int>{1, 0, 1})
    throw std::runtime_error("hidden mobile window must stay suspended after foreground");
  mobile(SDL_WINDOWEVENT_SHOWN);
  mobile(SDL_WINDOWEVENT_SHOWN);
  for (int i = 0; i < 3; ++i) {
    platform::deliverPendingSuspend(sdl, shell);
    shell.tick(game::GameHost::fixedDt);
  }
  if (shell.paused() || shell.host().state().number != 1 || transitions != std::vector<int>{1, 0, 1, 0})
    throw std::runtime_error("one game suspend and one native resume after all blockers clear");
}

static void testWindowFocus() {
  runtime::RuntimeShell shell(std::filesystem::path(GLYPH_SOURCE_DIR) / "examples/window-focus/game.glyph");
  platform::SDLState sdl;
  bool running = true;
  auto& vm = shell.host().vm();
  const auto check = [](bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
  };
  const auto send = [&](Uint32 type, int code = 0, Uint32 time = 0) {
    SDL_Event e{};
    e.type = type;
    e.common.timestamp = time;
    if (type == SDL_WINDOWEVENT) e.window.event = code;
    else if (type == SDL_KEYDOWN || type == SDL_KEYUP) e.key.keysym.sym = code;
    else if (type == SDL_CONTROLLERBUTTONDOWN) { e.cbutton.which = 42; e.cbutton.button = code; }
    platform::consumeEvent(sdl, shell, e, running);
  };
  const auto blur = [&] { send(SDL_WINDOWEVENT, SDL_WINDOWEVENT_FOCUS_LOST); };
  const auto focus = [&] { send(SDL_WINDOWEVENT, SDL_WINDOWEVENT_FOCUS_GAINED, 500); };
  const auto tick = [&] { shell.tick(game::GameHost::fixedDt); };
  const auto field = [&](const char* name) { return shell.host().state().map()->at(vm.interner().intern(name)).number; };
  const auto press = [&](int key) {
    send(SDL_KEYDOWN, key);
    send(SDL_KEYUP, key);
    tick();
    tick();
  };

  blur();
  tick();
  check(shell.paused() && field(":time") == 0, "blur before first update suspends by default");
  focus();
  press(SDLK_RETURN);
  press(SDLK_x);
  send(SDL_KEYDOWN, SDLK_SPACE);
  send(SDL_KEYDOWN, SDLK_LEFT);
  blur();
  check(!shell.paused() && sdl.output.focusMuted && sdl.input.keys.empty() &&
        shell.input().axis(vm.interner().intern(":move-x")) == 0, "opt-in clears held controls");
  send(SDL_KEYDOWN, SDLK_ESCAPE);
  sdl.input.controllerId = 42;
  send(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_A);
  send(SDL_FINGERDOWN);
  send(SDL_MOUSEBUTTONDOWN);
  const auto start = field(":time");
  const auto asleep = [&] { return shell.host().state().map()->at(vm.interner().intern(":sleeping")).boolean; };
  const auto focusedTime = field(":focused-time");
  int frames = 0;
  for (int i = 0; i < 120; ++i) {
    tick();
    if (platform::presentationDue(sdl, 10.0 + i / 60.0)) ++frames;
  }
  check(frames == 60 && std::abs(field(":time") - start - 2) < 1e-6,
        "30 fps presentation preserves two seconds of fixed updates");
  check(asleep() && field(":focused-time") == focusedTime, "focused counter freezes during blur");
  check(field(":actions") == 0 && shell.host().audio().commands().size() == 2,
        "background actions ignored while tone clock advances");
#if GLYPH_HAS_SDL_MIXER
  Uint8 samples[] = {42, 17};
  platform::filterOutput(&sdl.output, samples, sizeof(samples));
  check(!samples[0] && !samples[1], "post-mix output silenced");
#endif
  focus();
#if GLYPH_HAS_SDL_MIXER
  samples[0] = 42;
  platform::filterOutput(&sdl.output, samples, sizeof(samples));
  check(samples[0] == 42, "original mix passes through on focus");
#endif
  send(SDL_MOUSEMOTION, 0, 501);
  tick();
  check(asleep() && !shell.input().activationClick() && field(":focused-time") > focusedTime,
        "keyboard refocus and pointer movement resume the counter without waking");
  blur();
  tick();
  focus();
  send(SDL_MOUSEBUTTONDOWN, 0, 501);
  shell.beginFrame();
  shell.tick(0);
  shell.endFrame();
  tick();
  check(!asleep() && vm.evalSource("(window/activation-click?)").boolean &&
        !shell.input().pointerPressed(), "activation survives a render-only frame and wakes once");
  send(SDL_MOUSEBUTTONUP, 0, 650);
  tick();
  check(!shell.input().activationClick() && !shell.input().pointerReleased(), "no second activation on release");
  check(!sdl.output.focusMuted && !sdl.lifecycle.presentationFps && field(":actions") == 0, "activation click consumed");
  send(SDL_MOUSEBUTTONDOWN, 0, 700);
  send(SDL_MOUSEBUTTONUP, 0, 710);
  tick();
  check(field(":actions") == 1, "next click counts once");

  blur();
  tick();
  focus();
  send(SDL_MOUSEBUTTONUP, 0, 550);
  tick();
  check(!asleep() && shell.input().activationClick() && field(":actions") == 1,
        "release-only activation is consumed");
  // AppKit reports the cause during native dispatch, before SDL polling.
  // Exercise several queued gains, including one with no corresponding SDL press.
  sdl.lifecycle.nativeFocusClicks.emplace(std::initializer_list<bool>{false, true});
  blur();
  tick();
  focus();
  send(SDL_MOUSEMOTION, 0, 500);
  send(SDL_MOUSEBUTTONDOWN, 0, 500);
  tick();
  check(asleep() && !shell.input().activationClick() && field(":actions") == 2,
        "an immediate click after keyboard focus is gameplay input");
  send(SDL_MOUSEBUTTONUP, 0, 501);
  tick();
  blur();
  tick();
  focus();
  tick();
  check(!asleep() && shell.input().activationClick() && !shell.input().pointerHeld(),
        "native activation wakes on press without waiting for release");
  for (int i = 0; i < 30; ++i) {
    tick();
    check(!shell.input().activationClick() && field(":actions") == 2,
          "held activation neither repeats nor becomes gameplay input");
  }
  send(SDL_MOUSEBUTTONUP, 0, 1000);
  tick();
  check(!shell.input().pointerReleased() && !shell.input().activationClick(),
        "a late unmatched release stays consumed");
  send(SDL_MOUSEBUTTONDOWN, 0, 1001);
  tick();
  check(field(":actions") == 3, "the next press after held activation is playable");
  send(SDL_MOUSEBUTTONUP, 0, 1002);
  tick();
  sdl.lifecycle.nativeFocusClicks.reset();

  press(SDLK_ESCAPE);
  blur();
  focus();
  check(shell.paused(), "manual pause survives focus changes");
  press(SDLK_RETURN);
  for (auto [off, on] : {std::pair{SDL_WINDOWEVENT_MINIMIZED, SDL_WINDOWEVENT_RESTORED},
                         std::pair{SDL_WINDOWEVENT_HIDDEN, SDL_WINDOWEVENT_SHOWN}}) {
    blur();
    send(SDL_WINDOWEVENT, off);
    focus();
    check(sdl.lifecycle.backgrounded && shell.paused(), "focus cannot clear an invisible window");
    send(SDL_WINDOWEVENT, on);
    check(!sdl.lifecycle.backgrounded && shell.paused(), "restore still needs deliberate resume");
    press(SDLK_RETURN);
  }
  blur();
  send(SDL_APP_WILLENTERBACKGROUND);
  focus();
  send(SDL_WINDOWEVENT, SDL_WINDOWEVENT_RESTORED);
  check(sdl.lifecycle.backgrounded, "OS suspension wins over window events");
  send(SDL_APP_DIDENTERFOREGROUND);
  press(SDLK_RETURN);
  blur();
  platform::requestPause(sdl, shell, true);
  focus();
  check(shell.paused(), "controller disconnect overrides continuation");
  press(SDLK_RETURN);
  platform::mobileWindowEvent(sdl, shell, SDL_WINDOWEVENT_FOCUS_LOST);
  check(shell.paused() && sdl.lifecycle.backgrounded, "mobile ignores desktop opt-in");
  platform::mobileWindowEvent(sdl, shell, SDL_WINDOWEVENT_FOCUS_GAINED);
  press(SDLK_RETURN);
  platform::setLifecyclePaused(sdl, shell, true);
  check(shell.paused() && sdl.lifecycle.backgrounded, "browser visibility overrides desktop opt-in");
  platform::setLifecyclePaused(sdl, shell, false);
  press(SDLK_RETURN);
  press(SDLK_x);
  blur();
  check(sdl.lifecycle.backgrounded && !sdl.output.focusMuted, "late blur uses updated suspend policy");
  focus();
  press(SDLK_RETURN);
  shell.host().loadSource(R"(
    (game policy :title "Policy" :size [480 360] :pause :game :initial initial :update step :view view)
    (def initial 0)
    (defn step [dt n]
      (do (window/unfocused :continue :mute true :fps 30)
          (+ n (if (pressed? :suspend) 1 0))))
    (defn view [n] (clear "#000")))");

  for (int cycle = 1; cycle <= 2; ++cycle) {
    tick();
    blur();
    check(!shell.paused() && sdl.lifecycle.presentationFps == 30, "game pause allows visible blur");
    send(SDL_APP_WILLENTERBACKGROUND);
    send(SDL_APP_DIDENTERBACKGROUND);
    check(shell.paused(), "OS stops game-owned updates");
    send(SDL_APP_DIDENTERFOREGROUND);
    platform::deliverPendingSuspend(sdl, shell);
    tick();
    tick();
    check(shell.host().state().number == cycle && !shell.input().windowFocused(),
          "each suspension reaches the game once without claiming focus");
    focus();
  }
  script::VM standalone;
  check(standalone.evalSource("(and (window/focused?) (not (window/activation-click?)))").boolean,
        "hosts without window input default to focused with no click");
}

static void testSceneLighting(platform::SDLState& sdl) {
  runtime::RuntimeShell shell(std::filesystem::path(GLYPH_SOURCE_DIR) / "examples/seasonal-light/game.glyph");
  auto& vm = shell.host().vm();
  const auto demo = shell.renderView();
  if (demo.size() != 8 || demo.back().filter != render::ColorFilter{})
    throw std::runtime_error("seasonal lighting must leave the menu outside its scope");

  const auto sample = vm.evalSource("(color/sample :daylight 48.9 -10)");
  if (sample.text != "#eae0fe") throw std::runtime_error("map coordinates round down and clamp");
  const auto image = vm.interner().intern(":pine");
  sdl.resources.textures[image] = platform::textureFromPixels(sdl.renderer, {0xffffffff, 0x00ffffff}, 2, 1);
  const auto tree = vm.evalSource(R"(
    (group
      (clear "#000")
      (color-filter :tint (color/sample :daylight 0 0)
        (camera (sprite :image :pine :x 0 :y 0))
        (sprite :image :pine :x 2 :y 0))
      (color-filter :brightness -0.5 (sprite :image :pine :x 4 :y 0))
      (color-filter :contrast 0 (color-filter :hue 180 (rect :x 6 :y 0 :w 1 :h 1 :color "#f00")))
      (color-filter :hue 180 (rect :x 7 :y 0 :w 1 :h 1 :color "#f00"))
      (sprite :image :pine :x 8 :y 0)
      (color-filter :brightness 0.25 (rect :x 9 :y 0 :w 1 :h 1 :color "#000"))
      (color-filter :contrast 2 (rect :x 10 :y 0 :w 1 :h 1 :color "#aaa"))))");
  render::RenderCompiler compiler(vm.interner(), &shell.host().assets());
  platform::renderCommands(sdl, vm.interner(), compiler.compile(tree));
  SDL_Rect area{0, 0, 11, 1};
  std::array<Uint32, 11> pixels{};
  if (SDL_RenderReadPixels(sdl.renderer, &area, SDL_PIXELFORMAT_ARGB8888, pixels.data(), sizeof(pixels)) < 0)
    throw std::runtime_error(SDL_GetError());
  const std::array<Uint32, 11> expected{0x303f6e, 0, 0x303f6e, 0, 0x808080, 0, 0x808080,
                                       0x006d6d, 0xffffff, 0x404040, 0xd5d5d5};
  for (std::size_t i = 0; i < pixels.size(); ++i)
    if ((pixels[i] & 0xffffff) != expected[i])
      throw std::runtime_error("wrong filtered pixel at " + std::to_string(i));
  const auto fixed = vm.evalSource(R"((def staticGroup (group (clear "#000")
      (transform :x 2 :y 0 (color-filter :brightness -0.5
        (rect :x 2 :y 0 :w 1 :h 1 :color "#fff"))))))");
  render::FrameCommands frames;
  auto read = [&](const auto& commands) {
    std::array<Uint32, 11> pixels{};
    platform::renderCommands(sdl, vm.interner(), commands);
    if (SDL_RenderReadPixels(sdl.renderer, &area, SDL_PIXELFORMAT_ARGB8888, pixels.data(), sizeof(pixels)))
      throw std::runtime_error(SDL_GetError());
    return pixels;
  };
  auto reference = read(compiler.compile(fixed));
  compiler.compileFrame(fixed, frames, vm.globals());
  sdl.resources.resetTargets();
  if (!compiler.compileFrame(fixed, frames, vm.globals()) || read(frames.current()) != reference ||
      (reference[4] & 0xffffff) != 0x808080)
    throw std::runtime_error("cached transformed filter after target reset");
  const auto lights = compiler.compile(vm.evalSource(R"(
    (group
      (lighting :ambient "#333"
        (clear "#fff")
        (camera :x 20 (point-light :x 60 :y 30 :radius 24 :color "#f80")))
      (glow :x 110 :y 30 :radius 12 :color "#00f")
      (rect :x 150 :y 30 :w 2 :h 2 :color "#fff")))"));
  auto pixel = [&](int x) {
    SDL_Rect location{x, 30, 1, 1};
    Uint32 value{};
    if (SDL_RenderReadPixels(sdl.renderer, &location, SDL_PIXELFORMAT_ARGB8888, &value, 4) < 0)
      throw std::runtime_error(SDL_GetError());
    return value & 0xffffff;
  };
  auto verify = [&] {
    platform::renderCommands(sdl, vm.interner(), lights);
    if (pixel(40) <= 0x503333 || pixel(80) != 0x333333 || pixel(110) <= 0x333355 ||
        pixel(150) != 0xffffff) throw std::runtime_error("lighting scope or falloff failed");
  };
  verify();
  if (!sdl.resources.lighting.fallback) throw std::runtime_error("software renderer should use halos");
  // Exercise the same target pass on the dummy driver, including cache reuse.
  sdl.resources.lighting.fallback = false;
  verify();
  const auto* transforms = sdl.transforms.data();
  const auto* points = sdl.lightPoints.data();
  verify();
  if (!transforms || !points || transforms != sdl.transforms.data() || points != sdl.lightPoints.data())
    throw std::runtime_error("renderer scratch changed after warmup");
  if (!sdl.resources.lighting.map || sdl.resources.lighting.fallback || sdl.resources.lighting.lights.size() != 1)
    throw std::runtime_error("lightmap was not populated");
  const auto off = compiler.compile(vm.evalSource(R"(
    (lighting :ambient "#333" (clear "#fff")
      (point-light :x 40 :y 30 :radius 24 :intensity 0)))"));
  platform::renderCommands(sdl, vm.interner(), off);
  if (pixel(40) != 0x333333) throw std::runtime_error("stale light after switch-off");
  // A device reset invalidates both the original texture and the cached filter.
  SDL_Event reset{};
  reset.type = SDL_RENDER_DEVICE_RESET;
  bool running = true;
  for (int cycle = 0; cycle < 2; ++cycle) {
    platform::consumeEvent(sdl, shell, reset, running);
    const auto& sprite = sdl.resources.textures.at(image);
    if (sprite.texture || sprite.filtered || sprite.pixels.empty())
      throw std::runtime_error("device reset must discard uploads and retain sprite pixels");
    platform::renderCommands(sdl, vm.interner(), compiler.compile(tree));
    std::array<Uint32, 11> restored{};
    if (!sprite.texture || !sprite.filtered ||
        SDL_RenderReadPixels(sdl.renderer, &area, SDL_PIXELFORMAT_ARGB8888, restored.data(), sizeof(restored)) ||
        restored != pixels)
      throw std::runtime_error("device reset changed filtered sprite pixels");
  }
  platform::clearLoadedAssets(sdl);
}

// SDL_RenderSetLogicalSize adjusts normalized SDL_TouchFingerEvent coordinates
// before they reach the app. A non-square viewport must preserve that mapping.
static void testLetterboxedFinger(platform::SDLState& sdl, runtime::RuntimeShell& shell) {
  sdl.lifecycle.userPaused = false;
  platform::updatePause(sdl, shell);
  SDL_SetWindowSize(sdl.window, 844, 390);
  SDL_RenderSetLogicalSize(sdl.renderer, 320, 180);
  bool running = true;
  SDL_Event touch{};
  touch.tfinger.fingerId = 19;
  touch.type = SDL_FINGERDOWN;
  touch.tfinger.x = 56.0f / 320;
  touch.tfinger.y = 45.0f / 180;
  platform::consumeEvent(sdl, shell, touch, running);
  auto expect = [&](float x, float y) {
    const auto position = shell.input().pointerPosition();
    if (std::abs(position.x - x) > 0.01f || std::abs(position.y - y) > 0.01f)
      throw std::runtime_error("finger mapped outside its visible logical target");
  };
  expect(56, 45);
  touch.type = SDL_FINGERMOTION;
  touch.tfinger.x = 240.0f / 320;
  platform::consumeEvent(sdl, shell, touch, running);
  expect(240, 45);
  touch.type = SDL_FINGERUP;
  touch.tfinger.x = 264.0f / 320;
  platform::consumeEvent(sdl, shell, touch, running);
  expect(264, 45);
  SDL_SetWindowSize(sdl.window, 480, 360);
  SDL_RenderSetLogicalSize(sdl.renderer, 480, 360);
}

static void testQueuedSwipes(platform::SDLState& sdl, runtime::RuntimeShell& shell, bool touch) {
  shell.host().loadSource(R"(
    (game trace :title "Trace" :size [640 360] :touch-bounds :cancel
      :initial 0 :update update :view view)
    (defn update [dt count] (if (swipe? :left) (+ count 1) count))
    (defn view [count] empty))");
  platform::clearControls(sdl, shell);
  sdl.lifecycle.userPaused = false;
  shell.resume();
  SDL_RenderSetLogicalSize(sdl.renderer, 640, 360);
  bool running = true;
  auto edge = [&](bool down, int x, int y = 180) {
    SDL_Event e{};
    if (touch) {
      e.type = down ? SDL_FINGERDOWN : SDL_FINGERUP;
      e.tfinger.fingerId = 5;
      e.tfinger.x = x / 640.0f;
      e.tfinger.y = y / 360.0f;
    } else {
      e.common.timestamp = 500; // Past the focus activation guard.
      e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
      e.button.x = x;
      e.button.y = y;
    }
    platform::consumeEvent(sdl, shell, e, running);
  };
  using D = input::SwipeDirection;
  auto& input = shell.input();
  auto expect = [&](bool down, int x, D direction = D::None, int y = 180, int ticks = 1) {
    shell.tick(ticks * game::GameHost::fixedDt);
    auto pos = input.pointerPosition();
    if (input.pointerPressed() != down || input.pointerHeld() != down ||
        input.pointerReleased() == down || !input.swipe(direction) ||
        std::abs(pos.x - x) > .001f || std::abs(pos.y - y) > .001f)
      throw std::runtime_error(touch ? "wrong touch edge or swipe" : "wrong mouse edge or swipe");
  };
  shell.beginFrame();
  for (int x : {300, 170, 300, 430, 170}) {
    edge(true, 300);
    edge(false, x);
  }
  shell.tick(0);
  shell.endFrame();
  shell.beginFrame();
  expect(true, 300);
  expect(false, 300);
  expect(true, 300);
  expect(false, 170, D::Left);
  expect(true, 300);
  expect(false, 300);
  expect(false, 430, D::Right, 180, 2);
  expect(false, 170, D::Left, 180, 2);
  shell.tick(2 * game::GameHost::fixedDt);
  if (input.pointerReleased() || !input.swipe(D::None) || shell.host().state().number != 2)
    throw std::runtime_error("swipe count across catch-up ticks");
  shell.endFrame();

  // Replay an older press while the next physical contact is still held.
  edge(true, 100);
  edge(false, 100);
  edge(true, 300);
  expect(true, 100);
  edge(false, 170);
  expect(false, 100);
  expect(true, 300);
  expect(false, 170, D::Left);

  // Strict threshold and vertical tie-break remain unchanged.
  edge(true, 300);
  edge(false, 332);
  edge(true, 300);
  edge(false, 255, 135);
  expect(true, 300);
  expect(false, 332);
  expect(true, 300);
  expect(false, 255, D::Up, 135);

  edge(true, 300);
  edge(false, 170);
  SDL_Event focus{};
  focus.type = SDL_WINDOWEVENT;
  for (auto event : {SDL_WINDOWEVENT_FOCUS_LOST, SDL_WINDOWEVENT_FOCUS_GAINED}) {
    focus.window.event = event;
    platform::consumeEvent(sdl, shell, focus, running, true);
  }
  edge(true, 300);
  edge(false, 300);
  expect(true, 300);
  expect(false, 300);
  SDL_RenderSetLogicalSize(sdl.renderer, 480, 360);
}

static void testTouchCancellation(platform::SDLState& sdl, runtime::RuntimeShell& shell) {
  shell.host().loadSource(R"(
    (game touch :title "Touch" :size [480 360] :touch-bounds :cancel
      :initial false :update update :view view)
    (defn update [dt state] state)
    (defn view [state] empty))");
  platform::clearControls(sdl, shell);
  auto& input = shell.input();
  const auto tap = shell.host().vm().interner().intern(":tap");
  bool running = true;
  auto send = [&](Uint32 type, float x, float y, SDL_FingerID id = 5) {
    SDL_Event e{};
    e.type = type;
    e.tfinger.fingerId = id;
    e.tfinger.x = x;
    e.tfinger.y = y;
    platform::consumeEvent(sdl, shell, e, running);
  };
  send(SDL_FINGERDOWN, 0, .5f);
  send(SDL_FINGERUP, .5f, .5f);
  send(SDL_FINGERDOWN, .5f, .5f);
  send(SDL_FINGERMOTION, 1, .5f);
  send(SDL_FINGERUP, .8f, .5f);
  input.beginTick();
  if (input.pointerPressed() || input.pointerReleased() || input.pressed(tap) || input.held(tap))
    throw std::runtime_error("cancelled burst leaked a tap");
  send(SDL_FINGERDOWN, .4f, .4f);
  input.beginTick();
  send(SDL_FINGERMOTION, .5f, 0, 6);
  if (!input.pointerHeld()) throw std::runtime_error("unrelated finger cancelled drag");
  send(SDL_FINGERUP, .5f, 1);
  input.beginTick();
  if (input.pointerReleased() || input.pointerHeld() || input.released(tap) || sdl.input.activeFinger)
    throw std::runtime_error("outside release committed contact");
  send(SDL_FINGERDOWN, .4f, .4f);
  send(SDL_FINGERUP, .4f, .4f);
  send(SDL_FINGERDOWN, .4f, .4f);
  send(SDL_FINGERMOTION, -.1f, .4f);
  input.beginTick();
  if (!input.pointerPressed() || !input.pressed(tap)) throw std::runtime_error("prior tap lost");
  input.beginTick();
  if (!input.pointerReleased() || !input.released(tap)) throw std::runtime_error("prior release lost");
}

// Independent RGB reference for cold, warm and final benchmark views.
static void testGroupPixels() {
  const auto root = std::filesystem::path(GLYPH_SOURCE_DIR) / "tests/benchmarks";
  for (std::string name : {"dots", "dense", "changing", "retained"}) {
    const bool dots = name == "dots";
    const int w = dots ? 360 : 320, h = dots ? 640 : 180;
    runtime::RuntimeShell shell(root / (dots ? "dots/game.glyph" : "scenarios/" + name + ".glyph"));
    render::FrameCommands frames;
    platform::SDLState sdl;
    auto* surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) throw std::runtime_error(SDL_GetError());
    sdl.renderer = SDL_CreateSoftwareRenderer(surface);
    if (!sdl.renderer) throw std::runtime_error(SDL_GetError());
    std::vector<Uint32> pixels(w * h);
    int tick = 0;
    for (int frame : {1, 2, 120, 1320}) {
      while (tick < frame + int(dots)) {
        shell.beginFrame();
        shell.tick(game::GameHost::fixedDt);
        shell.endFrame();
        ++tick;
      }
      shell.host().renderFrame(frames);
      platform::renderCommands(sdl, shell.host().vm().interner(), frames.current());
      if (SDL_RenderReadPixels(sdl.renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, pixels.data(), w * 4))
        throw std::runtime_error(SDL_GetError());
      std::vector<Uint32> expected(w * h, 0xff101018);
      for (int i = 0; i < (dots ? 180 : 512); ++i) {
        if (dots && i % 3 == 2) continue;
        int x = dots ? (i + tick) % 360 : (i * 13 + (name == "changing" ? tick % 120 : 0)) % 316;
        int y = dots ? x * 13 % 630 : i * 7 % 176;
        int size = dots ? 8 : 4;
        for (int row = y; row < y + size; ++row)
          for (int col = x; col < x + size && col < w; ++col)
            expected[row * w + col] = 0xff57e8ba;
      }
      if (pixels != expected) throw std::runtime_error(name + " wrong pixels at frame " + std::to_string(frame));
    }
    SDL_DestroyRenderer(sdl.renderer);
    SDL_FreeSurface(surface);
  }
}

static void testFractionalLetterbox(int width, int height) {
  SDL_Surface* image = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_ARGB8888);
  if (!image) throw std::runtime_error(SDL_GetError());
  platform::SDLState sdl;
  sdl.renderer = SDL_CreateSoftwareRenderer(image);
  if (!sdl.renderer) throw std::runtime_error(SDL_GetError());

  // A stale backing surface must not leak its previous contents into the bars.
  SDL_SetRenderDrawColor(sdl.renderer, 255, 0, 255, 255);
  SDL_RenderClear(sdl.renderer);
  SDL_RenderSetLogicalSize(sdl.renderer, 320, 180);
  float beforeX, beforeY;
  SDL_RenderGetScale(sdl.renderer, &beforeX, &beforeY);
  render::DrawCommand board{};
  board.type = render::DrawCommandType::Rect;
  board.w = 320;
  board.h = 180;
  board.color = "#ffffff";
  platform::renderCommands(sdl, StringInterner{}, {board});
  int logicalW, logicalH;
  SDL_RenderGetLogicalSize(sdl.renderer, &logicalW, &logicalH);
  if (logicalW != 320 || logicalH != 180) throw std::runtime_error("draw changed input units");
  sdl.presentation.clearColor = {48, 71, 60, 255};
  platform::finishLetterbox(sdl);
  SDL_RenderPresent(sdl.renderer);

  float scaleX, scaleY;
  SDL_RenderGetScale(sdl.renderer, &scaleX, &scaleY);
  if (scaleX != beforeX || scaleY != beforeY)
    throw std::runtime_error("painting letterbox changed scene scale");
  const int w = std::min(width, height * 320 / 180);
  const int h = std::min(height, width * 180 / 320);
  SDL_Rect viewport{(width - w) / 2, (height - h) / 2, w, h};
  const Uint32 matte = SDL_MapRGBA(image->format, 48, 71, 60, 255);
  const Uint32 white = SDL_MapRGBA(image->format, 255, 255, 255, 255);
  const auto* pixels = static_cast<Uint32*>(image->pixels);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      SDL_Point point{x, y};
      if (SDL_PointInRect(&point, &viewport) && pixels[y * image->pitch / 4 + x] != white)
        throw std::runtime_error("missing scene pixel at " + std::to_string(x) + "," + std::to_string(y));
      if (!SDL_PointInRect(&point, &viewport) && pixels[y * image->pitch / 4 + x] != matte)
        throw std::runtime_error("letterbox retained pixels outside the scene");
    }
  }
  if (pixels[(height / 2) * image->pitch / 4 + width / 2] != white)
    throw std::runtime_error("letterbox painting covered the game");
  SDL_DestroyRenderer(sdl.renderer);
  SDL_FreeSurface(image);
}

// Run directly with --lighting metal on macOS, or --lighting software.
static void testPixelLighting(const std::string& driver) {
  SDL_SetMainReady();
  if (driver == "software") SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
  SDL_SetHint(SDL_HINT_RENDER_DRIVER, driver.c_str());
  if (SDL_Init(SDL_INIT_VIDEO) != 0) throw std::runtime_error(SDL_GetError());
  script::VM vm;
  render::RenderCompiler compiler(vm.interner());
  std::map<int, std::vector<Uint32>> reference;
  for (int scale : {1, 2, 4}) {
    platform::SDLState sdl;
    const int w = 320 * scale, h = 180 * scale;
    sdl.window = SDL_CreateWindow("Pixel lighting", 0, 0, w, h, SDL_WINDOW_HIDDEN);
    sdl.renderer = SDL_CreateRenderer(sdl.window, -1, driver == "metal" ? SDL_RENDERER_ACCELERATED : SDL_RENDERER_SOFTWARE);
    SDL_RendererInfo info{};
    if (!sdl.renderer || SDL_GetRendererInfo(sdl.renderer, &info) || driver != info.name)
      throw std::runtime_error("requested renderer unavailable");
    SDL_RenderSetLogicalSize(sdl.renderer, 320, 180);
    for (bool aligned : {false, true}) {
      for (int pan : {0, 7}) {
        const auto tree = vm.evalSource(std::string("(group (lighting :ambient \"#505050\" ") +
          (aligned ? ":pixel-aligned true " : "") + "(clear \"#aaaaaa\") (camera :x " +
          std::to_string(pan) + " (point-light :x 100 :y 80 :radius 37 :color \"#ff8050\" :intensity 0.8)))" +
          " (rect :x 1 :y 1 :w 1 :h 1 :color \"#fff\"))");
        const auto commands = compiler.compile(tree);
        platform::renderCommands(sdl, vm.interner(), commands);
        platform::renderCommands(sdl, vm.interner(), commands);
        std::vector<Uint32> pixels(w * h);
        if (SDL_RenderReadPixels(sdl.renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, pixels.data(), w * 4))
          throw std::runtime_error(SDL_GetError());
        if (aligned && scale == 1) reference[pan] = pixels;
        int mixed = 0;
        for (int y = 0; y < h; y += scale) for (int x = 0; x < w; x += scale) {
          bool uniform = true;
          for (int dy = 0; dy < scale; ++dy) for (int dx = 0; dx < scale; ++dx)
            uniform &= pixels[(y + dy) * w + x + dx] == pixels[y * w + x];
          mixed += !uniform;
          if (aligned && pixels[y*w+x] != reference.at(pan)[(y/scale)*320+x/scale])
            throw std::runtime_error("scaled lighting differs from 1x");
        }
        std::cout << driver << " " << scale << "x aligned=" << aligned << " pan=" << pan
                  << " mixed=" << mixed << '\n';
        if ((aligned && mixed) || (!aligned && scale > 1 && !mixed) ||
            (pixels[scale * w + scale] & 0xffffff) != 0xffffff ||
            pixels[80 * scale * w + (100 - pan) * scale] == pixels.back() ||
            (sdl.resources.lighting.fallback != (driver == "software")))
          throw std::runtime_error("incorrect lighting pixels or backend");
      }
    }
    sdl.resources.release();
    SDL_DestroyRenderer(sdl.renderer);
    SDL_DestroyWindow(sdl.window);
  }
  SDL_Quit();
}

static void testSimulationClock(SDL_Window* window, SDL_Renderer* renderer) {
  runtime::RuntimeShell shell(std::filesystem::path(GLYPH_SOURCE_DIR) / "examples/window-focus/game.glyph");
  shell.host().loadSource(R"(
    (game counter :title "Clock" :size [32 32] :initial 0 :update step :view view)
    (defn step [dt n] (+ n 1))
    (defn view [n] empty))");
  platform::SDLState sdl;
  sdl.window = window;
  sdl.renderer = renderer;
  profile::ImageStore images({}, ":counter");
  const auto frame = [&](double elapsed) {
    shell.beginFrame();
    platform::advanceSimulation(sdl, shell, images, {}, elapsed);
    shell.endFrame();
  };
  frame(0);
  platform::setLifecyclePaused(sdl, shell, true);
  frame(1);
  if (shell.host().state().number != 0) throw std::runtime_error("suspended frame advanced");
  platform::setLifecyclePaused(sdl, shell, false);
  platform::requestPause(sdl, shell);
  frame(1);
  if (shell.host().state().number != 15) throw std::runtime_error("catch-up must cap at 250 ms");

  shell.host().loadSource(R"(
    (game counter :title "Clock" :size [32 32] :pause :game :initial 0 :update step :view view)
    (defn step [dt n]
      (+ n (if (pressed? :suspend) 1 0) (if (held? :confirm) 100 0)))
    (defn view [n] empty))");
  bool running = true;
  SDL_Event key{};
  key.type = SDL_KEYDOWN;
  key.key.keysym.sym = SDLK_RETURN;
  platform::consumeEvent(sdl, shell, key, running);
  platform::setLifecyclePaused(sdl, shell, true);
  frame(1);
  platform::setLifecyclePaused(sdl, shell, false);
  frame(0);
  if (shell.host().state().number != 0) throw std::runtime_error("zero-time resume advanced");
  frame(game::GameHost::fixedDt);
  if (shell.host().state().number != 1 || !sdl.input.keys.empty())
    throw std::runtime_error("first foreground tick must receive suspend without stale controls");
  frame(2 * game::GameHost::fixedDt);
  if (shell.host().state().number != 1) throw std::runtime_error("repeated suspend during catch-up");
}

static void testReloadShortcut(SDL_Window* window, SDL_Renderer* renderer) {
  namespace fs = std::filesystem;
  const auto check = [](bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
  };
  const auto root = fs::temp_directory_path() /
      ("glyph-sdl-reload-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  check(fs::create_directory(root), "create reload fixture");
  const auto file = root / "game.glyph";
  const auto source = R"(
    (game counter :title "Counter" :size [160 120] :assets {:dot "dot.ppm"}
      :initial 0 :update advance :view draw :migrate migrate)
    (defn advance [dt s] (+ s 1))
    (defn draw [s] empty)
    (defn migrate [old initial] (+ old 10))
  )";
  std::ofstream(file) << source;
  std::ofstream(root / "dot.ppm") << "P3\n1 1\n255\n255 0 0\n";
  runtime::RuntimeShell shell(file);
  platform::SDLState sdl;
  sdl.window = window;
  sdl.renderer = renderer;
  bool running = true;
  auto send = [&](SDL_Keycode key, bool repeat = false, Uint32 type = SDL_KEYDOWN) {
    SDL_Event event{};
    event.type = type;
    event.key.keysym.sym = key;
    event.key.repeat = repeat;
    platform::consumeEvent(sdl, shell, event, running);
    platform::pollReload(sdl, shell, 0);
  };
  auto state = [&] { return shell.host().state().number; };

  shell.tick(game::GameHost::fixedDt);
  send(SDLK_F5);
  check(state() == 1, "F5 disabled without live reload");
  sdl.reload = platform::LiveReload{" [dev]"};
  send(SDLK_F5, true);
  send(SDLK_F5, false, SDL_KEYUP);
  check(state() == 1, "ignore repeats and releases");
  send(SDLK_a);
  std::vector<Uint32> feedback;
  sdl.feedback.device = [&](SDL_GameController*, float, Uint32 ms) { feedback.push_back(ms); };
  shell.host().vm().evalSource("(haptic/play :light)");
  platform::processHaptics(sdl, shell);
  send(SDLK_F5);
  check(state() == 0 && shell.statusError().empty(), "F5 resets unchanged source without migration");
  check(feedback == std::vector<Uint32>{25, 0}, "reset stops device feedback");
  check(sdl.input.keys.empty() && sdl.feedback.target == platform::HapticTarget::None, "clear stale input and feedback");
  int w, h;
  SDL_RenderGetLogicalSize(renderer, &w, &h);
  check(w == 160 && h == 120 && std::string(SDL_GetWindowTitle(window)) == "Counter [dev]",
        "reset updates logical size and window title");
  check(sdl.resources.textures.size() == 1 && sdl.resources.textures.begin()->second.w == 1, "reset loads sprite");

  shell.tick(game::GameHost::fixedDt);
  send(SDLK_ESCAPE);
  check(shell.paused() && state() == 1, "pause before reset");
  std::ofstream(file) << "(game broken";
  send(SDLK_F5);
  check(!shell.statusError().empty() && state() == 1 && sdl.resources.textures.size() == 1,
        "rejected reset preserves state and assets");
  const auto brokenTime = fs::last_write_time(file);
  std::ofstream(file) << source;
  fs::last_write_time(file, brokenTime + std::chrono::seconds(2));
  platform::pollReload(sdl, shell, 0.25);
  check(shell.statusError().empty() && state() == 11, "file watcher recovers in preserve mode");
  send(SDLK_F5);
  shell.tick(game::GameHost::fixedDt);
  check(shell.paused() && sdl.lifecycle.userPaused && state() == 0, "F5 resets without unpausing");

  send(SDLK_ESCAPE);
  shell.host().vm().evalSource("(haptic/play :heavy)");
  platform::processHaptics(sdl, shell);
  // A reloaded VM may reuse the token and button coordinates. It must not
  // inherit the press that belonged to the previous VM.
  auto& png = shell.host().vm().capture->png;
  const auto token = png.prepare({1, 1, {10, 20, 30, 255}}, 1);
  png.step();
  png.routes = media::Share;
  check(png.arm(token, {media::Share, 0, 0, 16, 16}), "arm before reload");
  platform::publishPNG(sdl, shell);
  SDL_Event press{};
  press.type = SDL_MOUSEBUTTONDOWN;
  press.button.button = SDL_BUTTON_LEFT;
  platform::consumeEvent(sdl, shell, press, running);
  check(sdl.png.pressed.has_value(), "press before reload");
  fs::last_write_time(file, brokenTime + std::chrono::seconds(4));
  platform::pollReload(sdl, shell, 0.25);
  check(!sdl.png.pressed && !sdl.png.handoff, "preserving reload cancels unfinished export gesture");
  check(state() == 10 && feedback == std::vector<Uint32>{25, 0, 100, 0},
        "preserving live reload must also stop the outgoing pulse");
  platform::clearLoadedAssets(sdl);
  fs::remove_all(root);
}

#include "Inventory.h"
#include "Cadence.h"
#include "CadenceBench.h"
#include "Residency.h"
#include "PrivateImages.h"
#include "ImagePreviews.h"
#include "GridLines.h"
#include "SoftwareFrame.h"
#include "SimulationParity.h"
#include "TextCache.h"

int main(int argc, char** argv){try {
 if (argc == 2 && std::string(argv[1]) == "--benchmark-idle-wait") { benchmarkIdleWait(); return 0; }
 if (argc == 4 && std::string(argv[1]) == "--benchmark-cadence") { benchmarkCadence(argv[2], argv[3]); return 0; }
 if (argc == 2 && std::string(argv[1]) == "--cadence") { testCadence(); testWindowFps(); testCappedPixelsAndSound(); testCadenceWake(); testQueuedWake(); return 0; }
 if (argc == 2 && std::string(argv[1]) == "--residency") { testResidency(); return 0; }
 if (argc == 5 && std::string(argv[1]) == "--grid") { testGridPixels(argv[2], argv[3], argv[4]); return 0; }
 testInventory();
 testConsoleCapture();
 if (argc == 3 && std::string(argv[1]) == "--parity") { testSimulationParity(argv[2]); return 0; }
 if (argc == 3 && std::string(argv[1]) == "--frames") { testFrames(argv[2]); return 0; }
 if (argc >= 2 && std::string(argv[1]) == "--benchmark-frames") {
   benchmarkFrames(argc == 3 && std::string(argv[2]) == "logical");
   return 0;
 }
 if (argc >= 3 && std::string(argv[1]) == "--lighting") {
   testPixelLighting(argv[2]);
   return 0;
 }
#if GLYPH_HAS_SDL_TTF
 if (TTF_Init() != 0) throw std::runtime_error(TTF_GetError());
 testTextCache(argc == 2 && std::string(argv[1]) == "--benchmark-text");
 {
   platform::FontAsset asset;
   asset.path = GLYPH_SOURCE_DIR "/examples/arcade/assets/fonts/NotoSans-Regular.ttf";
   for (int size = 8; size < 60; ++size)
     if (!asset.atSize(size)) throw std::runtime_error(TTF_GetError());
   if (asset.fonts.size() != asset.capacity || asset.fonts.contains(8) || !asset.atSize(8))
     throw std::runtime_error("font cache must evict and reopen old sizes");
 }
 TTF_Quit();
#endif
 testHaptics();
 testPauseReasons();
 testWindowFocus();
 runtime::RuntimeShell shell(std::filesystem::path(GLYPH_SOURCE_DIR)/"examples/arcade/comet-courier/game.glyph");
 platform::SDLState sdl;bool running=true;
 const auto check=[](bool v,const char* why){if(!v)throw std::runtime_error(why);};
 const auto key=[&](SDL_Keycode code,bool down){SDL_Event e{};e.type=down?SDL_KEYDOWN:SDL_KEYUP;e.key.keysym.sym=code;platform::consumeEvent(sdl,shell,e,running);};
 const auto axis=[&]{return shell.input().axis(shell.host().vm().interner().intern(":move-x"));};
 key(SDLK_F3,true);key(SDLK_F3,false);
 check(sdl.profiler.has_value(),"F3 enables frame profiling");
 key(SDLK_F3,true);key(SDLK_F3,false);
 check(!sdl.profiler,"F3 disables frame profiling");
 key(SDLK_a,true);check(axis()==-1,"left key moves left");
 key(SDLK_d,true);check(axis()==0,"opposite held keys cancel");
 key(SDLK_a,false);check(axis()==1,"releasing left preserves held right");
 key(SDLK_d,false);key(SDLK_a,true);key(SDLK_LEFT,true);key(SDLK_a,false);
 check(axis()==-1,"releasing WASD alias preserves held arrow");
 key(SDLK_LEFT,false);key(SDLK_SPACE,true);
 SDL_Event mouse{};mouse.type=SDL_MOUSEBUTTONUP;mouse.button.x=100;mouse.button.y=200;platform::consumeEvent(sdl,shell,mouse,running);
 check(shell.input().held(shell.host().vm().interner().intern(":tap")),"mouse release preserves keyboard confirm");
 key(SDLK_SPACE,false);key(SDLK_ESCAPE,true);
 check(running && shell.paused(),"Escape pauses without quitting");
 key(SDLK_RETURN,true);check(!shell.paused(),"Enter resumes pause menu");
 SDL_Event focus{};focus.type=SDL_WINDOWEVENT;focus.window.event=SDL_WINDOWEVENT_FOCUS_LOST;
 key(SDLK_a,true);
 platform::consumeEvent(sdl,shell,focus,running,true);
 check(!shell.paused() && axis()==0,"unfocused preview clears held input without pausing");
 focus.window.event=SDL_WINDOWEVENT_MINIMIZED;
 platform::consumeEvent(sdl,shell,focus,running,true);
 check(shell.paused(),"minimizing a preview still pauses");
 focus.window.event=SDL_WINDOWEVENT_RESTORED;
 platform::consumeEvent(sdl,shell,focus,running,true);
 key(SDLK_RETURN,true); key(SDLK_RETURN,false);
 focus.window.event=SDL_WINDOWEVENT_FOCUS_LOST;
 platform::consumeEvent(sdl,shell,focus,running);check(shell.paused(),"losing focus pauses");
 focus.window.event=SDL_WINDOWEVENT_FOCUS_GAINED;platform::consumeEvent(sdl,shell,focus,running);
 key(SDLK_RETURN,true);check(!shell.paused(),"regaining focus permits deliberate resume");
 sdl.input.controllerId = 42;
 SDL_Event controller{};controller.caxis.which=42;controller.type=SDL_CONTROLLERAXISMOTION;controller.caxis.axis=SDL_CONTROLLER_AXIS_LEFTX;controller.caxis.value=2000;
 platform::consumeEvent(sdl,shell,controller,running);check(axis()==0,"controller dead zone prevents drift");
 controller.caxis.value=32767;platform::consumeEvent(sdl,shell,controller,running);check(axis()==1,"controller stick drives action axis");
 platform::setLifecyclePaused(sdl,shell,true);platform::setLifecyclePaused(sdl,shell,false);
 check(shell.paused(),"return from background waits for deliberate resume");
 key(SDLK_q,true);check(!running,"Quit is available in pause menu");
 // Use a real logical renderer to exercise normalized, simultaneous touch contacts.
 SDL_SetMainReady();SDL_setenv("SDL_VIDEODRIVER","dummy",1);
 check(SDL_Init(SDL_INIT_VIDEO)==0,"dummy video initializes");
 using platform::fitWindowScale;
 check(fitWindowScale(320,180,4,{0,0,1280,752})==4,"fit exact display with title bar");
 check(fitWindowScale(320,180,4,{0,0,1280,751})==3,"reserve title bar");
 check(fitWindowScale(320,180,4,{0,0,959,900})==2,"respect narrow display");
 check(fitWindowScale(320,180,4,{0,0,200,100})==1,"never shrink below logical size");
 check(fitWindowScale(320,180,4,{})==3,"fallback when display query fails");
 auto scene = shell.host().definition();
 scene.logicalSize={160,90};
 scene.windowScale=2;
 auto* scaled=platform::createSceneWindow(scene,{.resizableWindow=true});
 check(scaled!=nullptr,"scaled window initializes");
 int w=0,h=0;
 SDL_GetWindowSize(scaled,&w,&h);
 check(w==320 && h==180,"window opens at requested scale");
 SDL_GetWindowMinimumSize(scaled,&w,&h);
 check(w==160 && h==90,"window retains logical minimum");
 SDL_DestroyWindow(scaled);
 sdl.window=SDL_CreateWindow("input test",0,0,480,360,SDL_WINDOW_HIDDEN);
 sdl.renderer=SDL_CreateRenderer(sdl.window,-1,SDL_RENDERER_SOFTWARE);
 check(sdl.renderer!=nullptr,"logical renderer initializes");
 testSimulationClock(sdl.window, sdl.renderer);
 testReloadShortcut(sdl.window, sdl.renderer);
 SDL_RenderSetLogicalSize(sdl.renderer,480,360);
 testSceneLighting(sdl);
 testGroupPixels();
 testLetterboxedFinger(sdl,shell);
 testQueuedSwipes(sdl,shell,false);
 testQueuedSwipes(sdl,shell,true);
 testTouchCancellation(sdl,shell);
 testFractionalLetterbox(1344,1032);
 testFractionalLetterbox(1424,998);
 testFractionalLetterbox(844,390);
 testFractionalLetterbox(390,844);
 runtime::RuntimeShell ski(std::filesystem::path(GLYPH_SOURCE_DIR)/"examples/arcade/ski-slalom/game.glyph");
 platform::clearControls(sdl,ski);sdl.lifecycle.userPaused=false;sdl.lifecycle.backgrounded=false;
 const auto touch=[&](Uint32 type,SDL_FingerID finger,float x,float y){SDL_Event e{};e.type=type;e.tfinger.fingerId=finger;e.tfinger.x=x/480;e.tfinger.y=y/360;platform::consumeEvent(sdl,ski,e,running);};
 touch(SDL_FINGERDOWN,1,240,290);ski.tick(game::GameHost::fixedDt);
 auto phaseId=ski.host().vm().interner().intern(":phase");
 check(ski.host().state().map()->at(phaseId).id==ski.host().vm().interner().intern(":play"),"touch Start is not intercepted by steering pad");
 touch(SDL_FINGERUP,1,240,290);ski.tick(game::GameHost::fixedDt);
 touch(SDL_FINGERDOWN,2,100,240);touch(SDL_FINGERMOTION,2,150,280);
 touch(SDL_FINGERDOWN,3,400,270);ski.tick(game::GameHost::fixedDt);
 check(ski.input().axis(ski.host().vm().interner().intern(":move-x"))==1,"touch steering survives a second contact");
 check(ski.host().state().map()->at(ski.host().vm().interner().intern(":air")).number>0,"second finger jumps while steering");
 touch(SDL_FINGERUP,3,400,270);
 check(ski.input().axis(ski.host().vm().interner().intern(":move-x"))==1,"releasing jump preserves steering");
 platform::setLifecyclePaused(sdl,ski,true);
 check(ski.input().axis(ski.host().vm().interner().intern(":move-x"))==0 && !sdl.input.steeringFinger,"background cancels touch contacts");
 sdl.resources.release();
 SDL_DestroyRenderer(sdl.renderer);SDL_DestroyWindow(sdl.window);SDL_Quit();
 std::cout<<"SDL input adapter tests passed\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
