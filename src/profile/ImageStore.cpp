#include "profile/ImageStore.h"
#include "runtime/Resources.h"
#include <algorithm>
#include <cstring>
#include <cmath>
#include <bit>
#include <fstream>
#include <random>
#include <stdexcept>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#elif defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace glyph::profile {
using script::Value;
using script::ValueKind;
namespace fs = std::filesystem;
namespace {
constexpr size_t limit = 16 * 1024 * 1024;
constexpr size_t maxObjects = 4096;
constexpr size_t maxTag = 32;
constexpr size_t maxPixels = 4096 * 4096;
struct Failure { const char* code; };
void check(bool valid, const char* code = ":corrupt") { if (!valid) throw Failure{code}; }

// Integrate each footprint in units of 1/w by 1/h source pixels. The
// denominator is constant even for non-divisible ratios and thin lines.
Pixels reduce(const Pixels& src, int w, int h) {
  check(src.width > 0 && src.height > 0 && src.width <= 16384 && src.height <= 16384 &&
        size_t(src.width) * src.height <= maxPixels &&
        src.rgba.size() == size_t(src.width) * src.height * 4, ":invalid-image");
  check(w <= src.width && h <= src.height, ":invalid-size");
  Pixels out{w, h, Bytes(size_t(w) * h * 4, 255)};
  const uint64_t area = uint64_t(src.width) * src.height;
  for (int y = 0; y < h; ++y) {
    const int top = y * src.height, bottom = top + src.height;
    for (int x = 0; x < w; ++x) {
      const int left = x * src.width, right = left + src.width;
      uint64_t sums[3]{};
      for (int j = top / h; j * h < bottom; ++j) {
        const int dy = std::min(bottom, (j+1)*h) - std::max(top, j*h);
        for (int i = left / w; i * w < right; ++i) {
          const int dx = std::min(right, (i+1)*w) - std::max(left, i*w);
          for (int c = 0; c < 3; ++c)
            sums[c] += src.rgba[4 * (j * src.width + i) + c] * dx * dy;
        }
      }
      for (int c = 0; c < 3; ++c)
        out.rgba[4 * (y*w+x) + c] = uint8_t((sums[c] + area/2) / area);
    }
  }
  return out;
}

std::string hex(std::string_view bytes) {
  constexpr char digits[] = "0123456789abcdef";
  std::string result;
  for (unsigned char c : bytes) {
    result += digits[c >> 4];
    result += digits[c & 15];
  }
  return result;
}
std::string newId() {
  std::random_device random;
  std::string bytes(16, 0);
  for (char& byte : bytes) byte = char(random());
  return hex(bytes);
}
void put(Bytes& out, uint32_t value) {
  for (int i = 0; i < 4; ++i) out.push_back(uint8_t(value >> (8 * i)));
}
uint32_t checksum(const Bytes& bytes, size_t n) {
  uint32_t sum = 2166136261u;
  for (size_t i = 0; i < n; ++i) sum = (sum ^ bytes[i]) * 16777619u;
  return sum;
}
struct Reader {
  const Bytes& data;
  size_t offset = 0;
  uint32_t number() {
    check(offset + 4 <= data.size());
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= uint32_t(data[offset++]) << (8 * i);
    return v;
  }
  std::string id() {
    check(offset + 32 <= data.size());
    std::string value(data.begin() + offset, data.begin() + offset + 32);
    offset += 32;
    check(value.find_first_not_of("0123456789abcdef") == std::string::npos);
    return value;
  }
};

// Opaque RGB runs. Each record stores count minus one and three exact channels.
Bytes encode(const Pixels& image) {
  check(image.width > 0 && image.height > 0, ":invalid-image");
  const auto size = size_t(image.width) * image.height;
  check(size <= maxPixels && image.rgba.size() == size * 4, ":quota");
  Bytes bytes;
  put(bytes, image.width);
  put(bytes, image.height);
  for (size_t i = 0; i < size;) {
    auto pixel = image.rgba.data() + 4 * i;
    size_t end = i + 1;
    while (end < size && end - i < 256 && !std::memcmp(pixel, image.rgba.data() + 4 * end, 3)) ++end;
    bytes.push_back(uint8_t(end - i - 1));
    bytes.insert(bytes.end(), pixel, pixel + 3);
    check(bytes.size() <= limit, ":quota");
    i = end;
  }
  return bytes;
}
Pixels decode(const Bytes& bytes) {
  Reader input{bytes};
  Pixels image{int(input.number()), int(input.number()), {}};
  check(image.width > 0 && image.height > 0 && image.width <= 16384 && image.height <= 16384);
  const size_t size = size_t(image.width) * image.height;
  check(size <= maxPixels);
  image.rgba.reserve(size * 4);
  while (input.offset < bytes.size()) {
    uint32_t run = input.number();
    unsigned count = (run & 255) + 1;
    check(image.rgba.size() + count * 4 <= size * 4);
    while (count--) {
      for (int shift : {8, 16, 24}) image.rgba.push_back(uint8_t(run >> shift));
      image.rgba.push_back(255);
    }
  }
  check(image.rgba.size() == size * 4);
  return image;
}
}

