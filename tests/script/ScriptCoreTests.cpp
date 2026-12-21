#include "script/Error.h"
#include "script/Lexer.h"
#include "script/Parser.h"
#include "script/VM.h"

#include <ctime>
#include <cstdlib>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <utility>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void requireNumber(const glyph::script::Value& value, double expected, const std::string& message) {
  require(value.kind == glyph::script::ValueKind::Number, message + " kind");
  require(std::fabs(value.number - expected) < 0.000001, message);
}

void testLexer() {
  glyph::script::Lexer lexer("(def answer 42) ; ignored\n[:x \"ok\"]");
  const auto tokens = lexer.lex();
  require(tokens.size() == 10, "lexer token count");
  require(tokens[0].type == glyph::script::TokenType::LeftParen, "lexer left paren");
  require(tokens[2].text == "answer", "lexer symbol text");
  require(tokens[3].number == 42.0, "lexer number");
  require(tokens[6].text == ":x", "lexer keyword");
  require(tokens[7].text == "ok", "lexer string");
}

void testParser() {
  glyph::StringInterner interner;
  glyph::script::Lexer lexer("{:x (+ 1 2) :name \"player\"}");
  const auto tokens = lexer.lex();
  glyph::script::Parser parser(tokens, interner);
  const auto program = parser.parseProgram();
  require(program.size() == 1, "parser program size");
  require(program[0]->kind == glyph::script::AstKind::Map, "parser map");
  require(program[0]->entries.size() == 2, "parser map entries");
}

void testInterpreterAcceptance() {
  glyph::script::VM vm;
  const auto value = vm.evalSource("(defn add [a b] (+ a b))\n(add 1 2)");
  require(value.kind == glyph::script::ValueKind::Number, "acceptance result kind");
  require(value.number == 3.0, "acceptance returns 3");
}

