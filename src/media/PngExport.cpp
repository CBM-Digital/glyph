#include "media/PngExport.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace glyph::media {
namespace {
using profile::Bytes;
void word(Bytes& data, uint32_t value) {
  for (int shift : {24, 16, 8, 0}) data.push_back(uint8_t(value >> shift));
}
uint32_t update(uint32_t crc, const Bytes& data, size_t offset) {
  static constexpr auto table = [] {
    std::array<uint32_t, 256> values{};
    for (unsigned i = 0; i < 256; ++i) {
      auto v = i;
      for (int j = 0; j < 8; ++j) v = (v >> 1) ^ ((v & 1) ? 0xedb88320u : 0u);
      values[i] = v;
    }
    return values;
  }();
  for (; offset < data.size(); ++offset) crc = table[(crc ^ data[offset]) & 255] ^ (crc >> 8);
  return crc;
}
}

// Emit only IHDR, one IDAT and IEND. Stored DEFLATE blocks bound work per
// frame and let us stream RGB directly from the logical source without a
// second enlarged raster or any host-specific image metadata.
unsigned PngExport::prepare(profile::Pixels pixels, double scale) {
  if (transfer && transfer->result == Result::Busy) return 0;
  unsigned next = token + 1;
  *this = {};
  token = next;
  state = Result::Failed;
  if (pixels.width < 1 || pixels.height < 1 || scale < 1 || scale > 16 || std::floor(scale) != scale ||
      pixels.rgba.size() != uint64_t(pixels.width) * pixels.height * 4 ||
      double(pixels.width) * pixels.height * scale * scale > 8 * 1024 * 1024) return token;
  zoom = unsigned(scale);
  source = std::move(pixels);
  unsigned width = source.width * zoom, height = source.height * zoom;
  stride = width * 3 + 1;
  length = stride * height;
  unsigned payload = 6 + length + 5 * ((length + 65534) / 65535);
  bytes.reserve(payload + 57);
  bytes.insert(bytes.end(), {137,80,78,71,13,10,26,10});
  word(bytes, 13);
  bytes.insert(bytes.end(), {'I','H','D','R'});
  word(bytes, width);
  word(bytes, height);
  bytes.insert(bytes.end(), {8,2,0,0,0});
  word(bytes, ~update(~0u, bytes, 12));
  word(bytes, payload);
  bytes.insert(bytes.end(), {'I','D','A','T',0x78,0x01});
  crc = update(~0u, bytes, bytes.size() - 6);
  state = Result::Preparing;
  return token;
}

void PngExport::step() {
  if (state != Result::Preparing) return;
  for (int block = 0; block < 4 && cursor < length; ++block) {
    auto offset = bytes.size();
    unsigned n = std::min(65535u, length - cursor);
    bytes.insert(bytes.end(), {uint8_t(cursor + n == length), uint8_t(n), uint8_t(n >> 8),
                               uint8_t(~n), uint8_t(~n >> 8)});
    for (unsigned end = cursor + n; cursor < end; ++cursor) {
      unsigned column = cursor % stride;
      uint8_t v = 0;
      if (column) {
        unsigned y = (cursor / stride) / zoom, x = (column - 1) / (3 * zoom);
        v = source.rgba[(y * source.width + x) * 4 + (column - 1) % 3];
      }
      bytes.push_back(v);
      first = (first + v) % 65521;
      second = (second + first) % 65521;
    }
    if (cursor == length) word(bytes, second << 16 | first);
    crc = update(crc, bytes, offset);
  }
  if (cursor != length) return;
  word(bytes, ~crc);
  word(bytes, 0);
  bytes.insert(bytes.end(), {'I','E','N','D',174,66,96,130});
  source = {};
  state = Result::Ready;
}

Result PngExport::status(unsigned id) const {
  if (!id) return Result::Busy;
  if (id != token || state == Result::Stale) return Result::Stale;
  if (transfer) return transfer->result.load();
  return discovering ? Result::Preparing : state;
}
bool PngExport::release(unsigned id) {
  if (!id || id != token || state == Result::Stale) return false;
  disarm();
  state = Result::Stale;
  source = {};
  bytes = {};
  bytes.shrink_to_fit();
  routes = 0;
  return true;
}
bool PngExport::capable(unsigned id, Route route) const {
  return id && id == token && state == Result::Ready && (routes & route);
}
bool PngExport::arm(unsigned id, Control control) {
  if (!capable(id, control.route) || status(id) == Result::Busy || controls.size() >= 2 ||
      !(control.w > 0 && control.h > 0 && control.x >= 0 && control.y >= 0 &&
        std::isfinite(control.x + control.y + control.w + control.h))) return false;
  controls.push_back(control);
  return true;
}
void PngExport::disarm() { controls.clear(); visible.clear(); }
std::optional<Control> PngExport::hit(double x, double y) const {
  for (auto c : visible) if (c.contains(x, y)) return c;
  return {};
}
std::shared_ptr<Transfer> PngExport::begin(Control control) {
  if (!capable(token, control.route) || status(token) == Result::Busy ||
      std::find(visible.begin(), visible.end(), control) == visible.end()) return {};
  disarm();
  lastRoute = control.route;
  return transfer = std::make_shared<Transfer>();
}
}