Bytes ImageStore::pack() const {
  Bytes out{'G','I','M',1};
  put(out, objects_.size());
  for (const auto& [id, object] : objects_) {
    const auto& bytes = object.pixels;
    check(out.size() + 36 + bytes.size() + object.tag.size() * 8 <= limit, ":quota");
    out.insert(out.end(), id.begin(), id.end());
    // GIM2 uses the spare high byte of the bounded pixel length for
    // the tuple length. Untagged archives remain byte-compatible GIM1.
    if (!object.tag.empty()) out[3] = 2;
    put(out, uint32_t(bytes.size()) | (uint32_t(object.tag.size()) << 24));
    for (double number : object.tag) {
      auto bits = std::bit_cast<uint64_t>(number);
      put(out, uint32_t(bits));
      put(out, uint32_t(bits >> 32));
    }
    out.insert(out.end(), bytes.begin(), bytes.end());
  }
  put(out, order_.size());
  for (auto& id : order_) out.insert(out.end(), id.begin(), id.end());
  put(out, checksum(out, out.size()));
  return out;
}

void ImageStore::unpack(const Bytes& data) {
  objects_.clear();
  order_.clear();
  Reader in{data};
  auto version = in.number();
  check(version == 0x014d4947 || version == 0x024d4947);
  auto count = in.number();
  check(count <= maxObjects);
  for (unsigned i = 0; i < count; ++i) {
    auto id = in.id();
    auto header = in.number();
    auto length = header >> 24;
    auto n = header & 0x00ffffff;
    check(!length || (version == 0x024d4947 && length <= maxTag));
    check(n >= 12 && !objects_.contains(id));
    auto& object = objects_[id];
    for (unsigned j = 0; j < length; ++j) {
      uint64_t bits = in.number();
      bits |= uint64_t(in.number()) << 32;
      auto number = std::bit_cast<double>(bits);
      check(std::isfinite(number));
      object.tag.push_back(number);
    }
    check(n <= data.size() - in.offset);
    object.pixels.assign(data.begin() + in.offset, data.begin() + in.offset + n);
    in.offset += n;
  }
  auto ordered = in.number();
  check(ordered <= count);
  for (unsigned i = 0; i < ordered; ++i) {
    order_.push_back(in.id());
    check(objects_.contains(order_.back()));
  }
  check(in.offset + 4 == data.size() && in.number() == checksum(data, data.size() - 4));
}

void ImageStore::apply() {
  auto& r = request_;
  for (auto& id : r.ids) check(objects_.contains(id), ":missing");
  if (r.op == "save") {
    check(objects_.size() < maxObjects, ":quota");
    auto id = newId();
    check(!objects_.contains(id), ":io");
    objects_.emplace(id, std::move(r.encoded));
    r.ids.push_back(id);
  } else if (r.op == "set") {
    check(std::set<std::string>(r.ids.begin(), r.ids.end()).size() == r.ids.size(), ":invalid-manifest");
    order_ = r.ids;
  } else if (r.op == "delete") {
    check(std::find(order_.begin(), order_.end(), r.ids.front()) == order_.end(), ":referenced");
    objects_.erase(r.ids.front());
  } else if (r.op == "collect") {
    std::set<std::string> keep(order_.begin(), order_.end());
    keep.insert(staged_.begin(), staged_.end());
    count_ = std::erase_if(objects_, [&](const auto& item) { return !keep.contains(item.first); });
    if (!count_) phase_ = Phase::Done;
  } else phase_ = Phase::Done;
}

