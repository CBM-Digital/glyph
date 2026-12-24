"""Official SDL Visual C++ x64 distributions. Recheck the archives on every use."""
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile

from build_record import ROOT, digest

SDK = {
    "SDL2": ("2.32.10", "af347939395a58b365846aaea27391e69f9ec9d4dd650d6ac40802159b418a6e"),
    "SDL2_image": ("2.8.12", "9e14b4166d6c905db18dbe5bbe2288bca17874a0944c70b457cd31b31f0ecf8f"),
    "SDL2_ttf": ("2.24.0", "2dea8ea01e04756ead27e196a681034ed71342562a75b512ea279fcdfde83307"),
    "SDL2_mixer": ("2.8.1", "12dc2bb724afaf19bcc23fdd7e6fcdcf40274edf13b8c6ec3723089a72537832"),
}


def prepare(cache=ROOT / "build/vc"):
    cache.mkdir(parents=True, exist_ok=True)
    sdk = cache / "sdk"
    for lib, (version, sha) in SDK.items():
        archive = cache / f"{lib}-devel-{version}-VC.zip"
        repo = lib.replace("SDL2", "SDL")
        url = f"https://github.com/libsdl-org/{repo}/releases/download/release-{version}/{archive.name}"
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            src = archive if archive.exists() else Path(tmp) / archive.name
            if not src.exists():
                if os.environ.get("GLYPH_OFFLINE") == "1":
                    raise FileNotFoundError(archive)
                subprocess.run(["curl", "-fsSL", "--retry", "2", "-o", src, url], check=True)
            if digest(src) != sha:
                raise ValueError(f"Wrong SHA256 for {src}")
            if src != archive:
                os.replace(src, archive)
            with zipfile.ZipFile(archive) as z:
                for member in z.namelist():
                    path = member.removeprefix(f"{lib}-{version}/")
                    if path.startswith("include/") or path in (f"lib/x64/{lib}.lib", f"lib/x64/{lib}.dll"):
                        dest = sdk / path
                    elif path in ("LICENSE.txt", "README.txt"):
                        dest = sdk / "Notices" / f"{lib}-{path}"
                    else:
                        continue
                    if member.endswith("/"):
                        continue
                    data = z.read(member)
                    if not dest.exists() or dest.read_bytes() != data:
                        dest.parent.mkdir(parents=True, exist_ok=True)
                        dest.write_bytes(data)
    return sdk


if __name__ == "__main__":
    print(prepare())
