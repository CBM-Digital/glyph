"""Time paired interpreter builds and exercise the real player's error boundary."""

import argparse
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from statistics import median
from threading import Thread

from playwright.sync_api import sync_playwright


class StaticFiles(SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


def check_player(page, source, started, expected):
    page.add_script_tag(url="player/glyph.js")
    result = page.evaluate("""async ([source, profile]) => {
        let message = "";
        const mod = await createGlyph({
            canvas: document.body.appendChild(document.createElement("canvas")),
            sceneChanged() {}, saveProgress() {}, finished() {},
            reportError(text) { message = text; }
        });
        mod.FS.mkdir("/game");
        mod.FS.writeFile("/game/game.glyph", source);
        const started = mod.ccall("glyph_start", "number", ["string", "string"],
                                  ["game.glyph", "/save"]);
        if (profile) mod.ccall("glyph_profiler", null, ["number"], [1]);
        for (let i = 0; i < (profile ? 10 : 120) && !message; ++i)
            await new Promise(requestAnimationFrame);
        if (profile) mod.ccall("glyph_profiler", null, ["number"], [0]);
        return [started, message];
    }""", [source, not expected])
    assert result[0] == started and (expected in result[1] if expected else not result[1]), result
    print(result, flush=True)


def measure(page):
    page.add_script_tag(url="dots.js")
    lines = page.evaluate("""async () => {
        const lines = [];
        await runDots({print: line => lines.push(line)});
        return lines;
    }""")
    samples = [tuple(map(float, line.split()[1:])) for line in lines if line.startswith("ms/frame ")]
    assert len(samples) == 5, lines
    return samples


def compare(browser, url):
    print(browser.browser_type.name, browser.version, flush=True)
    modes = ["exceptions", "wasm-exceptions"]
    results = {mode: [] for mode in modes}
    for mode in modes + modes[::-1]:
        page = browser.new_page()
        page.goto(url + mode + "/")
        results[mode].extend(measure(page))
        page.close()
    for mode, samples in results.items():
        print(mode, "median ms update/view/total",
              *(round(median(series), 4) for series in (*zip(*samples), map(sum, samples))),
              flush=True)
        scene = (Path(__file__).parent / "dots/game.glyph").read_text()
        for source, started, expected in [
            (scene, 1, ""),
            ("(", 0, "unterminated list"),
            (scene.replace("(< (mod i 3) 2)", "missingPredicate"), 1, "missingPredicate"),
            (scene.replace("(range 180)", "(range 1000000000)"), 0, "range size limit"),
            (scene.replace("(< (mod i 3) 2)", "(visible i)"), 1, "depth limit"),
            (scene.replace(":x i", ":x missingDot"), 1, "missingDot"),
        ]:
            page = browser.new_page()
            page.goto(url + mode + "/")
            check_player(page, source, started, expected)
            page.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("engines", nargs="+", choices=["chromium", "firefox", "webkit"])
    args = parser.parse_args()
    handler = partial(StaticFiles, directory=args.directory)
    with ThreadingHTTPServer(("127.0.0.1", 0), handler) as server, sync_playwright() as api:
        Thread(target=server.serve_forever, daemon=True).start()
        try:
            for engine in args.engines:
                with getattr(api, engine).launch() as browser:
                    compare(browser, f"http://127.0.0.1:{server.server_port}/")
        finally:
            server.shutdown()
