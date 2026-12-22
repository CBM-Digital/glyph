"""Check decoded Chromium presentations, with RAF gated only around the press."""
from functools import partial
from http.server import ThreadingHTTPServer
from io import BytesIO
from pathlib import Path
import shutil
import sys
import tempfile
from threading import Thread

from PIL import Image, ImageDraw
from playwright.sync_api import expect, sync_playwright
from smoke import ROOT, StaticFiles, package


def exercise(page, url, controls=False):
    page.add_init_script("""{
      const raf = window.requestAnimationFrame.bind(window);
      window.requestAnimationFrame = cb => {
        function step(t) { if (window.hold) raf(step); else cb(t); }
        return raf(step);
      };
    }""")
    page.goto(url)
    expect(page).to_have_title("Light Crossing", timeout=30000)
    expect(page.locator("#status")).to_be_hidden()
    assert page.evaluate("!!(canvas.getContext('webgl2') || canvas.getContext('webgl'))")

    def pixels():
        return Image.open(BytesIO(page.screenshot())).convert("RGB")

    sizes = [(320, 180)] if controls else [(320, 180), (773, 491), (640, 360)]
    if not controls:
        page.set_viewport_size(dict(width=320, height=180))
        page.wait_for_timeout(300)
        page.evaluate("window.hold = true")
        before = pixels()
        page.keyboard.down("Space")
        page.evaluate("window.hold = false")
        page.wait_for_timeout(180)
        page.keyboard.up("Space")
        marked = pixels()
        square = [i for i in range(320) if before.getpixel((i, 90))[0] > before.getpixel((i, 90))[2]]
        assert len(square) == 20
        assert square == [i for i in range(320) if marked.getpixel((i, 74)) == (0, 255, 0)]
        assert before.crop((0, 80, 320, 100)).tobytes() == marked.crop((0, 80, 320, 100)).tobytes()
        page.keyboard.press("Space")
        page.wait_for_timeout(180)
    for w, h in sizes:
        page.set_viewport_size(dict(width=w, height=h))
        page.wait_for_timeout(300)
        moving = pixels()
        page.wait_for_timeout(120)
        page.evaluate("window.hold = true")
        before = pixels()
        assert moving.tobytes() != before.tobytes()
        page.mouse.move(100, 90)
        page.mouse.down()
        page.evaluate("window.hold = false")
        page.wait_for_timeout(150)
        page.mouse.up()
        after = pixels()
        expected = before.copy()
        pink = (255, 32, 128)
        assert pink in {color for _, color in before.getcolors(w * h)}
        for y in range(h):
            for x in range(w):
                if before.getpixel((x, y)) == pink:
                    expected.putpixel((x, y), before.getpixel((w // 4, y)))
        if controls:
            ImageDraw.Draw(expected).rectangle((60, 20, 67, 27), fill=(0, 255, 0))
        assert expected.tobytes() == after.tobytes(), (w, h)
        page.evaluate("window.dispatchEvent(new Event('blur'))")
        page.wait_for_timeout(80)
        page.evaluate("window.dispatchEvent(new Event('focus'))")
        page.wait_for_timeout(100)
        assert pixels().tobytes() == after.tobytes()
        if controls:
            return
        if w == 320:
            page.set_viewport_size(dict(width=773, height=491))
            page.wait_for_timeout(150)
            page.set_viewport_size(dict(width=w, height=h))
            page.wait_for_timeout(150)
            assert pixels().tobytes() == after.tobytes()
        page.mouse.click(100, 90)
        page.wait_for_timeout(150)
        assert pink in {color for _, color in pixels().getcolors(w * h)}
    page.mouse.click(100, 90)
    page.wait_for_timeout(150)
    assert pink not in {color for _, color in pixels().getcolors(w * h)}
    page.evaluate("""(canvas.getContext('webgl2') || canvas.getContext('webgl'))
                     .getExtension('WEBGL_lose_context').loseContext()""")
    expect(page.locator("#status")).to_contain_text("Graphics context lost")
    page.reload()
    expect(page.locator("#status")).to_be_hidden()
    page.wait_for_timeout(300)
    assert pink in {color for _, color in pixels().getcolors(w * h)}


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp, sync_playwright() as api:
        site = Path(tmp)
        for file in ("index.html", "glyph.js", "glyph.wasm"):
            shutil.copyfile(Path(sys.argv[1]) / file, site / file)
        package("capture", "game.glyph", "arcade", site / "games/arcade")
        with ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=tmp)) as server:
            Thread(target=server.serve_forever, daemon=True).start()
            browser = api.chromium.launch(args=["--enable-unsafe-swiftshader"])
            try:
                url = f"http://127.0.0.1:{server.server_port}/"
                exercise(browser.new_page(), url)
                fixture = site / "fixture"
                fixture.mkdir()
                source = (ROOT / "examples/capture/game.glyph").read_text()
                source = source.replace(":initial", ':assets {:icon "icon.png"} :initial')
                source = source.replace("(draw-image (:photo state))",
                    "(group (draw-image (:photo state)) "
                    "(camera :x 10 :y 0 :zoom 1 (sprite :image :icon :x 70 :y 20)))")
                (fixture / "game.glyph").write_text(source)
                Image.new("RGB", (8, 8), (0, 255, 0)).save(fixture / "icon.png")
                package(fixture, "game.glyph", "controls", site / "games/controls")
                exercise(browser.new_page(), url + "?game=games/controls/game.json", True)
            finally:
                browser.close()
                server.shutdown()