constexpr size_t maxArchive = limit + maxObjects * 32 + 8;
#ifdef __EMSCRIPTEN__
struct ImageStore::Lock {};
// Every write compares the snapshot revision within its IndexedDB transaction.
// The JS bridge owns copies only. Never retain a Wasm pointer across awaits.
EM_JS(void, mediaBegin, (const char* app, const char* revision, const char* next,
                         const uint8_t* bytes, unsigned size), {
  const state = Module.mediaIO = {status: 0};
  const scope = Module.mediaScope;
  if (!scope || !scope.ready()) { state.status = -1; return; }
  const key = [scope.database, scope.id, UTF8ToString(app)];
  const expected = UTF8ToString(revision);
  const update = size ? {revision: UTF8ToString(next), data: HEAPU8.slice(bytes, bytes + size)} : null;
  const fail = err => { state.status = err?.name === 'QuotaExceededError' ? -2 : -1; };
  try {
    const open = indexedDB.open('glyph-private-images-v1', 1);
    open.onupgradeneeded = () => open.result.createObjectStore('albums');
    open.onerror = () => fail(open.error);
    open.onblocked = () => fail();
    open.onsuccess = () => {
      const db = open.result;
      try {
        if (state.status) return;
        const tx = db.transaction('albums', update ? 'readwrite' : 'readonly', {durability: 'strict'});
        const store = tx.objectStore('albums');
        const read = store.get(key);
        let status = 1, failure;
        read.onsuccess = () => {
          const prior = read.result;
          if (prior !== undefined && (!(prior.data instanceof Uint8Array) ||
              typeof prior.revision !== 'string' || !/^[0-9a-f]{32}$/.test(prior.revision))) {
            status = -4; return;
          }
          const current = prior?.revision || '-';
          if (expected && expected !== current) { status = -3; return; }
          if (update) {
            try { store.put(update, key); }
            catch (e) { failure = e; tx.abort(); }
          }
          else { state.data = prior?.data; state.revision = current; }
        };
        tx.oncomplete = () => { state.status = status; };
        tx.onabort = () => fail(failure || tx.error);
      } catch (e) { fail(e); }
      finally { db.close(); }
    };
  } catch (e) { fail(e); }
});
#else
struct ImageStore::Lock {
#ifdef _WIN32
  HANDLE handle;
  explicit Lock(const fs::path& file) {
    handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(handle != INVALID_HANDLE_VALUE, ":unavailable");
  }
  ~Lock() { CloseHandle(handle); }
#else
  int fd;
  explicit Lock(const fs::path& file) {
    fd = open(file.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    check(fd >= 0, ":unavailable");
    if (flock(fd, LOCK_EX | LOCK_NB)) { close(fd); throw Failure{":unavailable"}; }
  }
  ~Lock() { close(fd); }
#endif
};

static void replaceArchive(const fs::path& path, const Bytes& bytes) {
  auto temp = path;
  temp += ".tmp";
  std::error_code ec;
  fs::remove(temp, ec);
  check(!ec, ":io");
#ifdef _WIN32
  auto file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  check(file != INVALID_HANDLE_VALUE, ":io");
  DWORD n = 0;
  bool ok = WriteFile(file, bytes.data(), DWORD(bytes.size()), &n, nullptr) && n == bytes.size() && FlushFileBuffers(file);
  auto error = GetLastError();
  CloseHandle(file);
  check(ok, error == ERROR_DISK_FULL ? ":quota" : ":io");
  check(MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH), ":io");
#else
  int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  check(fd >= 0, errno == ENOSPC || errno == EDQUOT ? ":quota" : ":io");
  size_t offset = 0;
  while (offset < bytes.size()) {
    auto n = write(fd, bytes.data() + offset, bytes.size() - offset);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    offset += size_t(n);
  }
  bool ok = offset == bytes.size() && fsync(fd) == 0;
  int error = errno;
  if (close(fd) || !ok || rename(temp.c_str(), path.c_str())) {
    if (ok) error = errno;
    unlink(temp.c_str());
    throw Failure{error == ENOSPC || error == EDQUOT ? ":quota" : ":io"};
  }
  auto parent = path.has_parent_path() ? path.parent_path() : fs::path(".");
  int dir = open(parent.c_str(), O_RDONLY | O_DIRECTORY);
  if (dir >= 0) { fsync(dir); close(dir); }
#endif
}
#endif

