"""Exercise one compiled player under an HTTP subdirectory in a fresh browser profile."""

import argparse
from functools import partial
from hashlib import sha256
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from io import BytesIO
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from time import monotonic
from threading import Thread

from PIL import Image
from playwright.sync_api import expect, sync_playwright

ROOT = Path(__file__).resolve().parents[2]
ARCADE = "Glyph Arcade / Expedition"


class StaticFiles(SimpleHTTPRequestHandler):
    def end_headers(self):
        # Fixtures replace manifests within a single Last-Modified second.
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_message(self, *args):
        pass


def package(root, entry, game_id, dest):
    subprocess.run([sys.executable, ROOT / "tools/package_web.py", ROOT / "examples" / root,
                    entry, game_id, dest], check=True)


def hashes(directory):
    return [sha256((directory / f).read_bytes()).digest() for f in ("glyph.js", "glyph.wasm")]


def screenshot(page):
    return Image.open(BytesIO(page.locator("canvas").screenshot())).convert("RGB")


def wait_for_game(page, title):
    expect(page).to_have_title(title, timeout=30000)
    expect(page.locator("#status")).to_be_hidden()
    deadline = monotonic() + 8
    while monotonic() < deadline:
        colors = screenshot(page).resize((240, 180)).getcolors(43200)
        if len(colors) > 12 and sum(n for n, rgb in colors if max(rgb) - min(rgb) > 6) > 500:
            return
    raise AssertionError(f"empty canvas for {title}")


def key(page, name):
    page.keyboard.down(name)
    page.wait_for_timeout(90)
    page.keyboard.up(name)


def tap(page, x, y, touch=False):
    box = page.locator("canvas").bounding_box()
    px, py = box["x"] + box["width"] * x / 480, box["y"] + box["height"] * y / 360
    if touch:
        page.touchscreen.tap(px, py)
    else:
        page.mouse.click(px, py, delay=80)


def check_backing_size(page, logical_width, logical_height):
    # The 2D fallback draws the double-density atlas once. WebGL draws into
    # every available device pixel, including after a viewport rotation.
    page.wait_for_function("""([width, height]) => {
        const rect = canvas.getBoundingClientRect();
        const density = canvas.getContext("2d")
            ? Math.min(devicePixelRatio, 2 * width / rect.width, 2 * height / rect.height)
            : devicePixelRatio;
        return canvas.width === Math.round(rect.width * density) &&
               canvas.height === Math.round(rect.height * density);
    }""", arg=[logical_width, logical_height])


def check_audio(page):
    # Sample the actual SDL output buffer after the mixer callback.
    page.evaluate("""() => {
        window.heardMusic = false;
        player.SDL2.audio.scriptProcessorNode.addEventListener('audioprocess', e => {
            if (e.outputBuffer.getChannelData(0).some(v => Math.abs(v) > 0.005)) heardMusic = true;
        });
    }""")
    page.wait_for_function("heardMusic", timeout=8000)


