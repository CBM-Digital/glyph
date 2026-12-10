"""Check that a different build cannot satisfy a pinned game contract."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from doctor import INFO, require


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


if __name__ == "__main__":
    unittest.main()
