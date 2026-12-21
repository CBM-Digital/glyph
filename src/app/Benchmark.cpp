#include "app/Benchmark.h"
#include "BuildInfo.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <set>
#include <sstream>

#if GLYPH_HAS_SDL
#include "platform/SDLInternal.h"
#endif

namespace glyph {
#if GLYPH_HAS_SDL
namespace {
class Display final : public BenchmarkDisplay {
  platform::SDLState sdl;
  runtime::FrameProfiler profiler;
  std::string name;

public:
  void initialize(runtime::RuntimeShell& game) {
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO) != 0) throw std::runtime_error(SDL_GetError());
    platform::initializeGraphicsLibraries();
    sdl.window = platform::createSceneWindow(game.host().definition(), {});
    if (sdl.window) sdl.renderer = SDL_CreateRenderer(sdl.window, -1, 0);
    SDL_RendererInfo info{};
    if (!sdl.renderer || SDL_GetRendererInfo(sdl.renderer, &info) != 0)
      throw std::runtime_error(SDL_GetError());
    name = std::string("sdl/") + info.name;
    SDL_SetRenderDrawBlendMode(sdl.renderer, SDL_BLENDMODE_BLEND);
    // Match queued playback decoding without opening an audio device.
    sdl.output.audioSpec.freq = 48000;
    sdl.output.audioSpec.channels = 2;
    sdl.output.audioSpec.format = AUDIO_F32SYS;
    activate(game);
  }

  ~Display() override {
    sdl.capture.reset();
    platform::clearLoadedAssets(sdl);
    platform::closeGraphicsLibraries();
    if (sdl.renderer) SDL_DestroyRenderer(sdl.renderer);
    if (sdl.window) SDL_DestroyWindow(sdl.window);
    SDL_Quit();
  }

  runtime::Inventory inventory() const override { return sdl.inventory(); }
  std::string backend() const override { return name; }

  void audio(game::GameHost& host) override { sdl.output.process(host, sdl.nextPresentation); }

  void activate(runtime::RuntimeShell& game) override {
    const auto size = game.host().definition().logicalSize;
    if (SDL_RenderSetLogicalSize(sdl.renderer, int(size.x), int(size.y)) != 0)
      throw std::runtime_error(SDL_GetError());
    platform::loadSceneAssets(sdl, game);
  }

  void present(runtime::RuntimeShell& game, const std::vector<render::DrawCommand>& commands,
               runtime::FrameProfile& stages) override {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_QUIT || (event.type == SDL_WINDOWEVENT &&
          event.window.event == SDL_WINDOWEVENT_CLOSE)) throw std::runtime_error("benchmark cancelled");
    }
    profiler.pending = stages;
    const auto previous = profiler.last.presentations;
    platform::presentScene(sdl, game.host().vm(), commands, game.host().definition().logicalSoftwareFrame,
                           false, [] {}, &profiler, false);
    if (previous == profiler.last.presentations) throw std::runtime_error("SDL skipped presentation");
    stages = profiler.last;
  }
};
} // namespace
#endif

std::unique_ptr<BenchmarkDisplay> openBenchmarkDisplay(runtime::RuntimeShell& game) {
#if GLYPH_HAS_SDL
  auto display = std::make_unique<Display>();
  display->initialize(game);
  return display;
#else
  throw std::runtime_error("SDL benchmark requires an SDL build");
#endif
}

