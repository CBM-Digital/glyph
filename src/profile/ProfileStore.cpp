#include "profile/ProfileStore.h"
#include "script/Lexer.h"
#include "script/Parser.h"
#include "script/Error.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#elif defined(GLYPH_DESKTOP_PROFILE_LOCK)
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace glyph::profile {
namespace {
using namespace script;
Value literal(const AstPtr& node, unsigned depth = 0) {
  if (depth > 64) throw RuntimeError("profile nesting exceeds limit");
  switch (node->kind) {
    case AstKind::Nil: return Value::nil();
    case AstKind::Bool: return Value::booleanValue(node->boolean);
    case AstKind::Number:
      if (!std::isfinite(node->number)) throw RuntimeError("non-finite profile number");
      return Value::numberValue(node->number);
    case AstKind::String: return Value::stringValue(node->text);
    case AstKind::Keyword: return Value::keywordValue(node->id);
    case AstKind::Vector: {
      std::vector<Value> items;
      for (const auto& child : node->children) items.push_back(literal(child, depth + 1));
      return Value::vectorValue(std::move(items));
    }
    case AstKind::Map: {
      std::map<StringId, Value> items;
      for (const auto& [key, value] : node->entries) {
        if (key->kind != AstKind::Keyword) throw RuntimeError("profile keys must be keywords");
        if (items.contains(key->id)) throw RuntimeError("duplicate profile key");
        items[key->id] = literal(value, depth + 1);
      }
      return Value::mapValue(std::move(items));
    }
    default: throw RuntimeError("profile contains executable code");
  }
}
std::string encodeValue(const Value& value, const StringInterner& names, unsigned depth) {
  if (depth > 64) throw RuntimeError("profile nesting exceeds limit");
  std::ostringstream out;
  switch (value.kind) {
    case ValueKind::Nil: return "nil";
    case ValueKind::Bool: return value.boolean ? "true" : "false";
    case ValueKind::Number:
      if (!std::isfinite(value.number)) throw RuntimeError("non-finite profile number");
      out << std::setprecision(std::numeric_limits<double>::max_digits10) << value.number;
      return out.str();
    case ValueKind::String:
      out << '"';
      for (char c : value.text) {
        switch(c) {
          case '\\': out << "\\\\"; break;
          case '"': out << "\\\""; break;
          case '\n': out << "\\n"; break;
          case '\t': out << "\\t"; break;
          case '\r': out << "\\r"; break;
          default: out << c;
        }
      }
      out << '"'; return out.str();
    case ValueKind::Keyword: return std::string(names.resolve(value.id));
    case ValueKind::Vector:
      out << '[';
      for (const auto& v : *value.vector()) out << encodeValue(v,names,depth+1) << ' ';
      out << ']'; return out.str();
    case ValueKind::Map:
      out << '{';
      for (const auto& [key,v] : *value.map()) out << names.resolve(key) << ' ' << encodeValue(v,names,depth+1) << ' ';
      out << '}'; return out.str();
    default: throw RuntimeError("profile values must be plain data");
  }
}
bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to) {
#ifdef _WIN32
  return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
  std::error_code ec;
  std::filesystem::rename(from,to,ec);
  return !ec;
#endif
}
}
std::string encode(const script::Value& v, const StringInterner& n) { return encodeValue(v,n,0); }
script::Value decode(const std::string& text, StringInterner& names) {
  if (text.size() > 4 * 1024 * 1024) throw script::RuntimeError("profile exceeds size limit");
  script::Lexer lexer(text);
  auto tokens = lexer.lex();
  // Bound recursion before the parser constructs an AST on the WebAssembly stack.
  unsigned nesting = 0;
  for (const auto& token : tokens) {
    using enum script::TokenType;
    if (token.type == LeftParen || token.type == RightParen)
      throw script::RuntimeError("profile contains executable code");
    if ((token.type == LeftBrace || token.type == LeftBracket) && ++nesting > 65)
      throw script::RuntimeError("profile nesting exceeds limit");
    if (token.type == RightBrace || token.type == RightBracket) {
      if (!nesting) throw script::RuntimeError("unmatched profile delimiter");
      --nesting;
    }
  }
  script::Parser parser(std::move(tokens), names, "<profile>");
  const auto program = parser.parseProgram();
  if (program.size()!=1) throw script::RuntimeError("profile must contain one data value");
  return literal(program.front());
}
namespace {
namespace fs = std::filesystem;
enum class Kind { Missing, Valid, Damaged, Future };
struct Record {
  Kind kind = Kind::Damaged;
  std::map<std::string, std::string> entries;
};

Record inspectBytes(const std::string& bytes, const std::string& key, int schema) {
  try {
    StringInterner names;
    const auto root = decode(bytes, names);
    if (root.kind != ValueKind::Map) return {};
    const auto& version = root.map()->at(names.intern(":version"));
    if (version.kind != ValueKind::Number) return {};
    if (version.number > 1) return {Kind::Future, {}};
    const auto& data = root.map()->at(names.intern(":data"));
    if (version.number != 1 || data.kind != ValueKind::Map) return {};
    if (schema && data.map()->contains(names.intern(key))) {
      const auto& game = data.map()->at(names.intern(key));
      if (game.kind != ValueKind::Map) return {};
      const auto it = game.map()->find(names.intern(":schema"));
      if (it != game.map()->end()) {
        const auto& v = it->second;
        if (v.kind != ValueKind::Number) return {};
        if (v.number > schema) return {Kind::Future, {}};
        if (v.number < 1 || std::floor(v.number) != v.number) return {};
      }
    }
    Record result{Kind::Valid, {}};
    for (const auto& [id, value] : *data.map())
      result.entries[std::string(names.resolve(id))] = encode(value, names);
    return result;
  } catch (const std::exception&) { return {}; }
}

Record inspect(const fs::path& path, const std::string& key = {}, int schema = 0) {
  try {
    if (!fs::exists(path)) return {Kind::Missing, {}};
    const auto size = fs::file_size(path);
    if (size > 4 * 1024 * 1024) return {};
    std::ifstream input(path, std::ios::binary);
    std::string bytes(size, '\0');
    if (!input.read(bytes.data(), size)) return {};
    return inspectBytes(bytes, key, schema);
  } catch (const std::exception&) { return {}; }
}

bool preserve(const fs::path& file) {
  std::error_code error;
  if (!fs::exists(file, error)) return !error;
  for (unsigned i = 0; ; ++i) {
    const fs::path copy = file.string() + ".recovery" + (i ? "." + std::to_string(i) : "");
    if (fs::copy_file(file, copy, error)) return true;
    if (error != std::errc::file_exists) return false;
    std::ifstream original(file, std::ios::binary), prior(copy, std::ios::binary);
    if (original && prior && std::equal(std::istreambuf_iterator<char>(original), {},
                                        std::istreambuf_iterator<char>(prior), {})) return true;
  }
}
} // namespace