ImageStore::ImageStore(fs::path profile, std::string game) : path_(std::move(profile)), game_(hex(game)) {
  if (!path_.empty()) path_ += ".images-" + game_;
}
ImageStore::~ImageStore() = default;

void ImageStore::advance() {
  check(!path_.empty(), ":unavailable");
#ifdef __EMSCRIPTEN__
  int status = EM_ASM_INT({ return Module.mediaIO.status; });
  if (!status) return;
  check(status != -2, ":quota");
  check(status != -3, ":conflict");
  check(status != -4, ":corrupt");
  check(status == 1, ":unavailable");
  if (phase_ == Phase::Writing) {
    revision_ = nextRevision_;
    phase_ = Phase::Done;
    return;
  }
  char rev[33]{};
  unsigned size = EM_ASM_INT({
    stringToUTF8(Module.mediaIO.revision, $0, 33);
    return Module.mediaIO.data?.length || 0;
  }, rev);
  revision_ = rev;
  check(size <= maxArchive);
  if (revision_ != "-") {
    Bytes data(size);
    EM_ASM({ HEAPU8.set(Module.mediaIO.data, $0); Module.mediaIO.data = null; }, data.data());
    unpack(data);
  } else { objects_.clear(); order_.clear(); }
#else
  if (!lock_) {
    if (path_.has_parent_path()) fs::create_directories(path_.parent_path());
    auto lock = path_;
    lock += ".lock";
    lock_ = std::make_unique<Lock>(lock);
  }
  if (fs::exists(path_)) {
    auto size = fs::file_size(path_);
    check(size <= maxArchive);
    Bytes bytes(size);
    std::ifstream input(path_, std::ios::binary);
    check(bool(input.read(reinterpret_cast<char*>(bytes.data()), size)), ":io");
    unpack(bytes);
  } else {
    objects_.clear();
    order_.clear();
  }
#endif
  apply();
  if (phase_ == Phase::Done) return;
  auto bytes = pack();
#ifdef __EMSCRIPTEN__
  nextRevision_ = newId();
  mediaBegin(game_.c_str(), revision_.c_str(), nextRevision_.c_str(), bytes.data(), bytes.size());
  phase_ = Phase::Writing;
#else
  replaceArchive(path_, bytes);
  phase_ = Phase::Done;
#endif
}

Value ImageStore::request(std::string op, const std::vector<Value>& args, Read read) {
  if (phase_ != Phase::Idle) return Value::numberValue(0);
  ++token_;
  result_ = {};
  request_ = {};
  request_.op = op;
  phase_ = Phase::Reading;
  try {
    if (op == "save") {
      if (args.size() == 3 && args[2].kind != ValueKind::Nil) {
        auto tuple = args[2].vector();
        check(tuple && !tuple->empty() && tuple->size() <= maxTag, ":invalid-tag");
        for (auto& v : *tuple) {
          check(v.kind == ValueKind::Number && std::isfinite(v.number), ":invalid-tag");
          request_.encoded.tag.push_back(v.number);
        }
      }
      request_.encoded.pixels = encode(read(args[0].image()));
    }
    if (op == "set") {
      check(args[0].vector() && args[0].vector()->size() <= maxObjects, ":invalid-manifest");
      for (const auto& id : *args[0].vector()) {
        check(id.kind == ValueKind::String && id.text.size() == 32, ":invalid-manifest");
        request_.ids.push_back(id.text);
      }
    }
    if (op == "preview") {
      auto dimension = [](const Value& v, int bound) {
        check(v.kind == ValueKind::Number && v.number >= 1 && v.number <= bound &&
              v.number == std::floor(v.number), ":invalid-size");
        return int(v.number);
      };
      request_.width = dimension(args[1], 320);
      request_.height = dimension(args[2], 180);
      if (args[0].kind != ValueKind::String) {
        check(args[0].image() && read, ":invalid-image");
        auto start = runtime::ResourceUse::Clock::now();
        request_.preview = reduce(read(args[0].image()), request_.width, request_.height);
        request_.preview.decodeMs = runtime::ResourceUse::elapsed(start);
        phase_ = Phase::Done;
        return Value::numberValue(token_);
      }
    }
    if (op == "load" || op == "delete" || op == "preview") {
      check(args[0].kind == ValueKind::String && args[0].text.size() == 32, ":missing");
      request_.ids.push_back(args[0].text);
    }
#ifdef __EMSCRIPTEN__
    mediaBegin(game_.c_str(), revision_.c_str(), "", nullptr, 0);
#endif
  } catch (Failure e) { request_.error = e.code; }
    catch (...) { request_.error = ":io"; }
  return Value::numberValue(token_);
}