namespace {
std::string quote(std::string_view value) {
  std::ostringstream out;
  out << '"' << std::hex << std::setfill('0');
  for (unsigned char c : value) {
    if (c < 32) out << "\\u" << std::setw(4) << int(c);
    else {
      if (c == '"' || c == '\\') out << '\\';
      out << c;
    }
  }
  return out.str() + '"';
}

void writeAllocations(std::ostream& out, const runtime::AllocationStats& stats) {
  auto write = [&](const runtime::Bytes& bytes) {
    out << R"({"requests":)" << bytes.requests << R"(,"requested_bytes":)" << bytes.requested
        << R"(,"live_bytes":)" << bytes.live << R"(,"peak_bytes":)" << bytes.peak << '}';
  };
  out << R"({"total":)";
  write(stats.total);
  for (std::size_t i = 0; i < stats.groups.size(); ++i) {
    out << ',' << quote(runtime::storageNames[i]) << ':';
    write(stats.groups[i]);
  }
  out << '}';
}

void writeFunctions(std::ostream& out, const script::FunctionProfile& profile) {
  auto cost = [&](script::FunctionCost value) {
    out << R"({"ns":)" << value.ns << R"(,"requests":)" << value.requests
        << R"(,"requested_bytes":)" << value.bytes << '}';
  };
  out << '[';
  bool first = true;
  auto write = [&](const script::FunctionProfile::Key& key, const script::FunctionStats& stats) {
    auto& [name, file, line, column] = key;
    if (!first) out << ',';
    first = false;
    out << R"({"name":)" << quote(name) << R"(,"file":)" << quote(file) << R"(,"line":)" << line
        << R"(,"column":)" << column << R"(,"calls":)" << stats.calls << R"(,"inclusive":)";
    cost(stats.inclusive);
    out << R"(,"self":)";
    cost(stats.self);
    out << '}';
  };
  for (auto& [key, stats] : profile.functions) write(key, stats);
  if (profile.overflow.calls) write({"<overflow>", "", 0, 0}, profile.overflow);
  out << ']';
}

// Exclusive creation protects inputs even when output names alias a fixture.
void writeNew(const std::string& path, const std::string& bytes) {
  auto file = std::fopen(path.c_str(), "wbx");
  if (!file) throw std::runtime_error("cannot create new output " + path);
  auto written = std::fwrite(bytes.data(), 1, bytes.size(), file);
  if (std::fclose(file) || written != bytes.size()) throw std::runtime_error("cannot write " + path);
}
} // namespace

void BenchmarkReport::options(int argc, char** argv) {
  if (argc < 3 || !std::filesystem::is_regular_file(argv[2]))
    throw std::runtime_error("usage: glyph benchmark scenario.glyph [--sdl] [--allocations] [--trace] [--json FILE] [--csv FILE] "
                             "[--max-commands N] [--max-audio N] [--max-steps N] [--max-slots N]");
  std::set<std::string> seen;
  for (int i = 3; i < argc; ++i) {
    std::string key = argv[i];
    if (!seen.insert(key).second) throw std::runtime_error("duplicate " + key);
    if (key == "--allocations" || key == "--trace") {
      counters = true;
      if (key == "--trace") trace = true;
      continue;
    }
    if (key == "--sdl") {
      sdl = true;
      continue;
    }
    if (++i == argc || !*argv[i] || std::string_view(argv[i]).starts_with("--"))
      throw std::runtime_error("missing value for " + key);
    if (key == "--json") json = argv[i];
    else if (key == "--csv") csv = argv[i];
    else if (key == "--max-commands" || key == "--max-audio" ||
             key == "--max-steps" || key == "--max-slots") {
      std::string_view value = argv[i];
      auto end = value.data() + value.size();
      auto result = std::from_chars(value.data(), end, limits[key.substr(6)]);
      if (result.ec != std::errc{} || result.ptr != end) throw std::runtime_error("invalid " + key);
    } else throw std::runtime_error("unknown benchmark option " + key);
  }
  if (!csv.empty() && csv == json) throw std::runtime_error("outputs must be distinct");
}

