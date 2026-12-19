#pragma once

#include "core/Types.h"

#include <array>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace glyph {

class StringInterner {
public:
  StringId intern(std::string_view text);
  std::string_view resolve(StringId id) const;

  bool sameIds(const StringInterner& other) const { return fromId_ == other.fromId_; }

private:
  // Direct-mapped hints for frequently repeated render and state keys.
  std::array<StringId, 128> recent_{};
  std::unordered_map<std::string, StringId> toId_;
  std::vector<std::string> fromId_;
};

} // namespace glyph
