"""Check that a different build cannot satisfy a pinned game contract."""

from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from doctor import INFO, require
from build_record import ROOT, player_record, source, verify_player, write
from mobile_record import packaging, receipt, verify_package


class PlayerContract(unittest.TestCase):
    def test_requirements(self):
        needs = {"api": 1, "common": ["gamePause"], "web": ["bundleLoader"]}
        report = dict(
            version=INFO["version"],
            api=1,
            revision="a" * 40,
            target="web",
            gamePause=True,
            bundleLoader=True,
        )
        require("web", report, needs, "a" * 40)
        with self.assertRaisesRegex(ValueError, "windowFps"):
            require("web", report, {"common": ["windowFps"]}, "a" * 40)
        require("web", report | {"windowFps": True}, {"common": ["windowFps"]}, "a" * 40)
        with self.assertRaisesRegex(ValueError, "gridLines"):
            require("web", report, {"common": ["gridLines"]}, "a" * 40)
        for key, wrong in (
            ("version", "old"),
            ("revision", "b" * 40),
            ("target", "desktop"),
            ("api", 0),
            ("gamePause", False),
            ("bundleLoader", "true"),
        ):
            with self.subTest(key=key), self.assertRaises(ValueError):
                require("web", report | {key: wrong}, needs, "a" * 40)

    def test_web_receipt(self):
        with tempfile.TemporaryDirectory() as work:
            build = Path(work)
            player = build / "player"
            player.mkdir()
            (build / "CMakeCache.txt").write_text(
                f"CMAKE_HOME_DIRECTORY:INTERNAL={ROOT}\nCMAKE_BUILD_TYPE:STRING=Release\n"
                "CMAKE_GENERATOR:INTERNAL=Ninja\nGLYPH_PLAYER_COMPILER:INTERNAL=test\n"
                "GLYPH_WEB_WASM_EXCEPTIONS:BOOL=ON\n")
            selection = dict(revision="a" * 40, dirty=False, sourceFingerprint="b" * 64)
            report = dict(target="web", revision=selection["revision"], version=INFO["version"],
                          api=INFO["api"], bundleLoader=True)
            write(build / "glyph-features.json", report)
            write(player / "capabilities.json", report)
            for name in ("glyph.js", "glyph.wasm", "index.html"):
                (player / name).write_text(name)
            receipt = player_record("web", build, "Release", player / "glyph.js", selection)
            path = player / "build-record.json"
            write(path, receipt)
            self.assertEqual(verify_player("web", build, "Release", selection), receipt)
            for name in receipt["artifacts"]:
                artifact = player / name
                original = artifact.read_bytes()
                artifact.write_bytes(b"other build")
                with self.subTest(name=name), self.assertRaises(ValueError):
                    verify_player("web", build, "Release", selection)
                artifact.write_bytes(original)
            for key, value in (("schema", 99), ("target", "desktop"), ("dirty", True),
                               ("buildFingerprint", "0" * 64)):
                write(path, receipt | {key: value})
                with self.subTest(field=key), self.assertRaises(ValueError):
                    verify_player("web", build, "Release", selection)

    def test_mobile_outputs(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            game = root / "assets"
            game.mkdir()
            (game / "game.glyph").write_text("fixture")
            app = root / "Rect.app"
            archive = root / "Rect.zip"
            apk = root / "Rect.apk"
            ios = dict(output=app, bundle=game, archive=archive)
            android = dict(output=apk, bundle=game, optimized=True)
            selected = source()
            with packaging("ios", ios):
                app.mkdir()
                (app / "glyph_ios").write_bytes(b"fixture")
                archive.write_bytes(b"archive")
            with packaging("android", android):
                apk.write_bytes(b"package")
            for target, args, files in [("ios", ios, [archive, app / "glyph_ios"]),
                                        ("android", android, [apk])]:
                saved = verify_package(target, args, selected)
                self.assertEqual(saved["sourceFingerprint"], selected["sourceFingerprint"])
                for artifact in files:
                    original = artifact.read_bytes()
                    artifact.write_bytes(b"replaced")
                    with self.assertRaises(ValueError):
                        verify_package(target, args, selected)
                    artifact.write_bytes(original)
                with self.assertRaises(ValueError):
                    verify_package(target, args, selected | {"revision": "0" * 40})
            receipt(ios).write_bytes(receipt(android).read_bytes())
            with self.assertRaises(ValueError):
                verify_package("ios", ios, selected)
            receipt(android).unlink()
            with self.assertRaises(RuntimeError), packaging("android", android):
                raise RuntimeError("package failed")
            self.assertFalse(receipt(android).exists())


if __name__ == "__main__":
    unittest.main()
