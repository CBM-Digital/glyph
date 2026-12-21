"""Configure a Linux dependency variant and check the linked player's contract."""

import json
from pathlib import Path
import subprocess as sp
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from doctor import require

variant, directory = sys.argv[1:]
build = Path(directory).resolve()
flags = {
    "full": [],
    "no-parent": ["-Dscanner=OFF"],
    "no-gio": ["-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON"],
    "no-sdl": ["-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON", "-DCMAKE_DISABLE_FIND_PACKAGE_SDL2=ON"],
}
sp.run(["cmake", "-S", ROOT, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        *flags[variant]], check=True)
sp.run(["cmake", "--build", build, "--target", "glyph", "--parallel", "4"], check=True)
player = build / "glyph"
report = json.loads(sp.check_output([player, "--capabilities"]))
linked = sp.check_output(["readelf", "-d", player], text=True)
portal = variant in ("full", "no-parent")
assert ("libSDL2-2.0.so" in linked) == (variant != "no-sdl"), linked
assert ("libgio-2.0.so" in linked) == portal, linked
assert ("libwayland-client.so" in linked) == (variant == "full"), linked
assert report.get("pngExport", False) is portal, report
try:
    require("desktop", report, {"desktop": ["pngExport"]}, "unknown")
except ValueError as error:
    assert not portal and "pngExport" in str(error), error
else:
    assert portal
print(variant, report)