Status inspectProfile(const std::string& bytes, const std::string& key, int schema) {
  switch (inspectBytes(bytes, key, schema).kind) {
    case Kind::Valid: return Status::Ready;
    case Kind::Future: return Status::Future;
    default: return Status::Damaged;
  }
}

ProfileStore::ProfileStore(std::filesystem::path path, std::function<void()> onWrite, History history)
    : history_(history), path_(std::move(path)), onWrite_(std::move(onWrite)) {
  if (path_.empty()) return;
  auto record = inspect(path_);
  verified_ = path_;
  if (record.kind != Kind::Valid && record.kind != Kind::Future) {
    auto backup = inspect(path_.string() + ".bak");
    if (record.kind == Kind::Missing && backup.kind == Kind::Missing) { verified_.clear(); return; }
    record = std::move(backup);
    verified_ = path_.string() + ".bak";
    if (record.kind == Kind::Valid) {
      status_ = Status::Recovered;
      error_ = "Recovered progress from backup";
    }
  }
  if (record.kind != Kind::Valid) {
    writable_ = false;
    status_ = record.kind == Kind::Future ? Status::Future : Status::Damaged;
    error_ = status_ == Status::Future ? "Progress belongs to a newer release" :
                                       "Could not read progress; original file retained";
  }
  entries_ = std::move(record.entries);
}