def smoke(engine, directory, url):
    with sync_playwright() as api:
        browser = getattr(api, engine).launch()
        # Firefox's Playwright backend has no synthetic touch input.
        context = browser.new_context(viewport={"width": 800, "height": 600}, has_touch=engine != "firefox")
        page = context.new_page()
        errors = []
        page.on("pageerror", lambda error: errors.append(str(error)))
        page.on("console", lambda msg: errors.append(msg.text) if "using fallback texture" in msg.text else None)
        page.goto(url)
        wait_for_game(page, ARCADE)
        assert page.evaluate("""() => {
            const inspect = text => player.inspectProfile(new TextEncoder().encode(text), ':game', 2);
            return [
                inspect('{:version 1 :data {:game {:schema 2 :n 1e-8}}}'),
                inspect('{:version 1 :data {:game {:schema 3}}}'),
                inspect('{:version 1 :data {:game {:schema 3 :schema 1}}}'),
                inspect('['.repeat(50000)),
                inspect(' '.repeat(1200000) + '{:version 1 :data {}}'),
                player.inspectProfile(new Uint8Array([255]), ':game', 2),
                inspect('{:version 1 :data {:x (run)}}')
            ];
        }""") == ["valid", "future", "damaged", "damaged", "valid", "damaged", "damaged"]
        key(page, "x")
        page.wait_for_function("""() => player.FS.analyzePath('/saves/arcade/profile.glyphdata').exists &&
            player.FS.readFile('/saves/arcade/profile.glyphdata', {encoding:'utf8'}).includes(':muted true') &&
            !profiles.pending""")
        assert page.evaluate("async () => (await profiles.transaction()).revision") > 0
        contender = context.new_page()
        contender.goto(url)
        wait_for_game(contender, ARCADE)
        expect(contender.locator("#storage")).to_be_visible()
        assert contender.evaluate("profiles.status") == "locked"
        contender.close()
        # Simulate storage failure after issuing the write, before commit.
        assert page.evaluate("""async () => {
            const before = await profiles.transaction();
            const put = IDBObjectStore.prototype.put;
            IDBObjectStore.prototype.put = function (...args) {
                const request = put.apply(this, args);
                this.transaction.abort();
                return request;
            };
            try {
                await profiles.save();
                const after = await profiles.transaction();
                return profiles.status === "locked" &&
                    JSON.stringify(before) === JSON.stringify(after);
            } finally {
                IDBObjectStore.prototype.put = put;
            }
        }""")
        page.reload()
        wait_for_game(page, ARCADE)
        assert ":muted true" in page.evaluate("player.FS.readFile('/saves/arcade/profile.glyphdata', {encoding:'utf8'})")
        page.set_viewport_size({"width": 390, "height": 810})
        tap(page, 350, 145, touch=engine != "firefox")
        wait_for_game(page, "Alpine Rush")
        key(page, "Escape")
        key(page, "Backspace")
        wait_for_game(page, ARCADE)
        page.evaluate("window.dispatchEvent(new Event('blur'))")
        page.evaluate("window.dispatchEvent(new Event('focus'))")
        key(page, "Enter")
        wait_for_game(page, ARCADE)
        page.locator("canvas").evaluate("""canvas => {
            const event = new Event("touchcancel", {bubbles: true});
            canvas.addEventListener("touchcancel", () => { window.leakedCancel = true });
            canvas.dispatchEvent(event);
        }""")
        assert not page.evaluate("window.leakedCancel")
        key(page, "Enter")  # Deliberately resume. A live arcade would open Comet Courier.
        wait_for_game(page, ARCADE)
        key(page, "Enter")
        wait_for_game(page, "Comet Courier")
        key(page, "Escape")
        key(page, "q")
        expect(page.get_by_role("button", name="Replay")).to_be_visible()
        page.get_by_role("button", name="Replay").click()
        wait_for_game(page, ARCADE)

        alternate = url + "?game=games/alternate/game.json"
        dest = directory / "games/alternate"
        before = hashes(directory)
        # Evaluate a profile read in the entry script, before the first update.
        package("sprite-audio", "game.glyph", "arcade", dest)
        with (dest / "game.glyph").open("a", encoding="utf-8") as script:
            script.write("\n(profile/set :read-at-start (profile/get :muted false))\n")
        page.goto(alternate)
        wait_for_game(page, "Sprite Audio")
        assert ":read-at-start true" in page.evaluate(
            "player.FS.readFile('/saves/arcade/profile.glyphdata', {encoding:'utf8'})")
        package("arcade", "comet-courier/game.glyph", "alternate", dest)
        page.reload()
        wait_for_game(page, "Comet Courier")
        assert not page.evaluate("player.FS.analyzePath('/saves/alternate/profile.glyphdata').exists")
        package("sprite-audio", "game.glyph", "alternate", dest)
        assert hashes(directory) == before
        page.reload()
        wait_for_game(page, "Sprite Audio")
        box = page.locator("canvas").bounding_box()
        assert abs(box["width"] / box["height"] - 360 / 640) < 0.01
        key(page, "a")
        page.wait_for_function("player.SDL2.audioContext.state === 'running'")
        check_audio(page)
        (dest / "assets/hit.tone").unlink()
        page.reload()
        expect(page.locator("#status")).to_contain_text("assets/hit.tone")
        # Swap a nested cabinet for a portrait game and exercise a scene-size change.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "arcade"
            shutil.copytree(ROOT / "examples/arcade", root)
            shutil.copytree(ROOT / "examples/sprite-audio", root / "comet-courier", dirs_exist_ok=True)
            package(root, "index.glyph", "portrait-cabinet", dest)
        page.add_init_script("Object.defineProperty(window, 'indexedDB', {get() { throw Error('unavailable') }})")
        page.reload()
        wait_for_game(page, ARCADE)
        expect(page.locator("#storage")).to_be_visible()
        key(page, "Enter")
        wait_for_game(page, "Sprite Audio")
        box = page.locator("canvas").bounding_box()
        assert abs(box["width"] / box["height"] - 360 / 640) < 0.01
        key(page, "Escape")
        key(page, "Backspace")
        wait_for_game(page, ARCADE)
        # Submit both edges and unrelated motion before the next animation frame.
        page.locator("canvas").evaluate("""canvas => {
            const r = canvas.getBoundingClientRect();
            for (const [type, x] of [["mousemove", 350], ["mousedown", 350], ["mouseup", 350], ["mousemove", 10]]) {
                canvas.dispatchEvent(new MouseEvent(type, {
                    bubbles: true, cancelable: true, buttons: type === "mousedown" ? 1 : 0,
                    clientX: r.left + r.width * x / 480, clientY: r.top + r.height * 145 / 360
                }));
            }
        }""")
        wait_for_game(page, "Alpine Rush")
        (dest / "index.glyph").write_text("(broken", encoding="utf-8")
        page.reload()
        expect(page.locator("#status")).to_contain_text("index.glyph")
        assert not errors, errors
        browser.close()
        print(f"{engine} passed", flush=True)


