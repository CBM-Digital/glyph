"""Black-box scenario isolation and deterministic replay."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

glyph = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    personal = root / "personal"
    personal.write_text("untouched")
    env = dict(os.environ, GLYPH_PROFILE_PATH=str(personal), TMPDIR=directory)
    fixture = root / "save"
    backup = root / "save.bak"
    data = "{:version 1 :data {:score 7}}"
    fixture.write_text(data)
    backup.write_text(data)
    (root / "game.glyph").write_text("""
(game counter :profile-schema 1 :title "Counter" :size [64 64]
  :initial initial :update advance :view draw)
(def initial [(profile/status) (profile/get :score 0) 0 (rand-int 100)])
(defn advance [dt s]
  (if (pressed? :add) (profile/set :score 9) nil)
  [(nth s 0) (profile/get :score 0) (+ (nth s 2) (if (pressed? :add) 1 0))
   (nth s 3) (:epoch (time/now))])
(defn draw [s] (do (music/stop) (clear "#000")))
""")
    scenario = root / "scenario.glyph"
    normal = """
(test "counter" (fn []
  (test/start "game.glyph" {:seed 42 :epoch 0 :fixture "save"})
  (test/eq (nth (test/state) 1) 7)
  (test/play [[:key :add]])
  (test/eq (nth (test/state) 0) :ready)
  (bench/run)
  (test/eq (nth (test/state) 1) 9)
  (test/eq (nth (test/state) 2) 1)
  (test/eq (nth (test/state) 4) 22)))
"""

    def run(source, code=0, *args):
        scenario.write_text(source)
        result = subprocess.run([glyph, "benchmark", scenario, *args], env=env, cwd=root,
                                text=True, capture_output=True, timeout=30)
        assert result.returncode == code, result
        assert personal.read_text() == "untouched" and backup.read_text() == data
        assert not list(root.glob("glyph-benchmark-*"))
        return result.stdout + result.stderr

    first = run(normal)
    assert first == run(normal) and "1322 ticks 1320 commands 1320 audio" in first
    assert fixture.read_text() == data
    run(normal.replace(':fixture "save"', '').replace('1) 7', '1) 0'))
    run(normal.replace('(test/eq (nth (test/state) 0) :ready)', ''), 1)
    fixture.write_text("damaged")
    assert ":recovered" in run(normal, 1)
    assert fixture.read_text() == "damaged"