int BenchmarkReport::publish() const {
  std::vector<double> samples;
  std::map<std::string, std::uint64_t> peaks;
  std::ostringstream rows;
  rows << "frame,window,start_tick,end_tick,ticks,steps,slots,commands,audio,update_ms,view_ms,"
          "compile_ms,draw_ms,present_ms,frame_ms,command_capacity_bytes,presentations,interval_ms,"
          "text_hits,text_misses,text_evictions,text_bytes,requests,requested_bytes,live_bytes,command_reuse\n" << std::setprecision(17);
  size_t index = 0, misses = 0;
  std::uint64_t hits = 0, textMisses = 0, evictions = 0;
  for (auto& row : frames) {
    const auto& p = row.stages;
    if (row.window == "sample") {
      samples.push_back(row.elapsed);
      if (row.elapsed > 16.67) ++misses;
    }
    auto peak = [&](const char* key, std::uint64_t value) {
      peaks[key] = std::max(peaks[key], value);
    };
    hits += p.textHits;
    textMisses += p.textMisses;
    evictions += p.textEvictions;
    peak("commands", p.commands);
    peak("audio", row.audio);
    peak("steps", p.steps);
    peak("slots", p.slots);
    if (!csv.empty()) {
      rows << ++index << ',' << row.window << ',' << row.startTick << ',' << row.startTick + p.ticks
           << ',' << p.ticks << ',' << p.steps << ',' << p.slots << ',' << p.commands << ',' << row.audio
           << ',' << p.update << ',' << p.view << ',' << p.compile << ',';
      if (sdl) rows << p.draw << ',' << p.present;
      else rows << ',';
      rows << ',' << row.elapsed << ',' << p.commandCapacityBytes << ',' << p.presentations << ',';
      if (p.presentations > 1) rows << p.intervalMs;
      rows << ',';
      if (p.textAvailable) rows << p.textHits << ',' << p.textMisses << ',' << p.textEvictions << ',' << p.textBytes;
      else rows << ",,,";
      rows << ',';
      if (counters) rows << p.requests << ',' << p.requestedBytes << ',' << p.liveBytes;
      else rows << ",,";
      rows << ',' << p.commandReuse << '\n';
    }
  }
  std::sort(samples.begin(), samples.end());
  auto rank = [&](size_t percent) { return samples[(samples.size() * percent - 1) / 100]; };
  bool exceeded = false;
  for (auto& [key, limit] : limits) {
    if (peaks.at(key) > limit) {
      exceeded = true;
      std::cerr << key << " peak " << peaks.at(key) << " exceeds " << limit << '\n';
    }
  }
  std::ostringstream out;
  out << std::setprecision(17)
      << R"({"schema":1,"scenario":)" << quote(id) << R"(,"backend":)" << quote(backend)
      << R"(,"build":)" << build::capabilities << R"(,"configuration":)" << quote(GLYPH_CONFIG)
      << R"(,"compiler":)" << quote(GLYPH_COMPILER)
      << R"(,"viewport":[)" << size.x << ',' << size.y << R"(],"epoch":)" << epoch
      << R"(,"seed":)" << seed << R"(,"setup_ticks":)" << setupTicks << R"(,"end_tick":)" << endTick
      << R"(,"ticks":)" << ticks << R"(,"frames":)" << frames.size() << R"(,"samples":)" << samples.size()
      << R"(,"state":)" << quote(state) << R"(,"commands":)" << commands << R"(,"audio":)" << audio
      << R"(,"peaks":{"commands":)" << peaks["commands"] << R"(,"audio":)" << peaks["audio"]
      << R"(,"steps":)" << peaks["steps"] << R"(,"slots":)" << peaks["slots"]
      << R"(},"percentile":"nearest-rank","median_ms":)" << rank(50) << R"(,"p95_ms":)" << rank(95)
      << R"(,"p99_ms":)" << rank(99) << R"(,"worst_ms":)" << samples.back()
      << R"(,"misses":)" << misses << R"(,"exceeded":)" << (exceeded ? "true" : "false")
      << R"(,"presentations":)" << frames.back().stages.presentations << R"(,"text_cache":)";
  if (frames.back().stages.textAvailable) {
    out << R"({"hits":)" << hits << R"(,"misses":)" << textMisses << R"(,"evictions":)" << evictions
        << R"(,"bytes":)" << frames.back().stages.textBytes << '}';
  } else out << "null";
  out << R"(,"memory":)";
  runtime::writeMemory(out, memory);
  out << R"(,"vm_resources":)";
  runtime::writeInventory(out, vmResources);
  out << R"(,"resources":)";
  if (sdl) runtime::writeInventory(out, inventory);
  else out << "null";
  if (counters) {
    out << R"(,"allocations":)";
    writeAllocations(out, allocations);
  }
  if (trace) {
    out << R"(,"functions":)";
    writeFunctions(out, functions);
  }
  out << "}\n";
  if (!csv.empty()) writeNew(csv, rows.str());
  if (!json.empty()) writeNew(json, out.str());
  else std::cout << out.str();
  return exceeded ? 2 : 0;
}
} // namespace glyph
