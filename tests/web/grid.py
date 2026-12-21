"""Compare the stock Chromium canvas to the same RGB oracle as native SDL."""
from functools import partial
from http.server import ThreadingHTTPServer
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from threading import Thread

from PIL import Image
from playwright.sync_api import expect, sync_playwright
from smoke import ROOT, StaticFiles, screenshot

sys.path.insert(0, str(ROOT / 'tests'))
from grid_lines import W, H, scenes

player = Path(sys.argv[1])
assert json.loads((player / 'capabilities.json').read_text())['gridLines'] is True
with tempfile.TemporaryDirectory() as work, sync_playwright() as api:
    site = Path(work)
    for name in ('index.html', 'glyph.js', 'glyph.wasm'):
        shutil.copyfile(player / name, site / name)
    source = site / 'source'
    source.mkdir()
    with ThreadingHTTPServer(('127.0.0.1', 0), partial(StaticFiles, directory=work)) as server:
        Thread(target=server.serve_forever, daemon=True).start()
        browser = api.chromium.launch(args=['--enable-unsafe-swiftshader'])
        print('Chromium', browser.version)
        for scene, pixels in scenes():
            (source / 'game.glyph').write_text(scene)
            subprocess.run([sys.executable, ROOT / 'tools/package_web.py', source,
                            'game.glyph', 'arcade', site / 'games/arcade'], check=True)
            page = browser.new_page(viewport=dict(width=W, height=H))
            page.goto(f'http://127.0.0.1:{server.server_port}/')
            expect(page.locator('#status')).to_be_hidden()
            assert page.evaluate("!!(canvas.getContext('webgl2') || canvas.getContext('webgl'))")
            for scale in (1, 2, 1):
                page.set_viewport_size(dict(width=W * scale, height=H * scale))
                page.wait_for_timeout(300)
                image = screenshot(page)
                assert image.size == (W * scale, H * scale)
                expected = Image.frombytes('RGB', (W, H), pixels)
                assert image.tobytes() == expected.resize(image.size, Image.Resampling.NEAREST).tobytes()
            page.close()
        browser.close()
