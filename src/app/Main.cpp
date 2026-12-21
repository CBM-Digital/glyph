#include "BuildInfo.h"
#include "app/TestRunner.h"
#include "runtime/RuntimeShell.h"
#include <charconv>
#include "game/GameHost.h"
#include "assets/AssetSource.h"
#include "render/DrawCommand.h"
#include "script/Error.h"
#include "script/VM.h"

#if GLYPH_HAS_SDL
#include "platform/SDLDesktopApp.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#if defined(__APPLE__) && GLYPH_HAS_SDL
#include <optional>
namespace glyph::platform { std::optional<int> runMacBundle(int argc, char** argv); }
#endif

namespace {

std::string readFile(const std::string& file) {
  std::ifstream input(file);
  if (!input) {
    throw glyph::script::RuntimeError("unable to open " + file);
  }

  std::ostringstream source;
  source << input.rdbuf();
  return source.str();
}

std::string commandName(glyph::render::DrawCommandType type) {
  switch (type) {
  case glyph::render::DrawCommandType::Clear:
    return "clear";
  case glyph::render::DrawCommandType::Rect:
    return "rect";
  case glyph::render::DrawCommandType::Circle:
    return "circle";
  case glyph::render::DrawCommandType::Line:
    return "line";
  case glyph::render::DrawCommandType::Sprite:
    return "sprite";
  case glyph::render::DrawCommandType::Text:
    return "text";
  case glyph::render::DrawCommandType::PushTransform:
    return "push-transform";
  case glyph::render::DrawCommandType::PopTransform:
    return "pop-transform";
  case glyph::render::DrawCommandType::PushCamera:
    return "push-camera";
  case glyph::render::DrawCommandType::BeginLighting: return "lighting";
  case glyph::render::DrawCommandType::CaptureBoundary: return "capture-boundary";
  case glyph::render::DrawCommandType::DrawImage: return "draw-image";
  case glyph::render::DrawCommandType::EndLighting: return "end-lighting";
  case glyph::render::DrawCommandType::PointLight: return "point-light";
  case glyph::render::DrawCommandType::Glow: return "glow";
  case glyph::render::DrawCommandType::PopCamera:
    return "pop-camera";
  }
  return "unknown";
}

std::string audioCommandName(glyph::audio::AudioCommandType type) {
  switch (type) {
  case glyph::audio::AudioCommandType::PlaySound:
    return "sound/play";
  case glyph::audio::AudioCommandType::PlayMusic:
    return "music/play";
  case glyph::audio::AudioCommandType::StopMusic:
    return "music/stop";
  case glyph::audio::AudioCommandType::SetMusicVolume:
    return "music/set-volume";
  }
  return "unknown";
}

struct AudioStats {
  std::size_t total = 0;
  std::size_t peak = 0;

  void observe(const glyph::audio::AudioSystem& audio) {
    total += audio.commands().size();
    peak = std::max(peak, audio.commands().size());
  }

  void report() const {
    if (std::getenv("GLYPH_AUDIO_STATS"))
      std::cerr << "audio total=" << total << " peak=" << peak << '\n';
  }
};

int profileGame(int argc, char** argv) {
  int frames = 600;
  if (argc == 5 && std::string_view(argv[3]) == "--frames") {
    const std::string_view value = argv[4];
    auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), frames);
    if (error != std::errc{} || end != value.data() + value.size() || frames <= 0)
      throw std::invalid_argument("expected a positive frame count");
  } else if (argc != 3) {
    throw std::invalid_argument("usage: glyph --profile path/to/game.glyph [--frames N]");
  }

  glyph::runtime::RuntimeShell shell{std::filesystem::path(argv[2])};
  AudioStats stats;
  const auto drain = [&] {
    auto& audio = shell.host().audio();
    stats.observe(audio);
    audio.flush();
  };
  drain();
  glyph::runtime::StepHooks hooks;
  hooks.afterUpdate = drain; // Before navigation can replace the active host.
  hooks.onSceneActivated = drain;
  std::cout << "frame,update_ms,view_ms,compile_ms,ticks,steps,slots,commands,scene_depth\n";
  for (int i = 0; i < frames; ++i) {
    glyph::runtime::FrameProfile p;
    hooks.profile = &p;
    shell.beginFrame();
    shell.advance(glyph::game::GameHost::fixedDt, hooks);
    shell.renderView(&p);
    drain(); // A view can also emit audio.
    shell.endFrame();
    std::cout << i + 1 << ',' << p.update << ',' << p.view << ',' << p.compile << ','
              << p.ticks << ',' << p.steps << ',' << p.slots << ',' << p.commands << ','
              << shell.sceneDepth() << '\n';
  }
  stats.report();
  return 0;
}

