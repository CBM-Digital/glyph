"""Reject damaged APKs before replacing the previous export."""

from pathlib import Path
import sys
import tempfile
import unittest
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from package_android import LIBRARIES, verify


class AndroidExport(unittest.TestCase):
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
