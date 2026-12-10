"""Build a scene that must read its previous counter on the second offline launch."""

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    bundle = work / "bundle"
    bundle.mkdir()
    (bundle / "game.glyph").write_text("""
(game visits :title "Visits" :size [320 180] :initial initial :update update :view view)
(def initial false)
(defn update [dt saved]
  (if saved true (do (profile/set :visits (+ 1 (profile/get :visits 0))) true)))
(defn view [saved] (group (clear "#30473c") (rect :x 20 :y 30 :w 50 :h 60 :color "#fff")))
""")
    archive = work / "Visits.zip"
    subprocess.run(
        [
            sys.executable,
            ROOT / "tools/package_ios.py",
            bundle,
            work / "Visits.app",
            "--identifier",
            "org.example.visits",
            "--title",
            "Visits",
            "--archive",
            archive,
        ],
        check=True,
    )
    subprocess.run(
        [sys.executable, ROOT / "tools/check_ios.py", archive, work / "results"], check=True
    )
    for count, visit in enumerate(("first", "restart"), 1):
        text = (work / "results" / (visit + ".glyphdata")).read_text()
        assert f":visits {count}\n" in text, text
