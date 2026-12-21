"""Drive a nested Wayland session on a private Xvfb screen, as a non-root user."""

import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import time

with tempfile.TemporaryDirectory() as runtime:
    env = dict(os.environ, XDG_RUNTIME_DIR=runtime, WLR_BACKENDS="x11",
               WLR_RENDERER="pixman", WLR_X11_OUTPUTS="1")
    config = Path(runtime) / "config"
    config.write_text("xwayland disable\noutput * mode 960x540\ndefault_border none\n")
    compositor = sp.Popen(["sway", "-c", config], env=env)
    try:
        for _ in range(100):
            assert compositor.poll() is None
            socket = next((p for p in Path(runtime).glob("wayland-*") if p.is_socket()), None)
            if socket:
                env["WAYLAND_DISPLAY"] = socket.name
                break
            time.sleep(.05)
        else:
            raise TimeoutError("Sway socket")
        sp.run([sys.executable, "tests/platform/linux_png.py", *sys.argv[1:], "--wayland"],
               check=True, env=env)
    finally:
        compositor.terminate()
        compositor.wait(timeout=5)
