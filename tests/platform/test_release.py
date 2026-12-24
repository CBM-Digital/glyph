import os
from unittest.mock import patch
from pathlib import Path
import sys
import tempfile
import unittest
import wave

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from glyph_assets import stage_assets, runtime_manifest, replace_all
from package_windows import resources
from release_files import archive, publish
from release_targets import smoke, setup
from release_smoke import png


class Release(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.src = self.root / "source"
        self.src.mkdir()
        self.out = self.root / "out"
        (self.src / "file").write_bytes(b"fixture")
        for name, count in (("a.wav", 4410), ("b.wav", 48000)):
            with wave.open(str(self.src / name), "wb") as f:
                f.setparams((2, 2, 44100, 0, "NONE", ""))
                f.writeframes(bytes(count * 4))

    def test_audio(self):
        manifest = dict(a={"path": "a.wav", "release-vorbis": 0}, b="b.wav",
                        c={"path": "file", "tags": [1, 2]})
        self.assertEqual(runtime_manifest(manifest)["a"], "a.wav")
        self.assertEqual(runtime_manifest([{"path": "file"}]), [{"path": "file"}])
        runtime, report = stage_assets(self.src, self.out, manifest, quality="marked", pcm=dict(channels=2))
        self.assertEqual(runtime, dict(a="a.ogg", b="b.wav", c=manifest["c"]))
        self.assertEqual(report[0]["frames"], 4410)
        self.assertEqual(report[1]["source"], report[1]["output"])
        _, other = stage_assets(self.src, self.root / "other", manifest, quality={"b": 10})
        self.assertEqual(other[1]["frames"], 48000)
        self.assertIn("ffmpeg version", other[1]["encoder"])
        for kwargs in (dict(quality=11), dict(quality={"a": False}), dict(pcm={"channels": 1})):
            with self.assertRaises(ValueError):
                stage_assets(self.src, self.root / "bad", manifest, **kwargs)

    def test_incremental(self):
        self.out.mkdir()
        keep = self.out / "mine"
        keep.write_text("other")
        def stage(names):
            stage_assets(self.src, self.out, names, incremental=True)
        stage(["file", "a.wav"])
        (self.src / "file").write_bytes(b"changed")
        stage(["file"])
        self.assertFalse((self.out / "a.wav").exists())
        self.assertEqual((self.out / "file").read_bytes(), b"changed")
        (self.out / "file").write_text("edited")
        with self.assertRaises(ValueError):
            stage(["file"])
        self.assertEqual(keep.read_text(), "other")
        for path in ("../file", "C:/x", "/absolute", "folder\\file", "CON.txt", "a//x"):
            with self.assertRaises(ValueError):
                stage([path])

    def test_zip_and_publication(self):
        first = self.root / "one.zip"
        second = self.root / "two.zip"
        archive(self.src, first, True)
        (self.src / "file").touch()
        archive(self.src, second, True)
        self.assertEqual(first.read_bytes(), second.read_bytes())
        receipt = dict(target="web", payload="source", game=dict(id="test", identifier="org.example.test"))
        root = self.root / "package"
        root.mkdir()
        self.src.rename(root / "source")
        publish(root, receipt, self.out)
        (self.out / "extra").write_text("other")
        with self.assertRaises(ValueError):
            publish(root, receipt, self.out)
        with self.assertRaises(OSError):
            replace_all([(first, second, self.root / "backup"),
                         (self.root / "missing", self.out, self.root / "backup2")])
        self.assertEqual(first.read_bytes(), second.read_bytes())
        self.assertTrue((self.out / "extra").exists())

    def test_windows_environment(self):
        with patch.dict(os.environ, {"SYSTEMROOT": "TestRoot"}, clear=True), \
                patch("subprocess.run") as command:
            command.return_value.returncode = 0
            command.return_value.stderr = b""
            smoke(self.src, "windows", dict(executable="Player", profileFile="test"))
            self.assertEqual(command.call_count, 2)
            self.assertEqual(command.call_args.kwargs["env"]["PATH"], str(Path("TestRoot/System32")))
            self.assertEqual(len(command.call_args.args[0]), 1)

    def test_mac_setup(self):
        env = self.root / "env"
        with patch.dict(os.environ, {"GITHUB_ENV": str(env)}, clear=True), \
                patch("subprocess.run") as command, patch("subprocess.check_output", return_value="/brew/readline"):
            setup("mac")
            self.assertIn("readline", command.call_args.args[0])
            self.assertEqual(env.read_text().strip(), "PKG_CONFIG_PATH=/brew/readline/lib/pkgconfig")

    @unittest.skipIf(os.name == "nt", "Windows symlink creation may need privileges")
    def test_links(self):
        (self.src / "link").symlink_to(self.src / "file")
        with self.assertRaises(ValueError):
            stage_assets(self.src, self.out, ["link"])
        self.out.mkdir()
        (self.out / "file").symlink_to(self.src / "file")
        with self.assertRaises(ValueError):
            stage_assets(self.src, self.out, ["file"], incremental=True)

    def test_icon(self):
        icon = self.src / "test.png"
        icon.write_bytes(png())
        resources(self.out, dict(title="Test", executable="Test Game", entry="game.glyph",
                                 version="1.2", build=4, profileFile="save", profileDirectory="Test"), icon)
        self.assertEqual((self.out / "Game.ico").read_bytes()[22:], png())
        self.assertIn("FILEVERSION 1,2,0,4", (self.out / "Game.rc").read_text())


if __name__ == "__main__":
    unittest.main()
