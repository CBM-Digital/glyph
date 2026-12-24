#include "platform/SDLSession.h"
#include "script/Native.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <stdexcept>

#import <Foundation/Foundation.h>

namespace glyph::platform {
namespace {
namespace fs = std::filesystem;

// A preview tool atomically replaces "epoch anchor rate" as time changes.
// Retain the last valid record through a transient read failure.
struct PreviewClock {
  fs::path file;
  double epoch = 0, anchor = 0, rate = 0;
  bool ready = false;

  std::time_t now() {
    std::ifstream input(file);
    double e, a, r;
    if (input >> e >> a >> r && std::isfinite(e) && std::isfinite(a) &&
        std::isfinite(r) && r >= 0 && r <= 3600) {
      epoch = e;
      anchor = a;
      rate = r;
      ready = true;
    }
    if (!ready) throw std::runtime_error("Invalid preview clock");
    const auto real = std::chrono::duration<double>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return static_cast<std::time_t>(std::clamp(epoch + (real - anchor) * rate,
                                              -2208988800.0, 253402214399.0));
  }
};

fs::path component(NSString* value) {
  if (![value isKindOfClass:[NSString class]] || !value.length ||
      [value containsString:@"/"] || [value isEqual:@"."] || [value isEqual:@".."])
    throw std::runtime_error("Expected a single bundle path component");
  return value.UTF8String;
}
} // namespace

std::optional<int> runMacBundle(int argc, char** argv) {
  @autoreleasepool {
    NSBundle* app = NSBundle.mainBundle;
    NSDictionary* info = app.infoDictionary;
    if (!info[@"GlyphEntry"]) return std::nullopt;
    const fs::path entry = fs::path(app.resourcePath.UTF8String) / component(info[@"GlyphEntry"]);
    const auto directory = component(info[@"GlyphProfileDirectory"]);
    const auto file = component(info[@"GlyphProfileFile"]);
    fs::path preview;
    int frames = -1;
    for (int i = 1; i < argc; ++i) {
      const std::string arg = argv[i];
      if (arg == "--frames" && i + 1 < argc) frames = std::stoi(argv[++i]);
      else if (arg == "--lab-session" && i + 1 < argc) preview = fs::canonical(argv[++i]);
      else if (!arg.starts_with("-psn_")) throw std::runtime_error("Unknown bundle option: " + arg);
    }

    runtime::RuntimeShell shell(entry);
    if (!preview.empty()) {
      auto clock = std::make_shared<PreviewClock>(PreviewClock{preview / "clock.txt"});
      clock->now();
      script::installClock(shell.host().vm(), [clock] { return clock->now(); });
      shell.openProfile(preview / ("test-" + file.string()));
    } else if (const char* path = std::getenv("GLYPH_PROFILE_PATH")) {
      shell.openProfile(path);
    } else {
      const char* home = std::getenv("HOME");
      if (!home || !*home) throw std::runtime_error("User directory unavailable");
      shell.openProfile(fs::path(home) / "Library/Application Support" / directory / file);
    }
    SDLAppOptions options;
    options.resizableWindow = true;
    if (NSString* title = info[@"GlyphTitle"]) options.title = title.UTF8String;
    options.blackLetterbox = [info[@"GlyphBlackLetterbox"] boolValue];
    options.lowLatencyAudio = [info[@"GlyphLowLatencyAudio"] boolValue];
    options.runUnfocused = !preview.empty();
    if (options.runUnfocused) {
      NSString* title = info[@"GlyphPreviewTitle"] ?: @"Preview";
      options.titleSuffix = std::string(" · ") + title.UTF8String;
    }
    return SDLSession(std::move(shell), options).run(frames);
  }
}
} // namespace glyph::platform
