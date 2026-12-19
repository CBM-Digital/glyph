#include "core/StringInterner.h"

#include <stdexcept>

namespace glyph {

StringId StringInterner::intern(std::string_view text) {
  const auto slot = text.size() < 2 ? 0 :
      (text.size() * 31 + static_cast<unsigned char>(text[1]) * 7 +
       static_cast<unsigned char>(text.back())) % recent_.size();
  auto& cached = recent_[slot];
  if (cached && cached <= fromId_.size() && fromId_[cached - 1] == text) return cached;

  auto found = toId_.find(std::string(text));
  if (found != toId_.end()) {
    cached = found->second;
    return cached;
  }

  const auto id = static_cast<StringId>(fromId_.size() + 1);
  fromId_.emplace_back(text);
  toId_.emplace(fromId_.back(), id);
  cached = id;
  return id;
}

std::string_view StringInterner::resolve(StringId id) const {
  if (id == 0 || id > fromId_.size()) {
    throw std::out_of_range("invalid interned string id");
  }
  return fromId_[id - 1];
}

} // namespace glyph
