"""Build a scene that must read its previous counter on the second offline launch."""

from pathlib import Path
import plistlib
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    bundle = work / "bundle"
    bundle.mkdir()
    (bundle / "game.glyph").write_text("""
(game visits :title "Visits" :size [180 320] :initial initial :update update :view view)
(def initial false)
(defn update [dt saved]
  (if saved true (do (profile/set :visits (+ 1 (profile/get :visits 0))) true)))
(defn view [saved] (group (clear "#30473c") (rect :x 20 :y 30 :w 50 :h 60 :color "#fff")))
""")
    archive = work / "Visits.zip"
    subprocess.run(
        [
            sys.executable,
            ROOT / "tools/doctor.py", "ios", "--ensure", "--package",
            bundle,
            work / "Visits.app",
            "--identifier",
            "org.example.visits",
            "--title",
            "Visits",
            "--orientation", "portrait",
            "--archive",
            archive,
        ],
        check=True,
    )
    info = plistlib.loads((work / "Visits.app/Info.plist").read_bytes())
    assert info["UISupportedInterfaceOrientations"] == ["UIInterfaceOrientationPortrait"]
    subprocess.run(
        [sys.executable, ROOT / "tools/check_ios.py", archive, work / "results"], check=True
    )
    for count, visit in enumerate(("first", "restart"), 1):
        screenshot = (work / "results" / (visit + ".png")).read_bytes()
        width, height = struct.unpack_from(">II", screenshot, 16)
        assert height > width, f"{visit} expected portrait, got {width}x{height}"
        text = (work / "results" / (visit + ".glyphdata")).read_text()
        assert f":visits {count}\n" in text, text
