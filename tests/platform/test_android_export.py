"""Reject damaged APKs before replacing the previous export."""

from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import subprocess
from zipfile import ZIP_DEFLATED, ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import build_android
from package_android import LIBRARIES, verify, export


class AndroidExport(unittest.TestCase):
    def test_pinned_build_tasks(self):
        roots = dict.fromkeys(("gradle", "SDL2", "SDL2_IMAGE", "SDL2_TTF", "SDL2_MIXER"), "stub")
        for flags, task in [
            ([], ":app:assembleOptimized"),
            (["--debug"], ":app:assembleDebug"),
            (["--", ":app:assembleDebug"], ":app:assembleDebug"),
        ]:
            with (
                self.subTest(flags=flags),
                patch.object(sys, "argv", ["build_android.py", *flags]),
                patch.object(build_android, "environment", return_value={}),
                patch.object(build_android, "export_sources", return_value=roots),
                patch.object(subprocess, "run") as run,
            ):
                build_android.main()
                self.assertEqual(run.call_args.args[0][-1], task)

    def test_bad_signature_preserves_output(self):
        self.check_failed_export("optimized")

    def test_debug_uses_its_own_signed_output(self):
        self.check_failed_export("debug", optimized=False)

    def check_failed_export(self, variant, **options):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            built = root / f"app/build/outputs/apk/{variant}/app-{variant}.apk"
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
                    **options,
                )
            self.assertIn(f":app:assemble{variant.capitalize()}", run.call_args_list[0].args[0])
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
            header = bytearray(header + bytes(100))
            struct.pack_into("<Q", header, 32, 64)
            struct.pack_into("<HH", header, 54, 56, 1)
            struct.pack_into("<II6Q", header, 64, 1, 0, 0, 0, 0, 0, 0, 16384)
            entries.update({f"lib/arm64-v8a/lib{name}.so": header for name in LIBRARIES})

            def check(files, compression=ZIP_DEFLATED):
                with ZipFile(root / "test.apk", "w", compression) as archive:
                    for name, value in files.items():
                        archive.writestr(name, value)
                verify(root / "test.apk", game, notices, "custom", "arm64-v8a")

            check(entries)
            with self.assertRaisesRegex(ValueError, "APK entry lacks"):
                check(entries, compression=0)
            for size in (0, 4096, 8192):
                bad = header[:-8] + struct.pack("<Q", size)
                with self.assertRaisesRegex(ValueError, "ELF segment lacks"):
                    check(entries | {"lib/arm64-v8a/libextra.so": bad})
            for name in entries:
                with self.subTest(name=name), self.assertRaises(ValueError):
                    check({key: value for key, value in entries.items() if key != name})
                with self.subTest(corrupt=name), self.assertRaises(ValueError):
                    check(entries | {name: b"wrong"})
            with self.assertRaises(ValueError):
                check(entries | {"assets/stale/game.glyph": b"old game"})


if __name__ == "__main__":
    unittest.main()
