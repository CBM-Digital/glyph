#include "platform/DesktopExport.h"
#include <stdexcept>
using namespace glyph;
using namespace glyph::platform;
using namespace glyph::media;
void check(bool value) {
  if (!value) throw std::runtime_error("desktop PNG regression");
}
int main() {
  PngExport png;
  auto id = png.prepare({1,1,{42,0,255,255}}, 3);
  png.step();
  png.routes = File;
  Control save{File,1,1,10,10};
  check(!png.capable(id, Share) && png.arm(id, save) && !png.begin(save));
  png.visible = png.controls;
  auto first = png.begin(save);
  check(first && !png.begin(save) && !png.arm(id, save));
  first->result = Result::Cancelled;
  check(png.arm(id, save));
  png.visible = png.controls;
  auto next = png.begin(save);
  auto bytes = png.bytes;
  check(next && png.release(id) && !png.prepare({},1));
  first->result = Result::HandedOff;
  check(next->result == Result::Busy && png.status(id) == Result::Stale);

  auto root = fs::temp_directory_path() / ("glyph-test-" + std::to_string(
      std::chrono::steady_clock::now().time_since_epoch().count()));
  check(fs::create_directory(root));
  {
    ShareFile file;
    check(file.stage(root, "first", bytes));
    check(matchesPNG(file.path, bytes));
#ifndef _WIN32
    check(fs::status(file.path.parent_path()).permissions() == fs::perms::owner_all);
#endif
    std::ofstream(file.path, std::ios::app).put('x');
    check(!matchesPNG(file.path, bytes));
    check(writePNG(root, bytes) == Result::Failed);
  }
  check(fs::is_empty(root));
  {
    ShareFile file;
    check(file.stage(root, "later", bytes));
    file.retain = true;
  }
  check(matchesPNG(root/"share-later"/"Glyph.png", bytes));
  fs::last_write_time(root/"share-later", fs::file_time_type::clock::now()-std::chrono::hours(25));
  {
    ShareFile file;
    check(file.stage(root, "again", bytes) && !fs::exists(root/"share-later"));
  }
  check(fs::remove(root));
}
