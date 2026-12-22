"""Restart the stock player offline with a pinned image and an independent manifest."""
from functools import partial
from http.server import ThreadingHTTPServer
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from threading import Thread

from playwright.sync_api import sync_playwright, expect
from smoke import ROOT, StaticFiles, package, screenshot

PINK = (255, 32, 128)


def start(api, directory, url, offline=False):
    ctx = api.chromium.launch_persistent_context(directory, offline=offline,
        viewport={"width": 320, "height": 180}, args=["--enable-unsafe-swiftshader"])
    page = ctx.new_page()
    page.on("pageerror", lambda e: print(e))
    page.goto(url)
    expect(page).to_have_title("Light Crossing Album")
    page.wait_for_function("!!navigator.serviceWorker.controller")
    page.wait_for_timeout(450)
    assert page.evaluate("!!(canvas.getContext('webgl2') || canvas.getContext('webgl'))")
    return ctx, page


def press(page, x=240):
    page.mouse.click(x, 90, delay=50)
    page.wait_for_timeout(300)
    return screenshot(page)


def check_tag(page, frozen):
    page.keyboard.down("Space")
    page.wait_for_timeout(120)
    marked = screenshot(page)
    page.keyboard.up("Space")
    square = [i for i in range(320) if frozen.getpixel((i, 90))[0] > frozen.getpixel((i, 90))[2]]
    assert len(square) == 20
    assert square == [i for i in range(320) if marked.getpixel((i, 74)) == (0, 255, 0)]


def run(api, work):
    site = work / "album"
    shutil.copytree(Path(sys.argv[1]), site)
    package("private-images", "game.glyph", "arcade", site / "games/arcade")
    subprocess.run([sys.executable, ROOT / "tools/offline_web.py", site], check=True)
    with ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=work)) as server:
        Thread(target=server.serve_forever, daemon=True).start()
        url = f"http://127.0.0.1:{server.server_port}/album/"
        directory = work / "browser"
        ctx, page = start(api, directory, url)
        assert screenshot(page).getpixel((13, 13)) == PINK
        frozen = press(page)
        assert frozen.getpixel((13, 13)) != PINK and len(frozen.getcolors(57600)) > 12
        loaded = press(page)
        assert loaded.tobytes() == frozen.tobytes(), loaded.getpixel((0, 0))
        check_tag(page, frozen)
        ctx.close()
        # The same app, game and local browser profile on a different origin.
        with ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=work)) as other:
            Thread(target=other.serve_forever, daemon=True).start()
            ctx, page = start(api, directory, f"http://127.0.0.1:{other.server_port}/album/")
            assert screenshot(page).getpixel((13, 13)) == PINK
            ctx.close()
            other.shutdown()
        server.shutdown()

    ctx, page = start(api, directory, url, offline=True)
    assert screenshot(page).tobytes() == frozen.tobytes()
    check_tag(page, frozen)
    # Terminate the page after the new image transaction commits, before
    # delivery of its acknowledgement can initiate the manifest replacement.
    press(page)
    press(page)
    page.evaluate("""() => {
        const put = IDBObjectStore.prototype.put;
        IDBObjectStore.prototype.put = function(...args) {
            if (this.name === "albums") this.transaction.oncomplete = () => window.staged = true;
            return put.apply(this, args);
        };
    }""")
    page.mouse.click(240, 90, delay=50)
    page.wait_for_function("window.staged === true")
    page.close()
    ctx.close()
    ctx, page = start(api, directory, url, offline=True)
    assert screenshot(page).tobytes() == frozen.tobytes()
    check_tag(page, frozen)
    assert press(page).getpixel((13, 13)) == PINK
    other = press(page)
    assert other.tobytes() != frozen.tobytes()
    pair = press(page, 80)
    assert pair.getpixel((150, 155)) == PINK
    for x, image in [(0, other), (160, frozen)]:
        half = pair.crop((x, 45, x + 160, 135))
        for y in range(90):
            for col in range(160):
                assert half.getpixel((col, y)) in {image.getpixel((2*col+i, 2*y+j))
                                                    for i in range(2) for j in range(2)}
    assert press(page).tobytes() == other.tobytes()
    # Abort only the second transaction, after the object save has committed.
    page.evaluate("""() => {
        const put = IDBObjectStore.prototype.put;
        window.writes = 0;
        IDBObjectStore.prototype.put = function(...args) {
            const req = put.apply(this, args);
            if (this.name === "albums" && ++window.writes === 2) this.transaction.abort();
            return req;
        };
    }""")
    assert press(page).getpixel((0, 0)) == (179, 35, 69)
    assert page.evaluate("window.writes") == 2
    ctx.close()

    ctx, page = start(api, directory, url, offline=True)
    assert screenshot(page).tobytes() == frozen.tobytes()
    check_tag(page, frozen)
    press(page)
    press(page)
    page.evaluate("""() => {
        const put = IDBObjectStore.prototype.put;
        IDBObjectStore.prototype.put = function(...args) {
            if (this.name === "albums") throw new DOMException("full", "QuotaExceededError");
            return put.apply(this, args);
        };
    }""")
    assert press(page).getpixel((0, 0)) == (255, 170, 0)
    ctx.close()

    ctx, page = start(api, directory, url, offline=True)
    assert screenshot(page).tobytes() == frozen.tobytes()
    # Evict only private images. The service worker stays installed.
    page.evaluate("""() => new Promise((resolve, reject) => {
        const drop = indexedDB.deleteDatabase('glyph-private-images-v1');
        drop.onsuccess = () => resolve(true);
        drop.onerror = () => reject(drop.error);
    })""")
    ctx.close()
    ctx, page = start(api, directory, url, offline=True)
    assert screenshot(page).getpixel((13, 13)) == PINK
    ctx.close()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work, sync_playwright() as api:
        run(api, Path(work))
