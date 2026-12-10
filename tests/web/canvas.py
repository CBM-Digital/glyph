"""Exercise a fixed game, a failed startup write and an isolated embedded scene."""

import base64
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

with tempfile.TemporaryDirectory() as work, sync_playwright() as api:
    site = Path(work) / "nested"
    game = ROOT / "examples/moving-rect"
    config = dict(
        id="sample",
        entry="game.glyph",
        size=[360, 640],
        title="Test </script>",
        retry={"retry.glyph": base64.b64encode((game / "game.glyph").read_bytes()).decode()},
    )
    subprocess.run(
        [sys.executable, ROOT / "tools/export_web.py", game, site],
        input=json.dumps(config),
        text=True,
        check=True,
    )
    with ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=work)) as server:
        Thread(target=server.serve_forever, daemon=True).start()
        browser = api.chromium.launch()
        page = browser.new_page(service_workers="block")
        page.goto(f"http://127.0.0.1:{server.server_port}/nested/?game=bogus")
        page.wait_for_function("active && persistent && !pendingSave")
        assert page.evaluate("config.title") == config["title"]
        before = page.evaluate("profiles.transaction()")
        (site / "game/game.glyph").write_text("(profile/set :sentinel true)\n(unknown-function)")
        page.reload()
        page.wait_for_function("active && !persistent && hostGate === 'locked'")
        assert page.evaluate("""player.FS.readFile('/saves/sample/profile.glyphdata',
                             {encoding:'utf8'}).includes(':sentinel true')""")
        assert page.evaluate("profiles.transaction()") == before
        assert not page.locator("body").inner_text().strip()
        (site / "game/game.json").write_text(
            json.dumps(dict(id="wrong", entry="game.glyph", files=["game.glyph"]))
        )
        page.reload()
        page.wait_for_function("active && !persistent && hostGate === 'locked'")
        assert page.evaluate("typeof profiles === 'undefined'")
        browser.close()
        server.shutdown()
        print("Canvas launch, failed-entry rollback and fixed identity passed")
