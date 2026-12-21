# Reloading the active scene

`RuntimeShell::reloadIfChanged()` watches the active scene and its includes. To reload without waiting for a file change, use `shell.reload()` or `shell.reload(glyph::game::ReloadMode::Reset)`. Both return a `game::ReloadResult` with `success` and `error`. Direct hosts use `host.reloadSource(source, mode)`.

## Preserve (default)

The host translates the current state and input into the new VM's symbol table. It retains fractional tick time and continues the running random stream. To change the state shape, declare an optional `:migrate` script function taking the translated old state and the new initial state.

```clojure
(game runner
  :title "Runner" :size [320 180]
  :initial {:score 0 :combo 1}
  :migrate migrate
  :update advance :view draw)

(defn migrate [old initial]
  (assoc initial :score (get old :score 0)))
```

This keeps the score, initializes the combo and drops obsolete fields. Supply the game's usual update and view functions. The hook runs once per preserve reload, including unchanged-source reloads. It never runs on first load or reset. Without it the host keeps the translated state unchanged.

Migration sees staged progress after profile identity checks. Successful writes publish together, and random draws by the hook advance the resumed stream. Preserve keeps pending navigation and appends candidate requests. Activation flushes audio commands, replaces any old haptic request with the candidate's request, and retains queued input edges.

## Reset

Reset recompiles the same scene, starts at its new initial state with the newly compiled random stream, and clears partial tick time, gameplay input, queued navigation, audio and haptics. Top-level profile changes are discarded. Existing progress, the scene stack, window focus and pause state stay intact. The host cannot start a different protected game ID or profile schema without restarting.

If compilation, migration or profile publication fails, the host keeps the live scene and its pending effects. A secondary backup failure after the primary save commits still counts as a successful save.
