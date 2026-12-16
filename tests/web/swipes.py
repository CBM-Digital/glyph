"""Run after tools/build-web.sh. Optional argument selects another built checkout."""
from functools import partial
from http.server import ThreadingHTTPServer
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from threading import Thread

from playwright.sync_api import sync_playwright
from smoke import ROOT, StaticFiles

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else ROOT
with tempfile.TemporaryDirectory() as work, sync_playwright() as api:
    site = Path(work) / "site"
    config = dict(id="swipes", entry="game.glyph", size=[640, 360], title="Swipe trace")
    subprocess.run([sys.executable, root / "tools/export_web.py", Path(__file__).with_suffix(""), site],
                   input=json.dumps(config), text=True, check=True)
    with ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=site)) as server:
        Thread(target=server.serve_forever, daemon=True).start()
        browser = api.chromium.launch()
        page = browser.new_page(service_workers="block", has_touch=True,
                                viewport={"width": 640, "height": 360})
        page.on("console", lambda msg: print(msg.text) if msg.type == "error" else None)
        page.goto(f"http://127.0.0.1:{server.server_port}/")
        page.wait_for_function("active && persistent", timeout=5000)
        page.evaluate("""() => {
          window.rows = [];
          player.saveProgress = () => rows.push(player.FS.readFile(
            '/saves/swipes/profile.glyphdata', {encoding:'utf8'}));
          window.send = (touch, kind, x, y) => {
            const point = {clientX:x, clientY:y, target:canvas, identifier:42};
            if (touch) {
              const contact = new Touch(point);
              canvas.dispatchEvent(new TouchEvent('touch' + kind, {bubbles:true,
                changedTouches:[contact], touches:['end','cancel'].includes(kind) ? [] : [contact]}));
            } else {
              canvas.dispatchEvent(new MouseEvent('mouse' + ({start:'down',move:'move',end:'up'})[kind],
                {...point, bubbles:true, buttons:['end','cancel'].includes(kind) ? 0 : 1}));
            }
          };
        }""")
        def trace(count):
            page.wait_for_function(f"rows.length >= {count}", timeout=5000)
            rows = page.evaluate("rows.slice(0, " + str(count) + ")")
            result = []
            for raw in rows:
                tick, pressed, held, released, x, y, *flags = raw.split("[")[1].split("]")[0].split()
                directions = [d for d, flag in zip("LRUD", flags) if flag == "true"]
                row = (pressed == "true", held == "true", released == "true",
                       round(float(x)), round(float(y)), "".join(directions))
                print(tick, *row)
                result.append(row)
            return result

        tap = (300, 180, "")
        left = (170, 180, "L")
        right = (430, 180, "R")
        for touch in (False, True):
            print("touch" if touch else "mouse", "tick pressed held released x y LRUD")
            for burst in [[tap, left], [left, tap], [left, right], [tap, right, tap, left,
                          (300, 70, "U"), (300, 290, "D"), tap]]:
                # A single JS task prevents a presentation between contacts.
                page.evaluate("""([touch, burst]) => {
                  rows.length = 0;
                  for (const [x,y] of burst) {
                    if (!touch) send(false,'move',300,180);
                    send(touch,'start',300,180);
                    send(touch,'move',x,y);
                    send(touch,'end',x,y);
                  }
                }""", [touch, burst])
                expected = []
                for x, y, direction in burst:
                    expected.extend([(True, True, False, 300, 180, ""),
                                     (False, False, True, x, y, direction)])
                expected.append((False, False, False, x, y, ""))
                assert trace(len(expected)) == expected

        for interruption in ("cancel", "exit", "blur"):
            print(interruption)
            page.evaluate("""() => { rows.length=0; send(true,'start',300,180); }""")
            assert trace(1)[0][:3] == (True, True, False)
            page.evaluate("""mode => {
              rows.length=0;
              if (mode==='cancel') send(true,'cancel',170,180);
              if (mode==='exit') send(true,'move',0,180);
              if (mode==='blur') {
                window.dispatchEvent(new Event('blur'));
                window.dispatchEvent(new Event('focus'));
              }
              if (mode!=='cancel') send(true,'end',170,180);
              if (mode==='exit') { send(true,'start',300,180); send(true,'end',300,180); }
            }""", interruption)
            if interruption != "exit":
                # Suspension clears controls when the game receives :suspend.
                assert trace(1)[0] == (False, False, False, 0, 0, "")
                page.evaluate("""() => {
                  rows.length=0;
                  send(true,'start',300,180);
                  send(true,'end',300,180);
                }""")
            assert trace(3) == [(True, True, False, 300, 180, ""),
                                (False, False, True, 300, 180, ""),
                                (False, False, False, 300, 180, "")]
        browser.close()
        server.shutdown()
