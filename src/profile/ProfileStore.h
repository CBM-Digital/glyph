#pragma once
#include "script/Value.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace glyph::profile {
// Data-only serialization: profile files are never evaluated as programs.
std::string encode(const script::Value&, const StringInterner&);
script::Value decode(const std::string&, StringInterner&);
enum class Status { Ready, Recovered, Damaged, Future, Unavailable };
Status inspectProfile(const std::string& bytes, const std::string& key, int schema);
enum class History { LatestOnly, KeepPrevious };
class ProfileStore {
public:
  ProfileStore(const ProfileStore&) = delete;
  ProfileStore& operator=(const ProfileStore&) = delete;
  explicit ProfileStore(std::filesystem::path path = {}, std::function<void()> onWrite = {},
                        History history = History::LatestOnly);
  ProfileStore(std::filesystem::path path, const std::string& gameKey, int schema);
  const std::filesystem::path& path() const { return path_; }
  Status status() const { return status_; }
  script::Value get(const std::string& key, const script::Value& fallback, StringInterner&) const;
  bool set(const std::string& key, const script::Value&, const StringInterner&);
  bool complete(const script::Value& result, StringInterner&);
  const std::string& error() const { return error_; }
private:
  friend class ProfileTransaction;
  bool commit(std::map<std::string, std::string>& next);
  std::string gameKey_;
  int schema_ = 0;
  struct WriterLock;
  std::shared_ptr<WriterLock> writer_;
  Status status_ = Status::Ready;
  bool flush(const std::map<std::string, std::string>& next);
  History history_;
  std::filesystem::path verified_;
  std::filesystem::path path_;
  std::map<std::string, std::string> entries_;
  std::string error_;
  std::function<void()> onWrite_;
  bool writable_ = true;
};

// A reload can evaluate several dependent writes before the candidate is valid.
class ProfileTransaction {
public:
  explicit ProfileTransaction(ProfileStore& live);
  ProfileStore& staged() { return staged_; }
  bool commit();
private:
  ProfileStore& live_;
  ProfileStore staged_;
  bool committed_ = false;
};
}
