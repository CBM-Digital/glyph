"""Test the mobile installer offline with small local archives."""
import hashlib
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from mobile_deps import install


class Installer(unittest.TestCase):
    def test_archive_validation_and_reuse(self):
        with tempfile.TemporaryDirectory() as tmp:
            cache = Path(tmp)
            archive = cache / "test.tar.gz"
            config = cache / "CMakeLists.txt"
            config.write_text("test")
            with tarfile.open(archive, "w:gz") as out:
                out.add(config, "test/CMakeLists.txt")
            digest = hashlib.sha256(archive.read_bytes()).hexdigest()
            with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
                install(cache, "test", archive.name, "0" * 64, True)
            self.assertFalse((cache / "test").exists())
            root = install(cache, "test", archive.name, digest, True)
            self.assertEqual((root / config.name).read_text(), "test")
            archive.unlink()
            self.assertEqual(install(cache, "test", archive.name, digest, True), root)
            (root / config.name).unlink()
            with self.assertRaisesRegex(ValueError, "Incomplete"):
                install(cache, "test", archive.name, digest, True)

    def test_gradle_launcher(self):
        with tempfile.TemporaryDirectory() as tmp:
            cache = Path(tmp)
            archive = cache / "gradle-test-bin.zip"
            with self.assertRaisesRegex(FileNotFoundError, "Offline cache missing"):
                install(cache, "gradle-test", archive.name, "", True)
            with zipfile.ZipFile(archive, "w") as out:
                out.writestr("gradle-test/bin/gradle", "#!/bin/sh")
            digest = hashlib.sha256(archive.read_bytes()).hexdigest()
            root = install(cache, "gradle-test", archive.name, digest, True)
            self.assertTrue((root / "bin/gradle").stat().st_mode & 0o100)


if __name__ == "__main__":
    unittest.main()