int runGame(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: glyph --run path/to/game.glyph [--frames N]\n";
    return 1;
  }

  const std::string file = argv[2];
  int frames = 1;
  for (int i = 3; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--frames" && i + 1 < argc) {
      frames = std::max(0, std::atoi(argv[++i]));
    } else {
      std::cerr << "unknown option: " << arg << '\n';
      return 1;
    }
  }

  glyph::game::GameHost host;
  host.loadSource(readFile(file), file);

  for (int frame = 0; frame < frames; ++frame) {
    host.input().beginFrame();
    host.tick(glyph::game::GameHost::fixedDt);
    host.input().endFrame();
  }

  const auto commands = host.renderView();

  std::cout << "game: " << host.definition().title << '\n';
  std::cout << "size: " << host.definition().logicalSize.x << "x" << host.definition().logicalSize.y
            << '\n';
  std::cout << "frames: " << frames << '\n';
  std::cout << "state: " << glyph::script::valueToString(host.state(), host.vm().interner()) << '\n';
  std::cout << "assets: " << host.assets().assets().size() << '\n';
  std::cout << "draw-commands: " << commands.size() << '\n';
  for (const auto& command : commands) {
    std::cout << "  - " << commandName(command.type);
    if (command.asset.id != 0) {
      std::cout << " asset#" << command.asset.id;
    }
    if (!command.text.empty()) {
      std::cout << " \"" << command.text << "\"";
    }
    std::cout << '\n';
  }

  std::cout << "audio-commands: " << host.audio().commands().size() << '\n';
  for (const auto& command : host.audio().commands()) {
    std::cout << "  - " << audioCommandName(command.type);
    if (command.handle.id != 0) {
      std::cout << " asset#" << command.handle.id;
    }
    std::cout << " volume=" << command.volume << " pitch=" << command.pitch << '\n';
  }

  return 0;
}

} // namespace

int main(int argc, char** argv) {
  try {
    if (argc == 2 && std::string(argv[1]) == "--version") {
      std::cout << "Glyph " << glyph::build::version << '\n';
      return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--capabilities") {
      std::cout << glyph::build::capabilities << '\n';
      return 0;
    }
#if defined(__APPLE__) && GLYPH_HAS_SDL
    if (const auto result = glyph::platform::runMacBundle(argc, argv)) return *result;
#endif
    if (argc > 1 && std::string(argv[1]) == "test") {
      return glyph::runTests(argc, argv);
    }
    if (argc > 1 && std::string_view(argv[1]) == "--profile") return profileGame(argc, argv);
    if (argc > 1 && std::string(argv[1]) == "--run") {
      return runGame(argc, argv);
    }
    if (argc > 1 && (std::string(argv[1]) == "--desktop" || std::string(argv[1]) == "--demo")) {
      const bool demo = std::string(argv[1]) == "--demo";
      if (!demo && argc < 3) {
        std::cerr << "usage: glyph --desktop path/to/game.glyph [--frames N]\n";
        return 1;
      }
      int frames = -1;
      for (int i = demo ? 2 : 3; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--frames" && i + 1 < argc) {
          frames = std::max(0, std::atoi(argv[++i]));
        } else {
          std::cerr << "unknown option: " << arg << '\n';
          return 1;
        }
      }
#if GLYPH_HAS_SDL
      return glyph::platform::runSDLDesktop(demo ? glyph::platform::bundledDemoPath() : argv[2], frames);
#else
      std::cerr << "desktop target was not built because SDL2 was not found\n";
      return 1;
#endif
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }

  try {
    glyph::script::VM vm;
    glyph::script::Value value;
    if (argc > 1) {
      const auto entry = std::filesystem::absolute(argv[1]);
      glyph::assets::FilesystemAssetSource files(entry.parent_path());
      value = vm.evalSource(readFile(argv[1]), entry.filename().generic_string(),
                            [&](const std::string& path) { return files.readText(path); });
    } else {
      std::ostringstream source;
      source << std::cin.rdbuf();
      value = vm.evalSource(source.str(), "<stdin>");
    }
    std::cout << glyph::script::valueToString(value, vm.interner()) << '\n';
  } catch (const glyph::script::ScriptError& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }

  return 0;
}