Value ImageStore::result(const Value& token, StringInterner& names, Load load, Preview preview) {
  auto key = [&](const char* k) { return names.intern(k); };
  auto kw = [&](const char* k) { return Value::keywordValue(key(k)); };
  auto error = [&](const char* e) {
    return Value::mapValue({{key(":status"), kw(":error")}, {key(":error"), kw(e)}});
  };
  if (token.kind != ValueKind::Number || token.number != token_ || !token_)
    return error(token.kind == ValueKind::Number && token.number == 0 ? ":busy" : ":invalid-request");
  if (phase_ == Phase::Idle) return result_;
  try {
    auto& r = request_;
    if (!r.error.empty()) throw Failure{r.error.c_str()};
    if (phase_ != Phase::Done) advance();
    if (phase_ != Phase::Done) return Value::mapValue({{key(":status"), kw(":pending")}});
    Value value = Value::booleanValue(true);
    if (r.op == "save") {
      staged_.insert(r.ids.front());
      value = Value::stringValue(r.ids.front());
    } else if (r.op == "preview") {
      if (!r.ids.empty()) {
        auto start = runtime::ResourceUse::Clock::now();
        r.preview = reduce(decode(objects_.at(r.ids.front()).pixels), r.width, r.height);
        r.preview.decodeMs = runtime::ResourceUse::elapsed(start);
      }
      value = preview(std::move(r.preview));
      check(bool(value.image()), ":preview-limit");
    } else if (r.op == "load") {
      auto start = runtime::ResourceUse::Clock::now();
      const auto& object = objects_.at(r.ids.front());
      auto pixels = decode(object.pixels);
      std::vector<Value> tag;
      for (double number : object.tag) tag.push_back(Value::numberValue(number));
      pixels.decodeMs = runtime::ResourceUse::elapsed(start);
      value = load(std::move(pixels), tag.empty() ? Value::nil() : Value::vectorValue(std::move(tag)));
      check(bool(value.image()), ":busy");
    } else if (r.op == "manifest" || r.op == "list") {
      std::vector<Value> items;
      if (r.op == "manifest") {
        for (auto& id : order_) items.push_back(Value::stringValue(id));
      } else {
        for (auto& [id, object] : objects_) {
          Reader in{object.pixels};
          items.push_back(Value::mapValue({{key(":id"), Value::stringValue(id)},
            {key(":width"), Value::numberValue(in.number())}, {key(":height"), Value::numberValue(in.number())},
            {key(":bytes"), Value::numberValue(object.pixels.size() + 8 * object.tag.size())}}));
        }
      }
      value = Value::vectorValue(std::move(items));
    } else if (r.op == "set") staged_.clear();
    else if (r.op == "delete") staged_.erase(r.ids.front());
    else if (r.op == "collect") value = Value::numberValue(count_);
    result_ = Value::mapValue({{key(":status"), kw(":ok")}, {key(":value"), value}});
  } catch (Failure e) { result_ = error(e.code); }
    catch (const fs::filesystem_error&) { result_ = error(":unavailable"); }
    catch (...) { result_ = error(":io"); }
  phase_ = Phase::Idle;
  objects_.clear();
  request_ = {};
  return result_;
}
}
