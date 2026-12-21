# Native dispatch migration inventory

At commit `628c98a`, the only native name used for both a script function and a fallback call in the checked-in games and test fixtures is `update`. The two-argument game callback shadows the map operation. When the callback calls `(update state :x + 1)`, the VM sees four arguments and retries the native registered under the same symbol.

## Migrated call sites

The following seven executable calls previously depended on that retry. They now use `core/update`. The game callbacks and `:update update` metadata are unchanged.

| Source | Caller | Updated key |
|---|---|---|
| [Moving Rect](../examples/moving-rect/game.glyph) | Game update | `:x` |
| [Perfect Shot Headless](../examples/perfect-shot-headless/game.glyph) | Game update | `:angle` |
| [Game host fixtures](../tests/game/GameHostTests.cpp) | `movingRectGame` and `reloadableGame` | `:x` in both |
| [Runtime shell fixtures](../tests/runtime/RuntimeShellTests.cpp) | `writeRuntimeFixture` child scene and both scenes in `testRuntimeShellLoadsFromAbstractAssetSource` | `:ticks`, `:taps`, `:ticks` |

The Perfect Shot and moving rectangle callback snippets in the [README](../README.md) also use the explicit spelling. The collection-only examples and the `(update original :x + 9)` assertion in [ScriptCoreTests.cpp](../tests/script/ScriptCoreTests.cpp) use the ordinary native binding. Those short calls can stay.

## Rechecking the inventory

Compare the registered names in [Native.cpp](../src/script/Native.cpp) with script definitions in standalone Glyph files and embedded fixtures. Inspect matching calls in the scope of each definition. The 38 `update` definitions in tracked Glyph files at the baseline include many games that never call the map operation.

```sh
git grep -nE '\(defn? +update ' -- '*.glyph'
git grep -nE '\(update[[:space:]]' -- '*.glyph' '*.cpp' '*.h' '*.py' '*.cmake' 'README.md'
```

These searches are a starting point for review. A helper may receive the function as a value, and included sources can place a call and a definition in different files. In [legacy mode](../USAGE.md#checking-function-dispatch), the retry in [VM.cpp](../src/script/VM.cpp) uses the symbol at the call site. Strict mode does not retry. Copying a game callback into a differently named local does not copy the native fallback with it.
