#pragma once
#include "profile/ImageStore.h"
#include <atomic>
#include <optional>

namespace glyph::media {
enum class Result { Preparing, Ready, Busy, Cancelled, Unsupported, Failed, HandedOff, Exported, Stale };
enum Route { None = 0, Share = 1, File = 2 };
struct Control {
  Route route;
  double x, y, w, h;
  bool operator==(const Control&) const = default;
  bool contains(double px, double py) const {
    return px >= x && py >= y && px < x + w && py < y + h;
  }
};
struct Transfer {
  std::atomic<Result> result{Result::Busy};
};
class PngExport {
public:
  unsigned prepare(profile::Pixels pixels, double scale);
  void step();
  const profile::Pixels& sourcePixels() const { return source; }
  bool encoded() const { return state == Result::Ready || state == Result::Unsupported; }
  void setRoutes(unsigned mask, bool pending) {
    if (routes & ~mask) disarm();
    routes = mask;
    discovering = pending && !mask;
    state = mask || pending ? Result::Ready : Result::Unsupported;
  }
  void unsupported() { state = Result::Unsupported; }
  bool release(unsigned id);
  Result status(unsigned id) const;
  bool capable(unsigned id, Route route) const;
  bool arm(unsigned id, Control control);
  void disarm();
  std::optional<Control> hit(double x, double y) const;
  std::shared_ptr<Transfer> begin(Control control);
  unsigned token = 0;
  unsigned routes = 0;
  Route lastRoute = None;
  std::vector<Control> controls, visible;
  profile::Bytes bytes;
  std::shared_ptr<Transfer> transfer;
private:
  bool discovering = false;
  Result state = Result::Stale;
  profile::Pixels source;
  unsigned zoom = 0, stride = 0, cursor = 0, length = 0;
  uint32_t first = 1, second = 0, crc = 0;
};
}
