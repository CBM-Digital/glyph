#include "render/GridLine.h"
#include "render/RenderCompiler.h"

#include "script/Error.h"

#include <cmath>
#include <string>

namespace glyph::render {
namespace {

// Keep closures and transient handles out of retained commands. Bound traversal
// even when a small shared vector is repeated recursively in a larger value.
bool validCaptureTag(const script::Value& v, unsigned depth, unsigned& remaining) {
  using Kind = script::ValueKind;
  if (!remaining || depth > 16) return false;
  --remaining;
  switch (v.kind) {
  case Kind::Nil: case Kind::Bool: case Kind::Keyword: return true;
  case Kind::Number: return std::isfinite(v.number);
  case Kind::String: return v.text.size() <= 4096;
  case Kind::Vector:
    for (const auto& item : *v.vector())
      if (!validCaptureTag(item, depth + 1, remaining)) return false;
    return true;
  case Kind::Map:
    for (const auto& entry : *v.map())
      if (!validCaptureTag(entry.second, depth + 1, remaining)) return false;
    return true;
  default: return false;
  }
}

const std::vector<script::Value>& emptyChildren() {
  static const std::vector<script::Value> empty;
  return empty;
}

} // namespace

RenderCompiler::RenderCompiler(StringInterner& interner, const assets::AssetManager* assets)
    : interner_(interner), assets_(assets) {}

std::vector<DrawCommand> RenderCompiler::compile(const script::Value& root) const {
  std::vector<DrawCommand> commands;
  compileInto(root, commands);
  return commands;
}

bool RenderCompiler::compileFrame(const script::Value& root, FrameCommands& frame,
                                  const std::shared_ptr<script::Env>& generation) const {
  // A fresh view result with no other owner cannot recur. Requiring a
  // live owner on both sides also excludes recycled object addresses.
  const bool retained = generation && root.kind == script::ValueKind::Map && root.object_.use_count() > 1;
  if (retained && frame.group_.lock() == root.object_ && frame.generation_.lock() == generation)
    return true;

  auto& next = frame.spare_;
  try {
    compileInto(root, next);
    frame.front_.swap(next);
  } catch (...) {
    std::vector<DrawCommand>().swap(next);
    throw;
  }
  frame.group_.reset();
  frame.generation_.reset();
  // Only whole groups have a known empty outer transform/filter stack.
  // Local commands survive renderer reset. Resolve all assets, transient
  // images and capture boundaries afresh, even under a retained parent.
  if (retained && frame.front_.capacity() <= FrameCommands::idleLimit &&
      interner_.resolve(keywordField(root, ":node")) == ":group") {
    bool safe = true;
    for (const auto& cmd : frame.front_) {
      using Type = DrawCommandType;
      if (cmd.type == Type::Sprite || cmd.type == Type::Text || cmd.type == Type::DrawImage ||
          cmd.type == Type::CaptureBoundary || cmd.color.capacity() > 64) {
        safe = false;
        break;
      }
    }
    if (safe) {
      frame.group_ = root.object_;
      frame.generation_ = generation;
    }
  }
  next.clear();
  if (frame.front_.size() <= FrameCommands::idleLimit && next.capacity() > FrameCommands::idleLimit)
    std::vector<DrawCommand>().swap(next);
  return false;
}

void RenderCompiler::compileInto(const script::Value& root, std::vector<DrawCommand>& commands) const {
  Traversal traversal;
  compileNode(root, commands, traversal, 0, false);
  using Type = DrawCommandType;
  bool boundary = false, cleared = false;
  int depth = 0;
  for (const auto& cmd : commands) {
    if (cmd.type == Type::BeginLighting || cmd.type == Type::PushCamera || cmd.type == Type::PushTransform) ++depth;
    if (cmd.type == Type::EndLighting || cmd.type == Type::PopCamera || cmd.type == Type::PopTransform) --depth;
    if (cmd.type == Type::Clear) cleared = true;
    if (cmd.type == Type::CaptureBoundary) {
      if (boundary || depth || !cleared) fail("capture-boundary requires a cleared world and closed groups, once per view");
      boundary = true;
    }
  }
}

void RenderCompiler::compileNode(const script::Value& node, std::vector<DrawCommand>& commands,
                                 Traversal& traversal, unsigned depth, bool inLighting) const {
  if (depth >= 128) fail("render depth limit exceeded");
  if (!traversal.remaining) fail("render node limit exceeded");
  --traversal.remaining;
  if (node.kind == script::ValueKind::Nil) {
    return;
  }
  if (node.kind == script::ValueKind::Vector) {
    for (const auto& child : *node.vector()) {
      compileNode(child, commands, traversal, depth + 1, inLighting);
    }
    return;
  }
  if (node.kind != script::ValueKind::Map) {
    fail("render node must be nil, vector, or map");
  }
  compileNodeMap(node, commands, traversal, depth, inLighting);
}

void RenderCompiler::compileNodeMap(const script::Value& node, std::vector<DrawCommand>& commands,
                                 Traversal& traversal, unsigned depth, bool inLighting) const {
  const auto* tag = get(node, ":node");
  if (!tag || tag->kind != script::ValueKind::Keyword) fail("unknown render node type");
  const auto type = interner_.resolve(tag->id);
  if (type == ":empty") {
    return;
  }
  if (type == ":capture-boundary") {
    DrawCommand boundary{.type = DrawCommandType::CaptureBoundary};
    if (const auto* tag = get(node, ":tag"); tag && tag->kind != script::ValueKind::Nil) {
      unsigned remaining = 1024;
      if (!validCaptureTag(*tag, 0, remaining)) fail("capture tag requires small plain data");
      boundary.captureTag = std::make_shared<const script::Value>(*tag);
    }
    commands.push_back(std::move(boundary));
    return;
  }
  if (type == ":draw-image") {
    const auto* handle = get(node, ":handle");
    const double scale = numberField(node, ":scale", 1);
    if (!std::isfinite(scale) || scale <= 0) fail("draw-image requires positive scale");
    commands.push_back(DrawCommand{.type = DrawCommandType::DrawImage,
                                   .x = numberField(node, ":x", 0), .y = numberField(node, ":y", 0),
                                   .scale = scale,
                                   .handle = handle ? handle->image() : nullptr});
    return;
  }
  if (type == ":lighting") {
    if (inLighting) fail("lighting groups cannot nest");
    DrawCommand begin;
    begin.type = DrawCommandType::BeginLighting;
    begin.pixelAligned = boolField(node, ":pixel-aligned", false);
    begin.color = stringField(node, ":ambient", "#555");
    begin.filter = ColorFilter::fromOptions(begin.color, 0, 1, 0);
    commands.push_back(begin);
    for (const auto& child : childrenField(node)) compileNode(child, commands, traversal, depth + 1, true);
    commands.push_back(DrawCommand{.type = DrawCommandType::EndLighting});
    return;
  }
  if (type == ":point-light" || type == ":glow") {
    const bool point = type == ":point-light";
    if (point && !inLighting) fail("point-light requires lighting");
    DrawCommand light;
    light.type = point ? DrawCommandType::PointLight : DrawCommandType::Glow;
    if (!point) light.pixelAligned = boolField(node, ":pixel-aligned", false);
    light.x = numberField(node, ":x");
    light.y = numberField(node, ":y");
    light.r = numberField(node, ":radius");
    light.intensity = numberField(node, ":intensity", 1);
    light.color = stringField(node, ":color", "#fff");
    ColorFilter::fromOptions(light.color, 0, 1, 0);
    if (!std::isfinite(light.x) || !std::isfinite(light.y) || !std::isfinite(light.r) ||
        light.r <= 0 || !std::isfinite(light.intensity) || light.intensity < 0 || light.intensity > 1)
      fail("lights require finite coordinates, positive radius and intensity in [0,1]");
    if (light.intensity > 0) commands.push_back(light);
    return;
  }
  if (type == ":color-filter") {
    const auto filter = ColorFilter::fromOptions(stringField(node, ":tint", "#fff"),
        numberField(node, ":hue", 0), numberField(node, ":contrast", 1),
        numberField(node, ":brightness", 0));
    const auto first = commands.size();
    for (const auto& child : childrenField(node)) compileNode(child, commands, traversal, depth + 1, inLighting);
    for (auto i = first; i < commands.size(); ++i)
      commands[i].filter = filter.after(commands[i].filter);
    return;
  }
  if (type == ":group" || type == ":layer") {
    for (const auto& child : childrenField(node)) {
      compileNode(child, commands, traversal, depth + 1, inLighting);
    }
    return;
  }
  if (type == ":clear") {
    commands.push_back(compileClear(node));
    return;
  }
  if (type == ":rect") {
    commands.push_back(compileRect(node));
    return;
  }
  if (type == ":circle") {
    commands.push_back(compileCircle(node));
    return;
  }
  if (type == ":line") {
    commands.push_back(compileLine(node));
    return;
  }
  if (type == ":sprite") {
    commands.push_back(compileSprite(node));
    return;
  }
  if (type == ":text") {
    commands.push_back(compileText(node));
    return;
  }
  if (type == ":camera") {
    commands.push_back(compileCamera(node));
    for (const auto& child : childrenField(node)) {
      compileNode(child, commands, traversal, depth + 1, inLighting);
    }
    commands.push_back(DrawCommand{.type = DrawCommandType::PopCamera});
    return;
  }
  if (type == ":transform") {
    commands.push_back(compileTransform(node));
    for (const auto& child : childrenField(node)) {
      compileNode(child, commands, traversal, depth + 1, inLighting);
    }
    commands.push_back(DrawCommand{.type = DrawCommandType::PopTransform});
    return;
  }

  fail("unknown render node type");
}

DrawCommand RenderCompiler::compileClear(const script::Value& node) const {
  DrawCommand command;
  command.type = DrawCommandType::Clear;
  command.color = stringField(node, ":color", "#000");
  return command;
}

DrawCommand RenderCompiler::compileRect(const script::Value& node) const {
  DrawCommand command;
  command.type = DrawCommandType::Rect;
  command.x = numberField(node, ":x");
  command.y = numberField(node, ":y");
  command.w = numberField(node, ":w");
  command.h = numberField(node, ":h");
  command.color = stringField(node, ":color", "#fff");
  return command;
}

DrawCommand RenderCompiler::compileCircle(const script::Value& node) const {
  DrawCommand command;
  command.type = DrawCommandType::Circle;
  command.x = numberField(node, ":x");
  command.y = numberField(node, ":y");
  command.r = numberField(node, ":r");
  command.color = stringField(node, ":color", "#fff");
  return command;
}

DrawCommand RenderCompiler::compileLine(const script::Value& node) const {
  DrawCommand command;
  command.type = DrawCommandType::Line;
  const script::Value* from = get(node, ":from");
  const script::Value* angle = get(node, ":angle");
  const script::Value* length = get(node, ":length");
  if (from && angle && length) {
    if (from->kind != script::ValueKind::Vector || from->vector()->size() < 2 ||
        (*from->vector())[0].kind != script::ValueKind::Number ||
        (*from->vector())[1].kind != script::ValueKind::Number ||
        angle->kind != script::ValueKind::Number || length->kind != script::ValueKind::Number) {
      fail("line :from/:angle/:length fields are malformed");
    }
    command.x1 = (*from->vector())[0].number;
    command.y1 = (*from->vector())[1].number;
    const double radians = angle->number * 3.14159265358979323846 / 180.0;
    command.x2 = command.x1 + std::cos(radians) * length->number;
    command.y2 = command.y1 + std::sin(radians) * length->number;
  } else {
    command.x1 = numberField(node, ":x1");
    command.y1 = numberField(node, ":y1");
    command.x2 = numberField(node, ":x2");
    command.y2 = numberField(node, ":y2");
  }
  command.width = numberField(node, ":width", 1.0);
  if (get(node, ":grid")) {
    command.grid = numberField(node, ":grid");
    if (!GridLine{}.prepare(command))
      fail("line :grid requires positive finite spacing and width, coordinates within 2^30 cells and at most 65536 samples");
  }
  command.color = stringField(node, ":color", "#fff");
  return command;
}

DrawCommand RenderCompiler::compileSprite(const script::Value& node) const {
  DrawCommand command;
  command.type = DrawCommandType::Sprite;
  command.image = keywordField(node, ":image");
  if (assets_) {
    command.asset = assets_->texture(command.image);
    if (command.asset.id == 0) {
      fail("sprite references an unknown texture asset");
    }
  }
  command.frame = keywordField(node, ":frame", 0);
  if (const script::Value* source = get(node, ":src")) {
    if (source->kind == script::ValueKind::Vector) {
      command.sourceRect = sourceRectField(*source, ":src");
      command.hasSourceRect = true;
    } else if (source->kind == script::ValueKind::Keyword) {
      if (!assets_) {
        fail("sprite :src named atlas frames require an asset manifest");
      }
      const assets::SourceRect* frame = assets_->frame(command.image, source->id);
      if (!frame) {
        fail("sprite :src references an unknown atlas frame");
      }
      command.sourceRect = *frame;
      command.hasSourceRect = true;
    } else {
      fail("sprite :src must be [x y w h] or an atlas frame keyword");
    }
  }
  if (assets_ && !command.hasSourceRect && command.frame != 0) {
    if (const auto* asset = assets_->info(command.image); asset && asset->atlas) {
      const auto* frame = assets_->frame(command.image, command.frame);
      if (!frame) fail("sprite :frame references an unknown atlas frame");
      command.sourceRect = *frame;
      command.hasSourceRect = true;
    }
  }
  if (assets_ && !command.hasSourceRect && command.frame == 0) {
    if (const auto* asset = assets_->info(command.image); asset && asset->atlas && !asset->allowFullDraw) {
      fail("sprite references an atlas texture without :src or :frame");
    }
  }
  command.x = numberField(node, ":x");
  command.y = numberField(node, ":y");
  command.scale = numberField(node, ":scale", 1.0);
  command.rotation = numberField(node, ":rotation", 0.0);
  if (get(node, ":origin")) {
    const auto origin = anchorField(node, ":origin", {0.0, 0.0});
    command.originX = origin.first;
    command.originY = origin.second;
    command.hasOrigin = true;
  }
  if (get(node, ":pivot")) {
    const auto pivot = anchorField(node, ":pivot", {0.5, 0.5});
    command.pivotX = pivot.first;
    command.pivotY = pivot.second;
    command.hasPivot = true;
  }
  command.flipX = boolField(node, ":flip-x", false);
  command.flipY = boolField(node, ":flip-y", false);
  command.color = stringField(node, ":color", "#fff");
  return command;
}

DrawCommand RenderCompiler::compileText(const script::Value& node) const {
  DrawCommand command;
  command.type = DrawCommandType::Text;
  command.text = stringField(node, ":value");
  command.font = keywordField(node, ":font", 0);
  if (assets_ && command.font != 0) {
    command.asset = assets_->font(command.font);
    if (command.asset.id == 0) {
      fail("text references an unknown font asset");
    }
  }
  command.x = numberField(node, ":x");
  command.y = numberField(node, ":y");
  command.scale = numberField(node, ":size", 16.0);
  if (!std::isfinite(command.scale) || command.scale <= 0 || command.scale > 512)
    fail("text size must be positive and at most 512");
  command.color = stringField(node, ":color", "#fff");
  return command;
}

DrawCommand RenderCompiler::compileCamera(const script::Value& node) const {
  DrawCommand command;
  command.type = DrawCommandType::PushCamera;
  command.x = numberField(node, ":x", 0.0);
  command.y = numberField(node, ":y", 0.0);
  command.zoom = numberField(node, ":zoom", 1.0);
  return command;
}

DrawCommand RenderCompiler::compileTransform(const script::Value& node) const {
  DrawCommand command;
  command.type = DrawCommandType::PushTransform;
  command.x = numberField(node, ":x", 0.0);
  command.y = numberField(node, ":y", 0.0);
  command.rotation = numberField(node, ":rotation", 0.0);
  command.scale = numberField(node, ":scale", 1.0);
  return command;
}

const script::Value* RenderCompiler::get(const script::Value& map, std::string_view key) const {
  if (map.kind != script::ValueKind::Map) {
    return nullptr;
  }
  return map.field(interner_.intern(key));
}

double RenderCompiler::numberField(const script::Value& map, std::string_view key) const {
  const script::Value* value = get(map, key);
  if (!value || value->kind != script::ValueKind::Number) {
    fail(std::string("missing numeric render field ") + std::string(key));
  }
  return value->number;
}

double RenderCompiler::numberField(const script::Value& map, std::string_view key, double fallback) const {
  const script::Value* value = get(map, key);
  if (!value) {
    return fallback;
  }
  if (value->kind != script::ValueKind::Number) {
    fail(std::string("render field must be numeric ") + std::string(key));
  }
  return value->number;
}

bool RenderCompiler::boolField(const script::Value& map, std::string_view key, bool fallback) const {
  const script::Value* value = get(map, key);
  if (!value) {
    return fallback;
  }
  if (value->kind != script::ValueKind::Bool) {
    fail(std::string("render field must be boolean ") + std::string(key));
  }
  return value->boolean;
}

std::pair<double, double> RenderCompiler::anchorField(const script::Value& map, std::string_view key,
                                                      std::pair<double, double> fallback) const {
  const script::Value* value = get(map, key);
  if (!value) {
    return fallback;
  }
  if (value->kind == script::ValueKind::Vector && value->vector()->size() == 2 &&
      (*value->vector())[0].kind == script::ValueKind::Number &&
      (*value->vector())[1].kind == script::ValueKind::Number) {
    return {(*value->vector())[0].number, (*value->vector())[1].number};
  }
  if (value->kind == script::ValueKind::Keyword) {
    const auto name = interner_.resolve(value->id);
    if (name == ":top-left") {
      return {0.0, 0.0};
    }
    if (name == ":top" || name == ":top-center") {
      return {0.5, 0.0};
    }
    if (name == ":top-right") {
      return {1.0, 0.0};
    }
    if (name == ":left" || name == ":center-left") {
      return {0.0, 0.5};
    }
    if (name == ":center") {
      return {0.5, 0.5};
    }
    if (name == ":right" || name == ":center-right") {
      return {1.0, 0.5};
    }
    if (name == ":bottom-left") {
      return {0.0, 1.0};
    }
    if (name == ":bottom" || name == ":bottom-center") {
      return {0.5, 1.0};
    }
    if (name == ":bottom-right") {
      return {1.0, 1.0};
    }
  }
  fail(std::string("render field must be anchor keyword or [x y] ") + std::string(key));
}

assets::SourceRect RenderCompiler::sourceRectField(const script::Value& value, std::string_view key) const {
  if (value.kind != script::ValueKind::Vector || value.vector()->size() != 4) {
    fail(std::string("render field must be source rect ") + std::string(key));
  }
  assets::SourceRect rect;
  for (std::size_t i = 0; i < 4; ++i) {
    const script::Value& item = (*value.vector())[i];
    if (item.kind != script::ValueKind::Number || std::floor(item.number) != item.number) {
      fail(std::string("source rect values must be integers ") + std::string(key));
    }
    const int number = static_cast<int>(item.number);
    if (i == 0) {
      rect.x = number;
    } else if (i == 1) {
      rect.y = number;
    } else if (i == 2) {
      rect.w = number;
    } else {
      rect.h = number;
    }
  }
  if (rect.x < 0 || rect.y < 0 || rect.w <= 0 || rect.h <= 0) {
    fail(std::string("source rect x/y must be non-negative and width/height positive ") +
         std::string(key));
  }
  return rect;
}

StringId RenderCompiler::keywordField(const script::Value& map, std::string_view key, StringId fallback) const {
  const script::Value* value = get(map, key);
  if (!value) {
    return fallback;
  }
  if (value->kind != script::ValueKind::Keyword) {
    fail(std::string("render field must be keyword ") + std::string(key));
  }
  return value->id;
}

std::string RenderCompiler::stringField(const script::Value& map, std::string_view key,
                                        std::string fallback) const {
  const script::Value* value = get(map, key);
  if (!value) {
    return fallback;
  }
  if (value->kind == script::ValueKind::String) {
    return value->text;
  }
  if (value->kind == script::ValueKind::Keyword) {
    return std::string(interner_.resolve(value->id));
  }
  if (value->kind == script::ValueKind::Number || value->kind == script::ValueKind::Bool ||
      value->kind == script::ValueKind::Nil) {
    return valueToString(*value, interner_);
  }
  fail(std::string("render field must be printable ") + std::string(key));
}

const std::vector<script::Value>& RenderCompiler::childrenField(const script::Value& map) const {
  const script::Value* value = get(map, ":children");
  if (!value) {
    return emptyChildren();
  }
  if (value->kind != script::ValueKind::Vector) {
    fail("render children field must be a vector");
  }
  return *value->vector();
}


void RenderCompiler::fail(std::string_view message) const {
  throw script::RuntimeError(std::string(message));
}

} // namespace glyph::render
