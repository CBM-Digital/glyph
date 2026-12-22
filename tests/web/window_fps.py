"""Count actual browser presentations and fixed updates for each window/fps mode."""
from functools import partial
from http.server import ThreadingHTTPServer
import json
from pathlib import Path
import sys
from threading import Thread

from playwright.sync_api import sync_playwright
from smoke import ROOT, StaticFiles

player = Path(sys.argv[1])
assert json.loads((player / "capabilities.json").read_text())["windowFps"] is True
source = (ROOT / "examples/window-fps/game.glyph").read_text().replace(
    ":initial", ":diagnostics :console :initial")
with ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=player)) as server:
    Thread(target=server.serve_forever, daemon=True).start()
    with sync_playwright() as api:
        browser = api.chromium.launch()
        page = browser.new_page()
        page.goto(f"http://127.0.0.1:{server.server_port}/capabilities.json")
        page.add_script_tag(url="/glyph.js")
        page.evaluate("""async source => {
            const canvas = document.body.appendChild(document.createElement('canvas'));
            canvas.tabIndex = 0;
            window.framesSeen = [];
            window.errors = [];
            const m = await createGlyph({canvas, sceneChanged() {}, saveProgress() {}, finished() {},
                reportError: e => errors.push(e),
                printErr(line) {
                    if (line.startsWith('{"frame":')) framesSeen.push(JSON.parse(line).ticks);
                }});
            m.FS.mkdirTree('/game');
            m.FS.writeFile('/game/game.glyph', source);
            m.startGame('game.glyph', '/profile');
            m.ccall('glyph_profiler', null, ['number'], [1]);
            canvas.focus();
        }""", source)
        ratios = []
        for rate in ("auto", "60", "30", "15", "auto"):
            page.wait_for_function("errors.length || framesSeen.reduce((a,b) => a+b, 0) >= 120")
            assert not page.evaluate("errors"), page.evaluate("errors")
            samples = page.evaluate("framesSeen.splice(0)")
            print(rate, len(samples), "views for", sum(samples), "ticks")
            ratios.append(len(samples) / sum(samples))
            if rate in ("15", "30"):
                assert len(samples) <= sum(samples) * int(rate) / 60 + 4
            page.keyboard.press("Space")
        # On the last transition, verify that the player actually leaves 15 fps.
        assert ratios[2] > ratios[3] and ratios[4] > ratios[3], ratios
        browser.close()
    server.shutdown()
