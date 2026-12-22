#include "render/RenderCompiler.h"
#include "render/Renderer.h"
#include "script/Error.h"
#include "script/VM.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void requireNumber(double actual, double expected, const std::string& message) {
  require(std::fabs(actual - expected) < 0.000001, message);
}

void testRenderMapSemantics() {
  using namespace glyph::script;
  VM vm;
  glyph::render::RenderCompiler compiler(vm.interner());
  auto handle = std::make_shared<ImageHandle>();
  auto key = Value::keywordValue(vm.interner().intern(":image"));
  auto node = Value::renderMap(vm.interner().intern(":node"), vm.interner().intern(":rect"),
                               {key, Value::imageValue(handle), key, Value::nil()});
  require(handle.use_count() == 1, "overridden fields release image handles");
  require(vm.evalSource("(:x (rect :x 1 :x 9))").number == 9, "last duplicate option wins");
  auto rect = vm.evalSource(R"(
    (def r (rect :y 2 :x 9 :w 3 :h 4 :color "#fff"))
  )");
  glyph::render::FrameCommands frames;
  compiler.compileFrame(rect, frames);
  try {
    compiler.compileFrame(Value::vectorValue({rect, Value::numberValue(3)}), frames);
    require(false, "partial compile should fail");
  } catch (const RuntimeError&) {}
  require(frames.current().size() == 1 && frames.current()[0].x == 9, "failure preserves published frame");
  auto spike = Value::vectorValue(Value::Vector(8192, rect));
  for (int i = 0; i < 3; ++i) compiler.compileFrame(spike, frames);
  for (int i = 0; i < 4; ++i) {
    compiler.compileFrame(rect, frames);
    if (i >= 2) require(frames.current().capacity() <= frames.idleLimit, "discard oversized buffers");
  }
  require(compiler.compile(rect).front().x == 9, "flat render field lookup");
  require(vm.evalSource(R"(
    (and (= (:x r) 9) (= (count r) 6)
         (= r {:node :rect :x 9 :y 2 :w 3 :h 4 :color "#fff"})
         (= (:x (assoc r :x 5)) 5) (= (:x r) 9))
  )").boolean, "render records retain map semantics");
  auto copy = vm.evalSource("r");
  require(copy.map() == rect.map(), "aliases share one materialized map");
  require(compiler.compile(copy).front().x == 9, "materialization does not change rendering");
  const auto owners = vm.globals().use_count();
  require(vm.evalSource("(let [x 42 r (rect :reader (fn [] x))] ((:reader r)))").number == 42,
          "render fields can still capture lexical bindings");
  require(vm.globals().use_count() == owners, "render fields release local functions");
}

void testGridLines() {
  glyph::script::VM vm;
  glyph::render::RenderCompiler compiler(vm.interner());
  auto lines = compiler.compile(vm.evalSource(R"(
    (group (line :from [1 2] :angle 0 :length 4 :grid 0.5)
           (line :x1 0 :y1 0 :x2 2 :y2 3 :grid 1)
           (line :from [1 2] :angle 90 :length 4)
           (line :x1 0 :y1 0 :x2 2 :y2 3)))"));
  require(lines.size() == 4 && lines[0].grid == 0.5 && lines[0].x2 == 5 &&
          lines[1].grid == 1 && lines[2].grid == 0 && lines[3].grid == 0,
          "one command per line, grid opt-in");
  for (std::string value : {"0", "-1", "nil", "true", "0.00000000001", "(* 1e200 1e200)"}) {
    auto line = vm.evalSource("(line :x1 0 :y1 0 :x2 2 :y2 3 :grid " + value + ")");
    try {
      compiler.compile(line);
      require(false, "accepted invalid grid " + value);
    } catch (const glyph::script::RuntimeError&) {}
  }
  for (std::string fields : {":x2 65536", ":x2 1e200", ":width -1", ":width 0"}) {
    auto line = vm.evalSource("(line :grid 1 :x1 0 :y1 0 :x2 0 :y2 0 " + fields + ")");
    try {
      compiler.compile(line);
      require(false, "accepted out-of-range stroke " + fields);
    } catch (const glyph::script::RuntimeError&) {}
  }
}

void testRenderLimits() {
  using glyph::script::Value;
  glyph::script::VM vm;
  glyph::render::RenderCompiler compiler(vm.interner());
  try {
    compiler.compile(vm.evalSource(R"((text :value "huge" :x 0 :y 0 :size 100000))"));
    require(false, "reject oversized font");
  } catch (const glyph::script::RuntimeError& error) {
    require(std::string(error.what()).find("text size") != std::string::npos, error.what());
  }
  for (bool deep : {true, false}) {
    auto tree = Value::nil();
    for (int i = 0; i < (deep ? 130 : 15); ++i)
      tree = deep ? Value::vectorValue({tree}) : Value::vectorValue({tree, tree});
    try {
      compiler.compile(tree);
      require(false, "expected render bound");
    } catch (const glyph::script::RuntimeError& error) {
      require(std::string(error.what()).find(deep ? "depth limit" : "node limit") != std::string::npos,
              error.what());
    }
    require(compiler.compile(Value::nil()).empty(), "render budget resets after failure");
  }
}

void testCaptureBoundary() {
  glyph::script::VM vm;
  glyph::render::RenderCompiler compiler(vm.interner());
  require(!vm.evalSource("(capture-supported?)").boolean, "headless capture support");
  for (auto source : {R"((capture-boundary))",
                      R"((group (clear "#fff") (capture-boundary :tag [capture-frame])))",
                      R"((group (clear "#fff") (capture-boundary :tag (range 1024))))",
                      R"((group (clear "#fff") (capture-boundary :typo 1)))",
                      R"((group (clear "#fff") (capture-boundary) (capture-boundary)))",
                      R"((camera :x 0 :y 0 (clear "#fff") (capture-boundary)))",
                      R"((lighting (clear "#fff") (capture-boundary)))"}) {
    try {
      compiler.compile(vm.evalSource(source));
      require(false, source);
    } catch (const glyph::script::RuntimeError&) {}
  }
}

void testMilestoneAcceptance() {
  glyph::script::VM vm;
  const auto tree = vm.evalSource(R"(
    (defn view [state]
      (rect :x 10 :y 10 :w 20 :h 20 :color "#fff"))
    (view nil)
  )");

  glyph::render::RenderCompiler compiler(vm.interner());
  const auto commands = compiler.compile(tree);
  require(commands.size() == 1, "acceptance emits one draw command");
  require(commands[0].type == glyph::render::DrawCommandType::Rect, "acceptance emits rect");
  requireNumber(commands[0].x, 10.0, "rect x");
  requireNumber(commands[0].y, 10.0, "rect y");
  requireNumber(commands[0].w, 20.0, "rect w");
  requireNumber(commands[0].h, 20.0, "rect h");
  require(commands[0].color == "#fff", "rect color");

  glyph::render::CommandBufferRenderer renderer;
  renderer.beginFrame();
  for (const auto& command : commands) {
    renderer.submit(command);
  }
  renderer.endFrame();
  require(renderer.commands().size() == 1, "acceptance renderer receives one command");
  require(renderer.commands()[0].type == glyph::render::DrawCommandType::Rect,
          "acceptance renderer receives rect");
}

void testGroupAndPrimitiveCommands() {
  glyph::script::VM vm;
  const auto tree = vm.evalSource(R"(
    (group
      (clear "#101018")
      (circle :x 20 :y 30 :r 8 :color "#f44")
      (line :x1 0 :y1 1 :x2 2 :y2 3 :width 4 :color "#0f0")
      (text :value (str "Score " 7) :x 5 :y 6 :size 12 :color "#fff")
      empty)
  )");

  glyph::render::RenderCompiler compiler(vm.interner());
  const auto commands = compiler.compile(tree);
  require(commands.size() == 4, "group emits child draw commands");
  require(commands[0].type == glyph::render::DrawCommandType::Clear, "clear command");
  require(commands[0].color == "#101018", "clear color");
  require(commands[1].type == glyph::render::DrawCommandType::Circle, "circle command");
  requireNumber(commands[1].r, 8.0, "circle radius");
  require(commands[2].type == glyph::render::DrawCommandType::Line, "line command");
  requireNumber(commands[2].width, 4.0, "line width");
  require(commands[3].type == glyph::render::DrawCommandType::Text, "text command");
  require(commands[3].text == "Score 7", "text value");
  requireNumber(commands[3].scale, 12.0, "text size");
}

void testCameraTransformAndSpriteCommands() {
  glyph::script::VM vm;
  const auto tree = vm.evalSource(R"(
    (camera :x 1 :y 2 :zoom 3
      (transform :x 4 :y 5 :rotation 6 :scale 7
        (sprite :image :hero :x 8 :y 9 :frame :idle :src [16 32 24 40]
                :scale 2 :origin :center :pivot [0.25 0.75] :flip-x true :flip-y false)))
  )");

  glyph::render::RenderCompiler compiler(vm.interner());
  const auto commands = compiler.compile(tree);
  require(commands.size() == 5, "camera/transform command count");
  require(commands[0].type == glyph::render::DrawCommandType::PushCamera, "push camera");
  requireNumber(commands[0].zoom, 3.0, "camera zoom");
  require(commands[1].type == glyph::render::DrawCommandType::PushTransform, "push transform");
  requireNumber(commands[1].rotation, 6.0, "transform rotation");
  require(commands[2].type == glyph::render::DrawCommandType::Sprite, "sprite command");
  require(commands[2].image == vm.interner().intern(":hero"), "sprite image");
  require(commands[2].frame == vm.interner().intern(":idle"), "sprite frame");
  require(commands[2].hasSourceRect, "sprite source rect enabled");
  require(commands[2].sourceRect.x == 16, "sprite source rect x");
  require(commands[2].sourceRect.y == 32, "sprite source rect y");
  require(commands[2].sourceRect.w == 24, "sprite source rect w");
  require(commands[2].sourceRect.h == 40, "sprite source rect h");
  requireNumber(commands[2].x, 8.0, "sprite x");
  requireNumber(commands[2].scale, 2.0, "sprite scale");
  require(commands[2].hasOrigin, "sprite origin enabled");
  requireNumber(commands[2].originX, 0.5, "sprite origin x");
  requireNumber(commands[2].originY, 0.5, "sprite origin y");
  require(commands[2].hasPivot, "sprite pivot enabled");
  requireNumber(commands[2].pivotX, 0.25, "sprite pivot x");
  requireNumber(commands[2].pivotY, 0.75, "sprite pivot y");
  require(commands[2].flipX, "sprite flip x");
  require(!commands[2].flipY, "sprite flip y");
  require(commands[3].type == glyph::render::DrawCommandType::PopTransform, "pop transform");
  require(commands[4].type == glyph::render::DrawCommandType::PopCamera, "pop camera");
}

void testGroupReuse() {
  using namespace glyph;
  script::VM vm;
  render::RenderCompiler compiler(vm.interner());
  render::FrameCommands frames;
  auto present = [&](script::Value tree) { return compiler.compileFrame(tree, frames, vm.globals()); };
  const auto group = vm.evalSource(R"((group (clear "#fff")))");
  require(!present(group), "first compile");
  auto* block = frames.current().data();
  for (int i = 0; i < 1200; ++i)
    require(present(group) && frames.current().data() == block, "direct command replay");
  auto equal = vm.evalSource(R"((group (clear "#fff")))");
  require(!present(equal) && present(equal) && !present(group), "identity and single-entry eviction");
  // An unused field makes destruction of the group observable without
  // introducing any image command into the block.
  std::weak_ptr<script::ImageHandle> witness;
  {
    auto handle = std::make_shared<script::ImageHandle>();
    witness = handle;
    auto fields = *group.map();
    fields[vm.interner().intern(":unused")] = script::Value::imageValue(handle);
    auto temporary = script::Value::mapValue(std::move(fields));
    require(!present(temporary) && present(temporary), "temporary group admitted");
  }
  require(witness.expired(), "cache releases dead trees");
  for (int i = 0; i < 256; ++i) {
    auto fresh = vm.evalSource(R"((group (clear "#fff")))");
    require(!present(fresh), "recycled addresses never hit");
  }
  for (auto source : {R"((group (clear "#fff") (capture-boundary)))",
                      R"((group {:node :draw-image}))",
                      R"((group (for [i (range 4097)] (clear "#000"))))"}) {
    auto unsafe = vm.evalSource(source);
    require(!present(unsafe) && !present(unsafe), "skip transient and oversized blocks");
  }
}

void testNamedGridAtlasSource() {
  glyph::script::VM vm;
  glyph::assets::AssetManager assets;
  assets.loadManifest(vm.evalSource(R"(
    {:tiles {:path "assets/tiles.png"
             :grid {:tile [16 12]
                    :spacing [2 3]
                    :margin [1 4]
                    :frames {:grass [3 2]}}}}
  )"), vm.interner());

  const auto tree = vm.evalSource(R"(
    (sprite :image :tiles :src :grass :x 8 :y 9)
  )");

  glyph::render::RenderCompiler compiler(vm.interner(), &assets);
  const auto commands = compiler.compile(tree);
  const auto named = compiler.compile(vm.evalSource("(sprite :image :tiles :frame :grass :x 8 :y 9)"));
  require(named[0].hasSourceRect && named[0].sourceRect.x==55 && named[0].sourceRect.y==34,
          "named :frame resolves the atlas instead of hashing the name");
  require(commands.size() == 1, "grid atlas emits sprite");
  require(commands[0].hasSourceRect, "grid atlas source rect enabled");
  require(commands[0].sourceRect.x == 55 && commands[0].sourceRect.y == 34 &&
              commands[0].sourceRect.w == 16 && commands[0].sourceRect.h == 12,
          "grid atlas source rect");
  auto group = vm.evalSource("(def tile (group (sprite :image :tiles :src :grass :x 8 :y 9)))");
  glyph::render::FrameCommands frames;
  compiler.compileFrame(group, frames, vm.globals());
  assets.loadManifest(vm.evalSource(R"({:tiles {:path "tiles.png"
      :grid {:tile [16 12] :frames {:grass [0 0]}}}})"), vm.interner());
  require(!compiler.compileFrame(group, frames, vm.globals()) &&
          frames.current()[0].sourceRect.x == 0 && compiler.compile(group)[0].sourceRect.x == 0,
          "asset replacement resolves again");
}

} // namespace

int main() {
  try {
    testRenderMapSemantics();
    testGridLines();
    testRenderLimits();
    testCaptureBoundary();
    testMilestoneAcceptance();
    testGroupAndPrimitiveCommands();
    testCameraTransformAndSpriteCommands();
    testNamedGridAtlasSource();
    testGroupReuse();
  } catch (const glyph::script::ScriptError& error) {
    std::cerr << "ScriptError: " << error.what() << '\n';
    return 1;
  }

  std::cout << "glyph render compiler tests passed\n";
  return 0;
}
