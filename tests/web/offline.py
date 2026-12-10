"""Boot the stock player at a nested URL, reject a torn update and reopen offline."""
from functools import partial
from http.server import ThreadingHTTPServer
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from threading import Thread

from playwright.sync_api import sync_playwright
from smoke import ROOT, ARCADE, StaticFiles, package, wait_for_game


def finalize(site):
    subprocess.run([sys.executable, ROOT / "tools/offline_web.py", site], check=True)
    return (site / "offline-version.json").read_bytes()


with tempfile.TemporaryDirectory() as work, sync_playwright() as api:
    site = Path(work) / "nested"
    shutil.copytree(ROOT / "build/web/player", site)
    package("arcade", "index.glyph", "arcade", site / "games/arcade")
    first = finalize(site)
    assert first == finalize(site)
    server = ThreadingHTTPServer(("127.0.0.1", 0), partial(StaticFiles, directory=work))
    Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_port}/nested/"
    profile = Path(work) / "browser"
    ctx = api.chromium.launch_persistent_context(profile)
    page = ctx.new_page()
    page.goto(url)
    wait_for_game(page, ARCADE)
    page.wait_for_function("!!navigator.serviceWorker.controller")
    (site / "new file.txt").write_text("expected")
    assert first != finalize(site)
    (site / "new file.txt").write_text("wrong")
    state = page.evaluate("""async () => {
        const {version} = await (await fetch('./offline-version.json')).json();
        const reg = await navigator.serviceWorker.register('./web-offline.js?v=' + version);
        const worker = reg.installing;
        if (!worker) return 'missing';
        return new Promise(resolve => {
            const check = () => {
                if (['redundant', 'activated'].includes(worker.state)) resolve(worker.state);
            };
            worker.onstatechange = check;
            check();
        });
    }""")
    assert state == "redundant", state
    ctx.close()
    server.shutdown()
    server.server_close()
    ctx = api.chromium.launch_persistent_context(profile, offline=True)
    page = ctx.new_page()
    page.goto(url + "?restart=1")
    wait_for_game(page, ARCADE)
    ctx.close()
    print("Stock offline restart survived a corrupt release")
