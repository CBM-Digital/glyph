#include "script/Parser.h"

#include "script/Error.h"
#include "script/Value.h"

#include <optional>

#include <sstream>
#include <utility>

namespace glyph::script {

Parser::Parser(std::vector<Token> tokens, StringInterner& interner, std::string file)
    : tokens_(std::move(tokens)), interner_(interner), file_(std::make_shared<const std::string>(std::move(file))) {}

std::vector<AstPtr> Parser::parseProgram() {
  std::vector<AstPtr> expressions;
  while (!atEnd()) {
    expressions.push_back(parseExpression());
  }
  return expressions;
}

bool Parser::atEnd() const { return peek().type == TokenType::End; }

const Token& Parser::peek() const { return tokens_[current_]; }

const Token& Parser::previous() const { return tokens_[current_ - 1]; }

const Token& Parser::advance() {
  if (!atEnd()) {
    ++current_;
  }
  return previous();
}

bool Parser::check(TokenType type) const {
  if (atEnd()) {
    return false;
  }
  return peek().type == type;
}

bool Parser::match(TokenType type) {
  if (!check(type)) {
    return false;
  }
  advance();
  return true;
}

const Token& Parser::consume(TokenType type, const std::string& message) {
  if (check(type)) {
    return advance();
  }

  std::ostringstream out;
  out << message << " at " << *file_ << ":" << peek().line << ":" << peek().column;
  throw ParseError(out.str());
}

AstPtr Parser::parseExpression() {
  if (depth_ >= 128) throw ParseError("expression nesting limit exceeded in " + *file_);
  ++depth_;
  struct Exit { unsigned& depth; ~Exit() { --depth; } } exit{depth_};
  const Token& token = advance();
  switch (token.type) {
  case TokenType::Number: {
    auto out = node(AstKind::Number, token);
    out->number = token.number;
    return out;
  }
  case TokenType::String: {
    auto out = node(AstKind::String, token);
    out->text = token.text;
    return out;
  }
  case TokenType::Keyword: {
    auto out = node(AstKind::Keyword, token);
    out->id = interner_.intern(token.text);
    return out;
  }
  case TokenType::Symbol:
    if (token.text == "nil") {
      return node(AstKind::Nil, token);
    }
    if (token.text == "true" || token.text == "false") {
      auto out = node(AstKind::Bool, token);
      out->boolean = token.text == "true";
      return out;
    }
    {
      auto out = node(AstKind::Symbol, token);
      out->id = interner_.intern(token.text);
      return out;
    }
  case TokenType::LeftParen:
    return parseList(token);
  case TokenType::LeftBracket:
    return parseVector(token);
  case TokenType::LeftBrace:
    return parseMap(token);
  default:
    break;
  }

  std::ostringstream out;
  out << "unexpected token at " << *file_ << ":" << token.line << ":" << token.column;
  throw ParseError(out.str());
}

namespace {
// Fold only immutable data in expression positions. In particular, never
// interpret parameter lists or let/for binding vectors as literal values.
std::optional<Value> literalData(const AstNode& node) {
  switch (node.kind) {
  case AstKind::Nil: return Value::nil();
  case AstKind::Bool: return Value::booleanValue(node.boolean);
  case AstKind::Number: return Value::numberValue(node.number);
  case AstKind::String: return Value::stringValue(node.text);
  case AstKind::Keyword: return Value::keywordValue(node.id);
  case AstKind::Vector: {
    Value::Vector items;
    items.reserve(node.children.size());
    for (const auto& child : node.children) {
      auto item = literalData(*child);
      if (!item) return std::nullopt;
      items.push_back(std::move(*item));
    }
    return Value::vectorValue(std::move(items));
  }
  case AstKind::Map: {
    Value::Map fields;
    for (const auto& [key, child] : node.entries) {
      if (key->kind != AstKind::Keyword) return std::nullopt;
      auto item = literalData(*child);
      if (!item) return std::nullopt;
      fields.insert_or_assign(key->id, std::move(*item));
    }
    return Value::mapValue(std::move(fields));
  }
  default: return std::nullopt;
  }
}

void foldCollection(AstPtr& expression) {
  if (expression->kind != AstKind::Map && expression->kind != AstKind::Vector) return;
  if (auto value = literalData(*expression)) {
    auto folded = std::make_shared<AstNode>();
    folded->kind = AstKind::Constant;
    folded->span = expression->span;
    folded->constant = std::make_shared<Value>(std::move(*value));
    expression = std::move(folded);
  }
}
} // namespace

AstPtr Parser::parseList(const Token& start) {
  auto out = node(AstKind::List, start);
  while (!check(TokenType::RightParen)) {
    if (atEnd()) {
      throw ParseError("unterminated list at " + *file_ + ":" + std::to_string(start.line) +
                       ":" + std::to_string(start.column));
    }
    if (out->children.size() >= 65536) throw ParseError("form size limit exceeded");
    out->children.push_back(parseExpression());
  }
  consume(TokenType::RightParen, "expected ')'");
  if (!out->children.empty() && out->children.front()->kind == AstKind::Symbol) {
    const auto name = interner_.resolve(out->children.front()->id);
    if (name == "def") out->form = Form::Def;
    else if (name == "defn") out->form = Form::Defn;
    else if (name == "fn") out->form = Form::Fn;
    else if (name == "let") out->form = Form::Let;
    else if (name == "if") out->form = Form::If;
    else if (name == "cond") out->form = Form::Cond;
    else if (name == "case") out->form = Form::Case;
    else if (name == "do") out->form = Form::Do;
    else if (name == "for") out->form = Form::For;
    else if (name == "and") out->form = Form::And;
    else if (name == "or") out->form = Form::Or;
    else if (name == "game") out->form = Form::Game;

    if ((out->form == Form::Def && out->children.size() == 3) ||
        (out->form == Form::Defn && out->children.size() >= 4) ||
        (out->form == Form::Fn && out->children.size() >= 3))
      foldCollection(out->children.back());
  }
  return out;
}

AstPtr Parser::parseVector(const Token& start) {
  auto out = node(AstKind::Vector, start);
  while (!check(TokenType::RightBracket)) {
    if (atEnd()) {
      throw ParseError("unterminated vector at " + *file_ + ":" + std::to_string(start.line) +
                       ":" + std::to_string(start.column));
    }
    if (out->children.size() >= 65536) throw ParseError("form size limit exceeded");
    out->children.push_back(parseExpression());
  }
  consume(TokenType::RightBracket, "expected ']'");
  return out;
}

AstPtr Parser::parseMap(const Token& start) {
  auto out = node(AstKind::Map, start);
  while (!check(TokenType::RightBrace)) {
    if (atEnd()) {
      throw ParseError("unterminated map at " + *file_ + ":" + std::to_string(start.line) +
                       ":" + std::to_string(start.column));
    }
    if (out->entries.size() >= 65536) throw ParseError("map size limit exceeded");
    auto key = parseExpression();
    if (check(TokenType::RightBrace)) {
      throw ParseError("map literal has an odd number of forms at " + *file_ + ":" + std::to_string(start.line) +
                       ":" + std::to_string(start.column));
    }
    auto value = parseExpression();
    out->entries.emplace_back(key, value);
  }
  consume(TokenType::RightBrace, "expected '}'");
  return out;
}

AstPtr Parser::node(AstKind kind, const Token& token) const {
  auto out = std::make_shared<AstNode>();
  out->kind = kind;
  out->span.file = file_;
  out->span.line = token.line;
  out->span.column = token.column;
  return out;
}

} // namespace glyph::script
