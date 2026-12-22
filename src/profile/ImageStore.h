#pragma once
#include "script/Value.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <vector>

namespace glyph::profile {
using Bytes = std::vector<std::uint8_t>;
struct Pixels {
  int width = 0, height = 0;
  Bytes rgba;
  std::optional<double> decodeMs = std::nullopt;
};

struct ImageObject {
  Bytes pixels;
  std::vector<double> tag;
};

struct ImageRequest {
  std::string op;
  std::vector<std::string> ids;
  ImageObject encoded;
  int width = 0, height = 0;
  Pixels preview;
  std::string error;
};

// Only the presenter supplies pixels. No script-provided paths or encoded data.
class ImageStore {
public:
  using Read = std::function<Pixels(const std::shared_ptr<script::ImageHandle>&)>;
  using Load = std::function<script::Value(Pixels, script::Value)>;
  using Preview = std::function<script::Value(Pixels)>;
  explicit ImageStore(std::filesystem::path profile, std::string game);
  ~ImageStore();
  ImageStore(const ImageStore&) = delete;
  ImageStore& operator=(const ImageStore&) = delete;
  script::Value request(std::string op, const std::vector<script::Value>& args, Read read);
  script::Value result(const script::Value& token, StringInterner& names, Load load, Preview preview = {});
private:
  void advance();
  void apply();
  Bytes pack() const;
  void unpack(const Bytes& data);

  std::filesystem::path path_;
  std::string game_;
  std::map<std::string, ImageObject> objects_;
  std::vector<std::string> order_;
  std::set<std::string> staged_;
  ImageRequest request_;
  script::Value result_;
  unsigned token_ = 0;
  enum class Phase { Idle, Reading, Writing, Done } phase_ = Phase::Idle;
  int count_ = 0;
  std::string revision_;
  std::string nextRevision_;
  struct Lock;
  std::unique_ptr<Lock> lock_;
};
}