#ifdef GLYPH_DESKTOP_PROFILE_LOCK
// Keep the sidecar inode stable across atomic replacements and process exits.
struct ProfileStore::WriterLock {
#ifdef _WIN32
  HANDLE handle = INVALID_HANDLE_VALUE;
  ~WriterLock() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
#else
  int fd = -1;
  ~WriterLock() { if (fd >= 0) close(fd); }
#endif
  bool acquire(fs::path path) {
    std::error_code ec;
    if (!path.parent_path().empty()) fs::create_directories(path.parent_path(), ec);
    if (ec) return false;
    path += ".lock";
#ifdef _WIN32
    handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle != INVALID_HANDLE_VALUE) return true;
    if (GetLastError() != ERROR_SHARING_VIOLATION) return false;
#else
    fd = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    if (flock(fd, LOCK_EX | LOCK_NB) == 0) return true;
    if (errno != EWOULDBLOCK) return false;
#endif
    throw std::runtime_error("Profile already open for writing");
  }
};
#endif

ProfileStore::ProfileStore(fs::path path, const std::string& gameKey, int schema)
    : gameKey_(gameKey), schema_(schema), history_(History::KeepPrevious), path_(std::move(path)) {
  writable_ = false;
  status_ = Status::Unavailable;
  if (path_.empty()) return;
#ifdef GLYPH_DESKTOP_PROFILE_LOCK
  writer_ = std::make_shared<WriterLock>();
  if (!writer_->acquire(path_)) return;
#endif
  const fs::path backup = path_.string() + ".bak";
  auto primary = inspect(path_, gameKey, schema);
  auto copy = inspect(backup, gameKey, schema);
  const bool fresh = primary.kind == Kind::Missing && copy.kind == Kind::Missing;
  const bool future = primary.kind == Kind::Future || copy.kind == Kind::Future;
  if (future || (!fresh && primary.kind != Kind::Valid) || copy.kind == Kind::Damaged) {
    const bool kept = preserve(path_);
    const bool keptBackup = preserve(backup);
    if (future) { status_ = Status::Future; return; }
    if (!kept || !keptBackup) return;
  }
  if (!fresh && primary.kind != Kind::Valid) {
    if (copy.kind != Kind::Valid) { status_ = Status::Damaged; return; }
    const fs::path temp = path_.string() + ".restore.tmp";
    std::error_code ec;
    if (!fs::copy_file(backup, temp, fs::copy_options::overwrite_existing, ec) ||
        !replaceFile(temp, path_)) return;
    primary = std::move(copy);
    status_ = Status::Recovered;
  } else {
    status_ = Status::Ready;
  }
  if (!fresh) verified_ = path_;
  entries_ = std::move(primary.entries);
  writable_ = true;
}

script::Value ProfileStore::get(const std::string& key, const script::Value& fallback, StringInterner& names) const {
  auto found=entries_.find(key);
  return found==entries_.end() ? fallback : decode(found->second,names);
}
bool ProfileStore::set(const std::string& key,const script::Value& value,const StringInterner& names) {
  if (key.empty() || key.front()!=':' || key.size()>128) throw script::RuntimeError("profile key must be a keyword");
  if (!writable_) return false;
  std::string data;
  try {
    data = encode(value, names);
    if (data.size() > 1024 * 1024) throw script::RuntimeError("profile value exceeds size limit");
  } catch (const script::RuntimeError& error) {
    if (history_ != History::KeepPrevious) throw;
    error_ = error.what();
    return false;
  }
  const auto current = entries_.find(key);
  if (current != entries_.end() && current->second == data) return true;
  auto next = entries_;
  next[key] = std::move(data);
  return commit(next);
}