def mobile_smoke(directory, url):
    package("sprite-audio", "game.glyph", "sprite-audio", directory / "games/sprite")
    with sync_playwright() as api:
        browser = api.chromium.launch(channel="chrome", args=["--autoplay-policy=document-user-activation-required"])
        for device in ("iPhone 13", "Pixel 7"):
            context = browser.new_context(**api.devices[device])
            page = context.new_page()
            session = context.new_cdp_session(page)
            page.goto(url + "?game=games/sprite/game.json")
            # Driver evaluations can grant user activation. Observe startup without a gesture.
            startup = session.send("Runtime.evaluate", {
                "expression": """new Promise(resolve => {
                    function observe() {
                        if (!active) return requestAnimationFrame(observe);
                        const box = canvas.getBoundingClientRect();
                        resolve([player.SDL2.audioContext.state, box.x + box.width/2, box.y + box.height/2]);
                    }
                    observe();
                })""",
                "awaitPromise": True, "returnByValue": True, "userGesture": False, "timeout": 30000,
            })
            state, x, y = startup["result"]["value"]
            assert state == "suspended", f"{device} audio started {state} before the first tap"
            check_backing_size(page, 360, 640)
            page.touchscreen.tap(x, y)
            page.wait_for_function("player.SDL2.audioContext.state === 'running'")
            check_audio(page)
            page.goto(url)
            wait_for_game(page, ARCADE)

            # Apply the screen orientation and device pixel ratio as well as the viewport.
            landscape = api.devices[device + " landscape"]
            session.send("Emulation.setDeviceMetricsOverride", {
                **landscape["viewport"], "mobile": True,
                "deviceScaleFactor": landscape["device_scale_factor"],
                "screenOrientation": {"type": "landscapePrimary", "angle": 90},
            })
            page.wait_for_function("matchMedia('(orientation: landscape)').matches")
            check_backing_size(page, 480, 360)
            tap(page, 350, 145, touch=True)
            wait_for_game(page, "Alpine Rush")
            context.close()
            print(f"Chrome {device} emulation passed", flush=True)
        browser.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("player", type=Path)
    parser.add_argument("engines", nargs="+", choices=["chromium", "firefox", "webkit", "chrome-mobile"])
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        site = Path(tmp) / "export"
        site.mkdir()
        for file in ("index.html", "glyph.js", "glyph.wasm"):
            shutil.copyfile(args.player / file, site / file)
        package("arcade", "index.glyph", "arcade", site / "games/arcade")
        with ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=tmp)) as server:
            Thread(target=server.serve_forever, daemon=True).start()
            try:
                for engine in args.engines:
                    url = f"http://127.0.0.1:{server.server_port}/export/"
                    if engine == "chrome-mobile":
                        mobile_smoke(site, url)
                    else:
                        smoke(engine, site, url)
            finally:
                server.shutdown()


if __name__ == "__main__":
    main()
