"""Restart the compiled player on a shared canvas in Chromium."""

from functools import partial
from http.server import ThreadingHTTPServer
from pathlib import Path
import sys
from threading import Thread

from playwright.sync_api import sync_playwright
from smoke import StaticFiles


def check(page):
    cdp = page.context.new_cdp_session(page)

    def listeners():
        result = cdp.send("Runtime.evaluate", {
            "expression": "getEventListeners(canvas).webglcontextlost?.length || 0",
            "includeCommandLineAPI": True})
        return result["result"]["value"]

    page.evaluate("""async source => {
        window.canvas = document.body.appendChild(document.createElement('canvas'));
        canvas.tabIndex = 0;
        window.errors = [];
        window.stops = 0;
        window.makePlayer = async () => {
            const m = await createGlyph({canvas, sceneChanged() {}, saveProgress() {},
                reportError: e => errors.push(e), finished: () => stops++});
            m.FS.mkdirTree('/game');
            m.FS.writeFile('/game/game.glyph', source);
            return m;
        };
        window.m = await makePlayer();
        window.start = (entry = 'game.glyph') => m.ccall('glyph_start', 'number',
            ['string', 'string'], [entry, '/profile']);
    }""", (Path(__file__).parents[1] / "benchmarks/audio/silent.glyph").read_text())
    baseline = listeners()
    for i in range(100):
        assert page.evaluate("m.startGame('game.glyph', '/profile')" if i % 2 == 0 else "start()")
        assert listeners() == baseline + 1
        page.keyboard.press("Escape")
        page.keyboard.press("q")
        page.wait_for_function(f"stops === {i + 1}", timeout=5000)
        assert listeners() == baseline, listeners()
        assert page.evaluate("errors") == []

    assert page.evaluate("m.startGame('game.glyph', '/profile')")
    assert page.evaluate("start()")
    assert listeners() == baseline + 1
    assert not page.evaluate("start('missing.glyph')")
    assert listeners() == baseline
    assert "missing.glyph" in page.evaluate("errors.shift()")
    page.evaluate("""async () => {
        window.previous = m;
        window.m = await makePlayer();
        window.losses = 0;
        let lost = false;
        Object.defineProperty(m, 'glyphContextLost', {
            get() { return lost; },
            set(value) { lost = value; if (value) losses++; }
        });
    }""")
    assert page.evaluate("start()")
    page.evaluate("canvas.dispatchEvent(new Event('webglcontextlost'))")
    page.wait_for_function("stops === 101")
    assert page.evaluate("!previous.glyphContextLost && m.glyphContextLost && losses === 1")
    assert page.evaluate("errors") == ["Graphics context lost. Reload to restart."]
    assert listeners() == baseline
    assert page.evaluate("m.startGame('game.glyph', '/profile')")
    assert page.evaluate("!m.glyphContextLost")
    page.evaluate("""async () => {
        m.png.result = 2;
        const blocked = !canvas.dispatchEvent(new PointerEvent('pointerdown', {cancelable: true}));
        m.png.result = 0;
        if (!blocked) throw Error('PNG busy handler missing');
        await m.SDL2.audioContext.suspend();
        m.png.controls = [{}];
        window.dispatchEvent(new Event('blur'));
        canvas.blur();
        window.dispatchEvent(new Event('focus'));
        await m.SDL2.audioContext.suspend();
    }""")
    page.wait_for_function("document.activeElement === canvas && !m.png.controls.length")
    page.keyboard.press("a")
    page.wait_for_function("m.SDL2.audioContext.state === 'running'")
    # Blur already opened the pause menu. Escape would close it.
    page.keyboard.press("q")
    page.wait_for_function("stops === 102")
    assert listeners() == baseline
    assert page.evaluate("errors.length === 1 && losses === 1")


with ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=sys.argv[1])) as server:
    Thread(target=server.serve_forever, daemon=True).start()
    with sync_playwright() as api:
        browser = api.chromium.launch()
        page = browser.new_page()
        failures = []
        page.on("pageerror", lambda error: failures.append(error))
        page.goto(f"http://127.0.0.1:{server.server_port}/capabilities.json")
        page.add_script_tag(url="/glyph.js")
        check(page)
        assert not failures, failures
        browser.close()
    server.shutdown()
