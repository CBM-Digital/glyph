"""Drive a packaged SDL player by presentation number without posting system events."""

import os
from pathlib import Path
import shlex
import subprocess


def visit(executable, work, profile, actions, *, visible=False):
    """Use a fresh capture directory and an explicit, isolated profile."""
    work = work.resolve()
    work.mkdir(parents=True)
    shim = work / "visit.dylib"
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "sdl2"], text=True))
    subprocess.run(
        [
            "clang",
            "-dynamiclib",
            *flags,
            "-undefined",
            "dynamic_lookup",
            Path(__file__).with_suffix(".c"),
            "-o",
            shim,
        ],
        check=True,
    )
    if not actions or any(
        frame < 1 or len(action.split()) != 1 for frame, action in actions.items()
    ):
        raise ValueError("Expected positive frames and single-token SDL key names or capture")
    route = work / "events"
    route.write_text("".join(f"{frame} {actions[frame]}\n" for frame in sorted(actions)))
    env = dict(
        os.environ,
        GLYPH_PROFILE_PATH=str(profile.resolve()),
        GLYPH_VISIT=str(route),
        SDL_AUDIODRIVER="dummy",
    )
    if visible:
        env.pop("SDL_VIDEODRIVER", None)
    else:
        env["SDL_VIDEODRIVER"] = "dummy"
    policy = "(version 1)(allow default)(deny network-outbound (remote tcp)(remote udp))"
    proc = subprocess.run(
        [
            "sandbox-exec",
            "-p",
            policy,
            "/usr/bin/env",
            f"DYLD_INSERT_LIBRARIES={shim}",
            executable.resolve(),
            "--frames",
            str(max(actions) + 4),
        ],
        env=env,
        cwd=work,
        capture_output=True,
        text=True,
        timeout=60,
    )
    if (
        proc.returncode
        or "fallback texture" in proc.stderr
        or "Audio device unavailable" in proc.stderr
    ):
        raise RuntimeError(f"Visit failed ({proc.returncode}): {proc.stderr[-1500:]}")
    captures = {
        frame: work / f"frame-{frame}.bmp"
        for frame, action in actions.items()
        if action == "capture"
    }
    if not captures or not all(path.is_file() for path in captures.values()):
        raise RuntimeError("The installed player did not present every requested frame")
    return captures
