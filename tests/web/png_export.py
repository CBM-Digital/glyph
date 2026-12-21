"""Use real Chromium input with local substitutes for the OS pickers. No external handoff."""
from functools import partial
from http.server import ThreadingHTTPServer
from io import BytesIO
from pathlib import Path
import base64
import shutil
import sys
import tempfile
from threading import Thread

from PIL import Image
from playwright.sync_api import sync_playwright, expect
from smoke import ROOT, StaticFiles, key, package, screenshot


def test(page, url):
    page.on("pageerror", lambda error: print(error))
    page.add_init_script("""{
      const raf = window.requestAnimationFrame.bind(window);
      window.requestAnimationFrame = cb => {
        function step(t) { if (window.hold) raf(step); else cb(t); }
        return raf(step);
      };
      window.calls = [];
      window.allowed = true;
      Object.defineProperty(document, 'permissionsPolicy', {value:{
        allowsFeature: feature => feature === 'web-share' && window.allowed
      }});
      navigator.canShare = ({files}) => files.length === 1 && files[0].type === "image/png";
      navigator.share = ({files}) => {
        calls.push(['share', navigator.userActivation.isActive]);
        window.payload = files[0];
        return new Promise((ok, fail) => {
          window.cancel = () => fail(new DOMException("closed", "AbortError"));
          window.complete = ok;
        });
      };
      window.showSaveFilePicker = async () => {
        calls.push(['file', navigator.userActivation.isActive]);
        return {createWritable: async () => ({write: async f => window.saved = f, close: async () => {}}),
                getFile: async () => window.damage ? new File([], 'empty') : window.saved};
      };
    }""")
    page.goto(url)
    expect(page).to_have_title("Light Crossing PNG")
    expect(page.locator("#status")).to_be_hidden()
    page.wait_for_timeout(350)
    page.evaluate("window.hold = true")
    world = Image.open(BytesIO(page.screenshot())).convert("RGB")
    page.mouse.move(100, 90)
    page.mouse.down()
    page.evaluate("window.hold = false")
    page.wait_for_timeout(60)
    page.mouse.up()
    page.wait_for_timeout(600)
    preview = screenshot(page)
    assert preview.getpixel((83, 142)) == (0, 108, 137), preview.getpixel((13, 13))
    assert page.evaluate("calls.length") == 0
    page.evaluate("""() => {
      for (const type of ['pointerdown','pointerup']) canvas.dispatchEvent(
        new PointerEvent(type,{bubbles:true,clientX:100,clientY:150,isPrimary:true}));
    }""")
    page.mouse.move(110, 150)
    page.mouse.down()
    page.evaluate("window.dispatchEvent(new Event('blur'))")
    page.mouse.up()
    page.evaluate("window.dispatchEvent(new Event('focus'))")
    page.wait_for_timeout(450)
    assert page.evaluate("calls.length") == 0
    page.mouse.dblclick(110, 150)
    page.wait_for_timeout(120)
    assert page.evaluate("calls") == [["share", True]]
    assert screenshot(page).getpixel((13, 13)) == (255, 204, 85)
    page.mouse.click(120, 45)
    data = page.evaluate("""async () => new Promise(resolve => {
        const reader = new FileReader();
        reader.onload = () => resolve(reader.result.split(',')[1]);
        reader.readAsDataURL(payload);
    })""")
    raw = base64.b64decode(data)
    chunks = []
    offset = 8
    while offset < len(raw):
        chunks.append(raw[offset+4:offset+8])
        offset += 12 + int.from_bytes(raw[offset:offset+4], 'big')
    assert chunks == [b'IHDR', b'IDAT', b'IEND'] and offset == len(raw)
    png = Image.open(BytesIO(raw))
    assert png.mode == "RGB" and png.size == (960, 540)
    for y in range(180):
        for x in range(320):
            if 12 <= x < 44 and 12 <= y < 20:
                world.putpixel((x, y), world.getpixel((0, y)))
    assert png.tobytes() == world.resize(png.size, Image.Resampling.NEAREST).tobytes()
    page.evaluate("cancel()")
    page.wait_for_timeout(500)
    assert screenshot(page).getpixel((13, 13)) == (255, 144, 128)
    page.mouse.click(185, 150)
    page.wait_for_timeout(500)
    assert page.evaluate("calls[1]") == ["file", True]
    assert screenshot(page).getpixel((13, 13)) == (66, 238, 145)
    page.evaluate("window.damage = true")
    page.mouse.click(185, 150)
    page.wait_for_timeout(500)
    assert screenshot(page).getpixel((13, 13)) == (215, 38, 97)
    page.mouse.click(110, 150)
    page.evaluate("complete()")
    page.wait_for_timeout(500)
    assert screenshot(page).getpixel((13, 13)) == (104, 197, 255)
    page.evaluate("window.allowed = false")
    page.mouse.click(110, 150)
    page.wait_for_timeout(500)
    assert page.evaluate("calls.length") == 4
    page.mouse.click(40, 50)
    page.wait_for_timeout(150)
    assert screenshot(page).getpixel((13, 13)) == (255, 32, 128)


def test_stacked_export(page, url):
    # The child has no PNG. Its first presentation retires the canvas File.
    page.goto(url)
    expect(page.locator("#status")).to_be_hidden()
    page.wait_for_timeout(350)
    page.mouse.click(100, 90, delay=60)
    page.wait_for_timeout(600)
    page.mouse.click(110, 150)
    page.wait_for_timeout(300)
    assert screenshot(page).getpixel((13, 13)) == (17, 34, 51)
    page.evaluate("window.original = payload; complete()")
    page.wait_for_timeout(500)
    key(page, "Enter")
    page.wait_for_timeout(250)
    assert screenshot(page).getpixel((13, 13)) == (104, 197, 255)
    page.mouse.click(185, 150)
    page.wait_for_function("!!window.saved")
    assert page.evaluate("""async () => {
        const a = new Uint8Array(await original.arrayBuffer());
        const b = new Uint8Array(await saved.arrayBuffer());
        return a.length === b.length && a.every((v, i) => v === b[i]);
    }""")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work, sync_playwright() as api:
        site = Path(work) / "player"
        shutil.copytree(Path(sys.argv[1]), site)
        package("png-export", "game.glyph", "arcade", site / "games/arcade")
        fixture = Path(work) / "stacked"
        fixture.mkdir()
        source = (ROOT / "examples/png-export/game.glyph").read_text()
        (fixture / "game.glyph").write_text(source.replace(
            "(= (png-status p) :busy) s",
            '(= (png-status p) :busy) (do (navigation/push "child.glyph") s)'))
        (fixture / "child.glyph").write_text("""
            (game child :title "Child" :size [320 180] :initial 0 :update step :view view)
            (defn step [dt n] (do (if (pressed? :confirm) (navigation/pop) nil) n))
            (defn view [n] (clear "#112233"))""")
        package(fixture, "game.glyph", "stacked", site / "games/stacked")
        with ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=work)) as server:
            Thread(target=server.serve_forever, daemon=True).start()
            browser = api.chromium.launch(args=["--enable-unsafe-swiftshader"])
            try:
                page = browser.new_page(viewport={"width":320,"height":180})
                url = f"http://127.0.0.1:{server.server_port}/player/"
                test(page, url)
                test_stacked_export(page, url + "?game=games/stacked/game.json")
            finally:
                browser.close()
                server.shutdown()