ProfileTransaction::ProfileTransaction(ProfileStore& live) : live_(live) {
  staged_.entries_ = live.entries_;
  staged_.history_ = live.history_;
  staged_.status_ = live.status_;
  staged_.writable_ = live.writable_;
  staged_.gameKey_ = live.gameKey_;
  staged_.schema_ = live.schema_;
}

bool ProfileTransaction::commit() {
  if (!committed_) committed_ = staged_.entries_ == live_.entries_ || live_.commit(staged_.entries_);
  return committed_;
}

bool ProfileStore::commit(std::map<std::string, std::string>& next) {
  if (!path_.empty() && !flush(next)) return false;
  entries_.swap(next);
  if (!path_.empty() && onWrite_) {
    try { onWrite_(); }
    catch (const std::exception&) { error_ = "Progress committed but notification failed"; }
  }
  return true;
}

bool ProfileStore::flush(const std::map<std::string, std::string>& next) {
  namespace fs = std::filesystem;
  const fs::path staged = path_.string() + ".previous.tmp";
  const bool retain = history_ == History::KeepPrevious && !verified_.empty();
  bool committed = false;
  try {
    if (!path_.parent_path().empty()) fs::create_directories(path_.parent_path());
    std::ostringstream contents;
    contents << "{:version 1 :data {";
    for (const auto& [key, value] : next) contents << key << ' ' << value << '\n';
    contents << "}}\n";
    const auto bytes = contents.str();
    if (bytes.size() > 4 * 1024 * 1024) throw std::runtime_error("profile exceeds size limit");
    // Check exactly what a restart will read, including the two wrapper maps.
    if (inspectBytes(bytes, gameKey_, schema_).kind != Kind::Valid) {
      error_ = "Progress does not match the profile format or supported schema";
      return false;
    }
    const auto publish = [&](const fs::path& target) {
      const fs::path temp = target.string() + ".tmp";
      std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
      stream << bytes;
      stream.close();
      return stream.good() && replaceFile(temp, target);
    };
    if (retain) fs::copy_file(verified_, staged, fs::copy_options::overwrite_existing);
    if (!publish(path_)) throw std::runtime_error("atomic replacement failed");
    // The primary rename commits the transaction. A secondary failure must
    // never tell a caller to repeat an already committed debit.
    committed = true;
    verified_ = path_;
    const bool savedPrevious = !retain || replaceFile(staged, path_.string() + ".previous");
    const bool savedBackup = publish(path_.string() + ".bak");
    error_ = savedBackup && savedPrevious ? "" : "Progress saved but recovery copy failed";
  } catch (const std::exception&) {
    error_ = committed ? "Progress saved but recovery copy failed" : "Progress could not be saved";
  }
  return committed;
}
bool ProfileStore::complete(const script::Value& result,StringInterner& names) {
  using namespace script;
  if(result.kind!=ValueKind::Map) throw RuntimeError("arcade/complete requires a result map");
  const auto field=[&](const Value& v,const char* k,Value fallback){ auto it=v.map()->find(names.intern(k)); return it==v.map()->end()?fallback:it->second; };
  const auto game=field(result,":game",Value::nil());
  const auto score=field(result,":score",Value::numberValue(0));
  const auto medals=field(result,":medals",Value::numberValue(0));
  if(game.kind!=ValueKind::Keyword || score.kind!=ValueKind::Number || medals.kind!=ValueKind::Number || !std::isfinite(score.number) || !std::isfinite(medals.number)) throw RuntimeError("invalid arcade result");
  const std::string key=std::string(names.resolve(game.id))+"-record";
  auto previous=get(key,Value::mapValue({}),names);
  if(previous.kind!=ValueKind::Map) previous=Value::mapValue({});
  const auto best=field(previous,":score",Value::numberValue(0));
  const auto medal=field(previous,":medals",Value::numberValue(0));
  auto record=*result.map();
  record[names.intern(":score")]=Value::numberValue(std::max(score.number,best.kind==ValueKind::Number?best.number:0));
  record[names.intern(":medals")]=Value::numberValue(std::max(medals.number,medal.kind==ValueKind::Number?medal.number:0));
  return set(key,Value::mapValue(std::move(record)),names);
}
}
