#pragma once

#include "core/Types.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace glyph::script {

enum class AstKind : unsigned char {
  Nil,
  Bool,
  Number,
  String,
  Symbol,
  Keyword,
  List,
  Vector,
  Map,
  Constant
};

struct SourceSpan {
  std::shared_ptr<const std::string> file;
  int line = 1;
  int column = 1;
};

struct Value;
struct AstNode;
using AstPtr = std::shared_ptr<AstNode>;

enum class Form : unsigned char { Call, Def, Defn, Fn, Let, If, Cond, Case, Do, For, And, Or, Game };

struct AstNode {
  Form form = Form::Call;
  AstKind kind = AstKind::Nil;
  bool boolean = false;
  StringId id = 0;
  double number = 0.0;
  SourceSpan span;
  std::string text;
  std::shared_ptr<const Value> constant;

  std::vector<AstPtr> children;
  std::vector<std::pair<AstPtr, AstPtr>> entries;
};

} // namespace glyph::script
