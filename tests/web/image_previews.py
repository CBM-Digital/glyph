"""Check five retained previews, archive traffic and nearest integer presentation."""
from functools import partial
from http.server import ThreadingHTTPServer
import json
from pathlib import Path
import shutil
import sys
import tempfile
from threading import Thread
from time import monotonic

from PIL import Image
from playwright.sync_api import expect, sync_playwright
from smoke import StaticFiles, package, screenshot


def exercise(page, url):
    page.add_init_script("""{
      window.albumReads = 0;
      const get = IDBObjectStore.prototype.get;
      IDBObjectStore.prototype.get = function(...args) {
        if (this.name === "albums") window.albumReads++;
        return get.apply(this, args);
      };
    }""")
    page.on("pageerror", lambda e: print(e))
    page.on("console", lambda m: print(m.text) if m.type == "error" else None)
    page.goto(url)
    expect(page).to_have_title("Colour Studies", timeout=30000)
    expect(page.locator("#status")).to_be_hidden()
    assert page.evaluate("!!(canvas.getContext('webgl2') || canvas.getContext('webgl'))")

    def ready():
        deadline = monotonic() + 20
        while monotonic() < deadline:
            image = screenshot(page)
            if image.getpixel((314, 115)) == (255, 243, 201):
                return image
        raise AssertionError(image.getcolors())

    base = ready()
    reads = page.evaluate("albumReads")
    assert reads > 0
    for x, y, w, h, color in [(20,20,160,90,'135469'), (428,20,192,108,'a44036'),
                              (20,223,208,117,'40509e'), (460,250,160,90,'097255'),
                              (216,121,208,117,'a55111')]:
        rgb = tuple(bytes.fromhex(color))
        assert base.getpixel((x, y)) == base.getpixel((x+w-1, y+h-1)) == rgb, (x,y,base.getpixel((x,y)),base.getpixel((x+w-1,y+h-1)))
        assert base.getpixel((x+w, y)) != rgb and base.getpixel((x, y+h)) != rgb
    assert base.getpixel((25,20)) == (78,127,143)
    assert base.getpixel((15,16)) == (255,243,201)
    for scale in [2, 4, 1]:
        page.set_viewport_size(dict(width=640*scale, height=360*scale))
        page.wait_for_timeout(300)
        frame = screenshot(page)
        assert frame.tobytes() == base.resize(frame.size, Image.Resampling.NEAREST).tobytes()
        assert frame.size == (640*scale,360*scale)
    for original in [True, False]:
        page.mouse.click(100, 100, delay=80)
        page.wait_for_timeout(200)
        frame = screenshot(page)
        if original:
            assert frame.getpixel((23,0)) == (255,255,255)
        else:
            assert frame.tobytes() == base.tobytes()
    assert page.evaluate("albumReads") == reads
    page.evaluate("""(canvas.getContext('webgl2') || canvas.getContext('webgl'))
                     .getExtension('WEBGL_lose_context').loseContext()""")
    expect(page.locator("#status")).to_contain_text("Graphics context lost")
    page.reload()
    expect(page.locator("#status")).to_be_hidden()
    assert ready().tobytes() == base.tobytes()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work, sync_playwright() as api:
        site = Path(work) / "player"
        shutil.copytree(Path(sys.argv[1]), site)
        assert json.loads((site / "capabilities.json").read_text())["imagePreviews"]
        package("image-previews", "game.glyph", "arcade", site / "games/arcade")
        with ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=site)) as server:
            Thread(target=server.serve_forever, daemon=True).start()
            browser = api.chromium.launch(args=["--enable-unsafe-swiftshader"])
            exercise(browser.new_page(viewport={"width":640, "height":360}),
                     f"http://127.0.0.1:{server.server_port}/")
            browser.close()
            server.shutdown()
