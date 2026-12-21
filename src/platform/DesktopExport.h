#pragma once
#include "media/PngExport.h"
#include <fstream>
#include <chrono>

struct SDL_Window;
namespace glyph::platform {
namespace fs = std::filesystem;
using media::Result;

// One instance per SDL window. Native callbacks never own the VM or its pixels.
struct DesktopExport {
  virtual ~DesktopExport() = default;
  virtual unsigned routes() = 0;
  virtual void start(media::Route, const profile::Bytes&, std::shared_ptr<media::Transfer>) = 0;
  virtual void poll() = 0;
  virtual bool checkingActivation() const { return false; }
  virtual void cancelActivation() {}
  virtual void updateRoutes(media::PngExport& png, bool fresh) {
    if (fresh) png.setRoutes(routes(), false);
  }
};
std::unique_ptr<DesktopExport> desktopExport(SDL_Window*);

inline bool matchesPNG(const fs::path& path, const profile::Bytes& bytes) {
  std::ifstream in(path, std::ios::binary);
  profile::Bytes copy(bytes.size());
  return in.read(reinterpret_cast<char*>(copy.data()), copy.size()) && copy == bytes &&
         in.peek() == EOF && !in.bad();
}

inline Result writePNG(const fs::path& path, const profile::Bytes& bytes) {
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  out.close();
  return out && matchesPNG(path, bytes) ? Result::Exported : Result::Failed;
}

// Only remove our known file and its empty directory. Never recurse into cache entries.
struct ShareFile {
  fs::path path;
  bool retain = false;
  static void remove(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(dir, ec))) return;
    fs::remove(dir / "Glyph.png", ec);
    fs::remove(dir, ec);
  }
  ~ShareFile() {
    if (!retain && !path.empty()) remove(path.parent_path());
  }
  bool stage(const fs::path& root, const std::string& id, const profile::Bytes& bytes) {
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec || !fs::is_directory(fs::symlink_status(root, ec))) return false;
    auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(24);
    for (fs::directory_iterator it(root, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
      if (!it->path().filename().native().starts_with(fs::path("share-").native())) continue;
      auto time = it->last_write_time(ec);
      if (!ec && time < cutoff) remove(it->path());
    }
    auto dir = root / ("share-" + id);
    if (!fs::create_directory(dir, ec)) return false;
#ifndef _WIN32
    fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace, ec);
    if (ec) {
      fs::remove(dir, ec);
      return false;
    }
#endif
    path = dir / "Glyph.png";
    return writePNG(path, bytes) == Result::Exported;
  }
};
}