void testStrictDispatch() {
  using namespace glyph::script;
  VM candidate;
  candidate.setDispatchMode(DispatchMode::Strict);
  candidate.evalSource(R"(
    (defn update [dt state] (+ dt state))
    (defn through [operation] (operation {:x 1} :x + 2))
    (defn count [n acc] (if (= n 0) acc (count (- n 1) (+ acc n))))
  )");
  VM vm;
  vm = std::move(candidate); // GameHost installs a compiled candidate this way.
  requireNumber(vm.evalSource("(update 1 2)"), 3, "global game callback");
  requireNumber(vm.evalSource("(let [alias update] (alias 1 2))"), 3, "aliased callback");
  requireNumber(vm.evalSource("(count 4 0)"), 10, "recursive native shadow");
  requireNumber(vm.evalSource("(:x (through core/update))"), 3, "explicit native argument");
  requireNumber(vm.evalSource("(let [sum +] (sum 1 2 3 4))"), 10, "variadic native alias");
  require(vm.evalSource(R"(
    (let [update (fn [x] (+ x 1))]
      (= (map [1 2] update) [2 3]))
  )").boolean, "higher-order call uses the local binding");

  auto wrongArity = [&](const char* source, const char* message) {
    try {
      vm.evalSource(source);
      require(false, std::string("expected arity error for ") + source);
    } catch (const RuntimeError& error) {
      require(std::string(error.what()).ends_with(std::string(": ") + message), source);
    }
  };
  for (auto source : {"(update {:x 1} :x + 2)", "(let [alias update] (alias {:x 1} :x + 2))",
                      "(through update)", "(let [update (fn [x] x)] (update {:x 1} :x + 2))",
                      "(count [1 2])", "(let [+ (fn [x] x)] (+ 1 2 3))"})
    wrongArity(source, "function received the wrong number of arguments");
  wrongArity("(core/update {})", "native function received the wrong number of arguments");
}

void testSpecialForms() {
  glyph::script::VM vm;
  const auto value = vm.evalSource(R"(
    (defn classify [x]
      (let [limit 10
            y (+ x 1)]
        (cond
          (< y limit) :small
          (= y limit) :edge
          else :large)))
    [(classify 1)
     (classify 9)
     (classify 12)]
  )");

  require(value.kind == glyph::script::ValueKind::Vector, "special forms vector result");
  require(value.vector()->size() == 3, "special forms vector size");
  require(glyph::script::valueToString((*value.vector())[0], vm.interner()) == ":small",
          "cond first branch");
  require(glyph::script::valueToString((*value.vector())[1], vm.interner()) == ":edge",
          "cond second branch");
  require(glyph::script::valueToString((*value.vector())[2], vm.interner()) == ":large",
          "cond else branch");
}

void testClosuresForAndKeywordAccess() {
  glyph::script::VM vm;
  const auto value = vm.evalSource(R"(
    (def make-adder (fn [n] (fn [x] (+ n x))))
    (def add-five (make-adder 5))
    (def state {:items [{:x 1} {:x 2} {:x 3}]})
    (for [item (:items state)]
      (add-five (:x item)))
  )");

  require(value.kind == glyph::script::ValueKind::Vector, "for returns vector");
  require(value.vector()->size() == 3, "for mapped count");
  const auto captured = vm.evalSource(R"(
    (def readers (for [i [1 2 3]] (let [n (+ i 10)] (fn [] n))))
    (let [i 7 n 8 n (+ i n)] (+ ((first readers)) ((last readers)) n))
  )");
  require(captured.number == 39, "escaped scopes and sequential shadowing");
  require((*value.vector())[0].number == 6.0, "closure first result");
  require((*value.vector())[2].number == 8.0, "closure last result");
}

void testResourceLimits() {
  using namespace glyph::script;
  VM vm;
  auto reject = [&](const std::string& source, std::string_view reason) {
    try {
      vm.evalSource(source);
      require(false, "expected resource limit for " + source);
    } catch (const ScriptError& error) {
      require(std::string_view(error.what()).find(reason) != std::string_view::npos, error.what());
    }
    requireNumber(vm.evalSource("(+ 1 2)"), 3, "new evaluation gets a fresh budget");
  };
  reject("(range 999999999)", "range size");
  reject("(range 9007199254740992 9007199254740994)", "advance by one");
  reject("(defn loop [] (loop)) (loop)", "depth limit");
  reject(std::string(200, '[') + std::string(200, ']'), "nesting limit");
  requireNumber(vm.evalSource("(count (range 0.5 3))"), 3, "fractional range");
  vm.limits.collection = 4;
  reject("(conj (range 4) 5)", "collection size");
  reject("(merge {:a 1 :b 2 :c 3} {:d 4 :e 5})", "collection size");
  vm.limits.slots = 10;
  reject("(do (def m {:a 1 :b 2 :c 3 :d 4}) (keys m) (values m) (keys m))", "allocation budget");
  reject("(map (range 3) (fn [x] (range 3)))", "allocation budget");
  vm.limits.steps = 8;
  reject("(map (range 4) (fn [x] (+ x 1)))", "step limit");
}

void testReentrantBudgetRecovery() {
  using namespace glyph::script;
  VM vm;
  vm.limits.calls = 6;
  vm.limits.depth = 20;
  vm.defineGlobal("recover", Value::nativeValue(0, [](VM& nested, const std::vector<Value>& args) {
    for (int i = 0; i < 10; ++i) {
      try {
        nested.call(args[0], {});
        require(false, "recursive script exceeded its budget");
      } catch (const RuntimeError& error) {
        require(std::string(error.what()).find("depth limit") != std::string::npos, error.what());
      }
    }
    return nested.call(args[1], {});
  }, 2, 2));
  requireNumber(vm.evalSource("(defn loop [] (loop)) (recover loop (fn [] 42))"), 42,
                "a native can resume with the original call and evaluation depths");
}

void testLocalFunctionLifetime() {
  std::weak_ptr<glyph::script::Env> root;
  {
    glyph::script::VM vm;
    root = vm.globals();
    auto result = vm.evalSource(R"(
      (let [sum (fn [n] (if (= n 0) 0 (+ n (sum (- n 1)))))] (sum 4))
    )");
    require(result.number == 10, "local recursion");
  }
  require(root.expired(), "local function must not retain its scope");
  {
    glyph::script::VM runtime;
    const auto owners = runtime.globals().use_count();
    runtime.evalSource("(let [f (fn [x] x) g f] (g 3))");
    require(runtime.globals().use_count() == owners, "local aliases release their frame");
    auto escaped = runtime.evalSource("(let [x 42 f (fn [] x)] f)");
    require(runtime.call(escaped, {}).number == 42, "escaped function retains captured bindings");
    escaped = runtime.evalSource(R"(
      (let [sum (fn [n] (if (= n 0) 0 (+ n (sum (- n 1))))) alias sum] alias)
    )");
    require(runtime.call(escaped, {glyph::script::Value::numberValue(4)}).number == 10,
            "escaped aliases still support recursion");
    escaped = glyph::script::Value::nil();
    require(runtime.globals().use_count() == owners, "discarded closure releases its frame");
  }
  glyph::script::VM vm;
  auto result = vm.evalSource(R"(
    (def reader (let [x 42 f (fn [] x)] f))
    (let [x 8] (reader))
  )");
  require(result.number == 42, "a returned local function keeps its scope");
}

void testRepeatedClosureLifetime() {
  using namespace glyph::script;
  VM vm;
  const auto makeSum = vm.evalSource(R"(
    (fn [base]
      (let [sum (fn [n] (if (= n 0) base (+ n (sum (- n 1)))))
            alias sum]
        alias))
  )");
  const auto reader = vm.call(makeSum, {Value::numberValue(42)});
  const auto depth = Value::numberValue(4);
  requireNumber(vm.call(reader, {depth}), 52, "warm up recursive calls");
  const std::weak_ptr<Env> root = vm.globals();
  const auto owners = root.use_count();
  for (int i = 0; i < 4096; ++i) {
    auto temporary = vm.call(makeSum, {Value::numberValue(i)});
    requireNumber(vm.call(temporary, {depth}), i + 10, "recursive alias reads its own base");
  }
  require(root.use_count() == owners, "repeated calls release temporary closure chains");
  requireNumber(vm.call(reader, {depth}), 52, "live reader survives temporary closures");
}

void testDescendantCaptureLifetime() {
  using namespace glyph::script;
  std::weak_ptr<Env> root;
  {
    VM vm;
    root = vm.globals();
    const auto run = vm.evalSource("(fn [] (let [g (let [x 1] (fn [] x))] (g)))");
    const auto owners = root.use_count();
    for (int i = 0; i < 1000; ++i) requireNumber(vm.call(run, {}), 1, "child capture");
    require(root.use_count() == owners, "discarded child captures release their ancestors");
    {
      auto readers = vm.evalSource(R"(
        (let [base 40 table {:read [(let [x 2] (fn [n]
                (if (= n 0) (+ base x) ((first (:read table)) (- n 1)))))]}]
          (:read table))
      )");
      requireNumber(vm.call(readers.vector()->front(), {Value::numberValue(3)}), 42,
                    "escaped recursive child reads both scopes");
    }
    try {
      vm.evalSource("(let [g (let [x 1] (fn [] x))] (missing-child))");
      require(false, "expected error after binding a child");
    } catch (const RuntimeError& error) {
      require(std::string(error.what()).find("missing-child") != std::string::npos, "child error");
    }
    require(root.use_count() == owners, "unwinding collects discarded and failed child captures");
  }
  require(root.expired(), "no descendant cycles after teardown");
}

void testClosureUnwindAndReuse() {
  using namespace glyph::script;
  VM vm;
  const auto exercise = vm.evalSource(R"(
    (fn [x fail]
      (let [read-x (fn [] x) alias read-x]
        (let [x (+ x 1)]
          (if fail (+ (alias) (missing-on-purpose)) (+ x (alias))))))
  )");
  auto reader = vm.evalSource("(let [x 42 read-x (fn [] x)] read-x)");
  const std::weak_ptr<Env> captured = reader.function()->closure;
  const std::weak_ptr<Env> root = vm.globals();
  const auto owners = root.use_count();
  for (int i = 0; i < 64; ++i) {
    const auto x = Value::numberValue(i);
    try {
      vm.call(exercise, {x, Value::booleanValue(true)});
      require(false, "closure test must reach the deliberate error");
    } catch (const RuntimeError& error) {
      require(std::string(error.what()).find("missing-on-purpose") != std::string::npos,
              "only the deliberate error may interrupt the call");
    }
    require(root.use_count() == owners, "unwinding releases nested closure frames");
    requireNumber(vm.call(exercise, {x, Value::booleanValue(false)}), 2 * i + 1,
                  "reused scopes distinguish local and captured x");
  }
  requireNumber(vm.call(reader, {}), 42, "prior reader survives scope reuse and failures");
  reader = Value::nil();
  require(captured.expired(), "last reader releases its captured scope while the VM lives");
}

void testEscapedCollectionReader() {
  using namespace glyph::script;
  VM vm;
  const std::weak_ptr<Env> root = vm.globals();
  const auto owners = root.use_count();
  for (auto source : {
      "(fn [] (let [f (fn [] 1) v [f]] 0))",
      "(fn [] (let [f (fn [] 1) m {:read f}] ((:read m))))",
      "(fn [] (let [f (fn [] 1) v [f] m {:a [v v]}] 0))"}) {
    const auto exercise = vm.evalSource(source);
    const auto baseline = root.use_count();
    for (int i = 0; i < 100; ++i) vm.call(exercise, {});
    require(root.use_count() == baseline, "local collections must release captured frames");
  }
  {
    const auto readers = vm.evalSource("(let [x 42 f (fn [] x) readers [f]] readers)");
    require(readers.vector() && readers.vector()->size() == 1, "one returned reader");
    requireNumber(vm.call(readers.vector()->front(), {}), 42, "vector retains the captured x");
  }
  require(root.use_count() == owners, "discarding the returned vector releases its reader");
}

void testNestedCollectionClosures() {
  using namespace glyph::script;
  VM vm;
  const std::weak_ptr<Env> root = vm.globals();
  const auto baseline = root.use_count();
  {
    auto readers = vm.evalSource(R"(
      (let [x 20 outer (fn [] x)]
        (let [x 3
              sum (fn [n] (if (= n 0) x (+ n ((:sum table) (- n 1)))))
              table {:sum sum :outer outer}
              both ((fn [row] [row row]) table)]
          both))
    )");
    require(readers.vector() && readers.vector()->size() == 2, "two escaped rows");
    const auto* row = readers.vector()->front().map();
    require(row && row == readers.vector()->back().map(), "rebinding preserves shared map identity");
    requireNumber(vm.call(row->at(vm.interner().intern(":outer")), {}), 20,
                  "outer capture survives inner shadowing");
    requireNumber(vm.call(row->at(vm.interner().intern(":sum")), {Value::numberValue(4)}), 13,
                  "escaped closure recurses through its local map");
  }
  require(root.use_count() == baseline, "discarding nested collections releases both frames");
  try {
    vm.evalSource("(let [m {:callbacks [(fn [] 1)]}] (missing-collection-test))");
    require(false, "expected a deliberate failure");
  } catch (const RuntimeError& error) {
    require(std::string(error.what()).find("missing-collection-test") != std::string::npos,
            "unexpected collection test error");
  }
  require(root.use_count() == baseline, "unwinding releases collection closures");
}

void testLiteralCollections() {
  glyph::script::VM vm;
  auto result = vm.evalSource(R"(
    (defn data [] {:a 1 :a 2 :nested [true nil "ok"]})
    (defn dynamic [x] {:a (+ x 1)})
    (def modified (assoc (data) :a 99))
    (and (= (:a (data)) 2) (= (:a modified) 99)
         (= (:nested (data)) [true nil "ok"])
         (= (:a (dynamic 4)) 5) (= (:a (dynamic 5)) 6))
  )");
  require(result.boolean, "immutable literal data and dynamic function bodies");
}

void testParsedPrograms() {
  glyph::script::VM::ProgramCache cache;
  auto evaluate = [&](std::string include, bool extra) {
    glyph::script::VM vm;
    if (extra) vm.interner().intern("different-prefix");
    vm.setProgramCache(&cache);
    auto value = vm.evalSource(R"((include "defs.glyph") (:x data))", "main.glyph",
                               [&](const std::string&) { return include; });
    vm.defineGlobal("data", glyph::script::Value::nil());
    return value.number;
  };
  require(evaluate("(def data {:x 1})", false) == 1, "initial program");
  require(evaluate("(def data {:x 1})", false) == 1, "fresh globals");
  require(evaluate("(def data {:x 2})", false) == 2, "changed include");
  require(evaluate("(def data {:x 2})", true) == 2, "changed interner");
}

void testStdLibAcceptance() {
  glyph::script::VM vm;
  const auto value = vm.evalSource("(update-in {:player {:x 10}} [:player :x] + 5)");
  require(value.kind == glyph::script::ValueKind::Map, "update-in returns map");
  const auto player = value.map()->at(vm.interner().intern(":player"));
  require(player.kind == glyph::script::ValueKind::Map, "update-in nested map");
  requireNumber(player.map()->at(vm.interner().intern(":x")), 15.0, "update-in acceptance returns 15");
}

void testMathStringAndBooleanStdLib() {
  glyph::script::VM vm;
  const auto value = vm.evalSource(R"(
    [(mod 7 4)
     (abs -3)
     (floor 3.8)
     (ceil 3.2)
     (round 3.5)
     (min 4 2 8)
     (max 4 2 8)
     (clamp 12 0 10)
     (lerp 10 20 0.25)
     (round (rad->deg (deg->rad 90)))
     (dist 0 0 3 4)
     (str "Score " 12 :pts)
     (substr "abcdef" 2 3)
     (string-length "abcdef")
     (and true false missing-symbol)
     (or true missing-symbol)]
  )");

  require(value.kind == glyph::script::ValueKind::Vector, "math test vector");
  requireNumber((*value.vector())[0], 3.0, "mod");
  requireNumber((*value.vector())[1], 3.0, "abs");
  requireNumber((*value.vector())[2], 3.0, "floor");
  requireNumber((*value.vector())[3], 4.0, "ceil");
  requireNumber((*value.vector())[4], 4.0, "round");
  requireNumber((*value.vector())[5], 2.0, "min");
  requireNumber((*value.vector())[6], 8.0, "max");
  requireNumber((*value.vector())[7], 10.0, "clamp");
  requireNumber((*value.vector())[8], 12.5, "lerp");
  requireNumber((*value.vector())[9], 90.0, "deg rad conversion");
  requireNumber((*value.vector())[10], 5.0, "dist");
  require((*value.vector())[11].text == "Score 12:pts", "str");
  require((*value.vector())[12].text == "cde", "substr");
  requireNumber((*value.vector())[13], 6.0, "string-length");
  require((*value.vector())[14].kind == glyph::script::ValueKind::Bool && !(*value.vector())[14].boolean,
          "and short circuits");
  require((*value.vector())[15].kind == glyph::script::ValueKind::Bool && (*value.vector())[15].boolean,
          "or short circuits");
}

void testMapStdLib() {
  glyph::script::VM vm;
  const auto value = vm.evalSource(R"(
    (def original {:x 1 :player {:hp 3}})
    (def changed (assoc original :x 2 :y 4))
    [(get original :x)
     (get original :missing 99)
     (get changed :x)
     (get changed :y)
     (get-in original [:player :hp])
     (get-in original [:player :missing] 7)
     (get-in (assoc-in original [:player :hp] 10) [:player :hp])
     (get-in (update original :x + 9) [:x])
     (get-in (merge {:a 1 :b 2} {:b 3}) [:b])
     (has? original :player)
     (count (keys original))
     (count (values original))]
  )");

  require(value.kind == glyph::script::ValueKind::Vector, "map stdlib vector");
  requireNumber((*value.vector())[0], 1.0, "assoc leaves original");
  requireNumber((*value.vector())[1], 99.0, "get fallback");
  requireNumber((*value.vector())[2], 2.0, "assoc updated key");
  requireNumber((*value.vector())[3], 4.0, "assoc added key");
  requireNumber((*value.vector())[4], 3.0, "get-in");
  requireNumber((*value.vector())[5], 7.0, "get-in fallback");
  requireNumber((*value.vector())[6], 10.0, "assoc-in");
  requireNumber((*value.vector())[7], 10.0, "update");
  requireNumber((*value.vector())[8], 3.0, "merge override");
  require((*value.vector())[9].boolean, "has?");
  requireNumber((*value.vector())[10], 2.0, "keys count");
  requireNumber((*value.vector())[11], 2.0, "values count");
}

void testVectorStdLib() {
  glyph::script::VM vm;
  auto sparse = vm.evalSource("(filter (range 4096) (fn [x] (= x 5)))");
  require(sparse.vector()->size() == 1 && sparse.vector()->capacity() < 64,
          "sparse filters do not retain the full input capacity");
  auto empty = vm.evalSource("(remove (range 180) (fn [x] true))");
  require(empty.vector()->capacity() == 0, "empty selection skips result storage");
  const auto value = vm.evalSource(R"(
    [(count [1 2 3])
     (empty? [])
     (first [9 8])
     (last [9 8])
     (nth [9 8] 1)
     (nth [9 8] 7 42)
     (conj [1] 2 3)
     (pop [1 2 3])
     (slice [1 2 3 4] 1 3)
     (map [1 2 3] (fn [x] (* x 2)))
     (filter [1 2 3 4] (fn [x] (> x 2)))
     (remove [1 2 3 4] (fn [x] (> x 2)))
     (any [1 2 3] (fn [x] (= x 2)))
     (all [1 2 3] (fn [x] (< x 4)))
     (find [1 2 3] (fn [x] (> x 1)))
     (range 2 5)]
  )");

  require(value.kind == glyph::script::ValueKind::Vector, "vector stdlib vector");
  requireNumber((*value.vector())[0], 3.0, "count vector");
  require((*value.vector())[1].boolean, "empty?");
  requireNumber((*value.vector())[2], 9.0, "first");
  requireNumber((*value.vector())[3], 8.0, "last");
  requireNumber((*value.vector())[4], 8.0, "nth");
  requireNumber((*value.vector())[5], 42.0, "nth fallback");
  require(glyph::script::valueToString((*value.vector())[6], vm.interner()) == "[1 2 3]", "conj");
  require(glyph::script::valueToString((*value.vector())[7], vm.interner()) == "[1 2]", "pop");
  require(glyph::script::valueToString((*value.vector())[8], vm.interner()) == "[2 3]", "slice");
  require(glyph::script::valueToString((*value.vector())[9], vm.interner()) == "[2 4 6]", "map");
  require(glyph::script::valueToString((*value.vector())[10], vm.interner()) == "[3 4]", "filter");
  require(glyph::script::valueToString((*value.vector())[11], vm.interner()) == "[1 2]", "remove");
  require((*value.vector())[12].boolean, "any");
  require((*value.vector())[13].boolean, "all");
  requireNumber((*value.vector())[14], 2.0, "find");
  require(glyph::script::valueToString((*value.vector())[15], vm.interner()) == "[2 3 4]", "range");
}

void testRandomAndCollisionStdLib() {
  glyph::script::VM vm;
  const auto value = vm.evalSource(R"(
    (def r (rand))
    (def ri (rand-int 3))
    (def rr (rand-range 2 4))
    (def picked (choose [:a :b :c]))
    [(and (>= r 0) (< r 1))
     (and (>= ri 0) (< ri 3))
     (and (>= rr 2) (<= rr 4))
     (not= picked nil)
     (chance 1)
     (overlap? (rect-box 0 0 10 10) (rect-box 5 5 10 10))
     (point-in-rect? 2 3 (rect-box 0 0 10 10))
     (:x (rect-center (rect-box 0 0 10 20)))
     (circle-overlap? (circle-box 0 0 5) (circle-box 8 0 5))
     (point-in-circle? 3 4 (circle-box 0 0 5))]
  )");

  require(value.kind == glyph::script::ValueKind::Vector, "random collision vector");
  for (std::size_t i = 0; i < 7; ++i) {
    require((*value.vector())[i].kind == glyph::script::ValueKind::Bool && (*value.vector())[i].boolean,
            "random/collision boolean " + std::to_string(i));
  }
  requireNumber((*value.vector())[7], 5.0, "rect-center x");
  require((*value.vector())[8].boolean, "circle-overlap?");
  require((*value.vector())[9].boolean, "point-in-circle?");
}

void testLocalClock() {
  glyph::script::VM vm;
  const auto before = std::time(nullptr);
  const auto now = vm.evalSource("(time/now)");
  const auto after = std::time(nullptr);
  const auto field = [&](const char* key) { return now.map()->at(vm.interner().intern(key)).number; };
  const auto epoch = static_cast<std::time_t>(field(":epoch"));
  require(epoch >= before && epoch <= after, "epoch is current Unix time in seconds");
  const auto local = *std::localtime(&epoch);
  require(field(":year") == local.tm_year + 1900 && field(":month") == local.tm_mon + 1 &&
          field(":day") == local.tm_mday && field(":day-of-year") == local.tm_yday + 1 &&
          field(":hour") == local.tm_hour && field(":minute") == local.tm_min &&
          field(":second") == local.tm_sec, "calendar fields match the device timezone at that instant");
}

} // namespace

int main() {
  try {
    testLocalClock();
    testLexer();
    testParser();
    testInterpreterAcceptance();
    testStrictDispatch();
    testSpecialForms();
    testClosuresForAndKeywordAccess();
    testResourceLimits();
    testReentrantBudgetRecovery();
    testLocalFunctionLifetime();
    testRepeatedClosureLifetime();
    testDescendantCaptureLifetime();
    testClosureUnwindAndReuse();
    testEscapedCollectionReader();
    testNestedCollectionClosures();
    testLiteralCollections();
    testParsedPrograms();
    testStdLibAcceptance();
    testMathStringAndBooleanStdLib();
    testMapStdLib();
    testVectorStdLib();
    testRandomAndCollisionStdLib();
  } catch (const glyph::script::ScriptError& error) {
    std::cerr << "ScriptError: " << error.what() << '\n';
    return 1;
  }

  std::cout << "glyph script core tests passed\n";
  return 0;
}
