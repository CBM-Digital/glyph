"""Reject damaged APKs before replacing the previous export."""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import subprocess
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from package_android import LIBRARIES, verify, export


class AndroidExport(unittest.TestCase):
    def test_bad_signature_preserves_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            built = root / "app/build/outputs/apk/debug/app-debug.apk"
            built.parent.mkdir(parents=True)
            built.write_bytes(b"unsigned")
            output = root / "previous.apk"
            output.write_bytes(b"previous")
            with (
                patch("package_android.PROJECT", root),
                patch("package_android.export_tools", return_value=({}, "apksigner")),
                patch("package_android.verify"),
                patch(
                    "package_android.subprocess.run",
                    side_effect=[None, subprocess.CalledProcessError(1, ["apksigner"])],
                ) as run,
                self.assertRaises(subprocess.CalledProcessError),
            ):
                export(
                    root / "bundle",
                    output,
                    notices=root / "notices",
                    identifier="org.example.game",
                    title="Game",
                    version="1",
                    build=1,
                    icon=None,
                    asset_root="game",
                    entry="game.glyph",
                    orientation="fullSensor",
                    back_pauses=False,
                    abi="arm64-v8a",
                    media=None,
                )
            self.assertEqual(run.call_args.args[0][:2], ["apksigner", "verify"])
            self.assertEqual(output.read_bytes(), b"previous")

    def test_payload_and_abi(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            game, notices = root / "game", root / "Notices"
            game.mkdir()
            notices.mkdir()
            (game / "game.glyph").write_bytes(b"scene")
            (notices / "SDL.txt").write_bytes(b"license")
            entries = {"assets/custom/game.glyph": b"scene", "assets/Notices/SDL.txt": b"license"}
            header = b"\x7fELF\x02\x01" + bytes(12) + bytes([183, 0])
            entries.update({f"lib/arm64-v8a/lib{name}.so": header for name in LIBRARIES})

            def check(files):
                with ZipFile(root / "test.apk", "w") as archive:
                    for name, value in files.items():
                        archive.writestr(name, value)
                verify(root / "test.apk", game, notices, "custom", "arm64-v8a")

            check(entries)
            for name in entries:
                with self.subTest(name=name), self.assertRaises(ValueError):
                    check({key: value for key, value in entries.items() if key != name})
                with self.subTest(corrupt=name), self.assertRaises(ValueError):
                    check(entries | {name: b"wrong"})
            with self.assertRaises(ValueError):
                check(entries | {"assets/stale/game.glyph": b"old game"})


if __name__ == "__main__":
    unittest.main()
