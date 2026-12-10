"""Install the stock CLI in a temporary game bundle and verify profile isolation."""
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile


with tempfile.TemporaryDirectory() as temp:
    root = Path(temp).resolve()
    contents = root / "Clock Test.app/Contents"
    player = contents / "MacOS/Player"
    resources = contents / "Resources"
    player.parent.mkdir(parents=True)
    resources.mkdir()
    shutil.copy2(sys.argv[1], player)
    info = dict(CFBundleExecutable="Player", CFBundleIdentifier="test.glyph.clock",
                CFBundlePackageType="APPL", GlyphEntry="scene.glyph",
                GlyphProfileDirectory="Clock Test", GlyphProfileFile="visit.glyphdata")
    (resources / "scene.glyph").write_text("""
(game clock :pause :game :title "Clock" :size [320 180] :initial initial :update update :view view)
(def initial {:saved false})
(defn update [dt state]
  (if (:saved state) state
    (do (profile/set :clock (time/now)) {:saved true})))
(defn view [state] (group (clear "#123456")))
""")
    env = dict(os.environ, HOME=temp, TZ="UTC", SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    env.pop("GLYPH_PROFILE_PATH", None)

    def launch(*args, error=None):
        (contents / "Info.plist").write_bytes(plistlib.dumps(info))
        proc = subprocess.run([player, "--frames", "30", *args], env=env, cwd=root,
                              capture_output=True, text=True, timeout=20)
        if error:
            assert proc.returncode == 1 and error in proc.stderr, proc.stderr
        else:
            assert proc.returncode == 0, proc.stderr

    launch()
    profile = root / "Library/Application Support/Clock Test/visit.glyphdata"
    original = profile.read_bytes()
    assert b":year " in original
    preview = root / "preview"
    preview.mkdir()
    launch("--lab-session", preview, error="Invalid preview clock")
    (preview / "clock.txt").write_text("1709164800 0 0\n")
    launch("--lab-session", preview)
    visit = (preview / "test-visit.glyphdata").read_text()
    assert all(field in visit for field in (":year 2024", ":month 2", ":day 29", ":day-of-year 60")), visit
    assert profile.read_bytes() == original
    info["GlyphProfileFile"] = "../escape"
    launch(error="single bundle path component")
