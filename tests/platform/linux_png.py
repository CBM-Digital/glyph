"""Run via xvfb-run -a /usr/bin/python3 tests/platform/linux_png.py build/glyph."""
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import time

import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib
from PIL import Image, ImageGrab

PREFIX = "org.freedesktop.portal."
DEST = PREFIX + "Desktop"
BASE = "/org/freedesktop/portal/desktop"


class Portal(dbus.service.Object):
    calls = []
    email = 2
    delay = False
    delayed = 0

    @dbus.service.method("org.freedesktop.DBus.Properties", in_signature="ss", out_signature="v",
                         async_callbacks=("success", "failure"))
    def Get(self, iface, key, success, failure):
        assert key == "version"
        version = dbus.UInt32(self.email if iface == PREFIX + "Email" else 1)
        if self.delay:
            self.delayed += 1
            GLib.timeout_add(1500, lambda: (success(version), False)[1])
        else:
            success(version)

    @dbus.service.method(PREFIX + "OpenURI", in_signature="sa{sv}", out_signature="b")
    def SchemeSupported(self, scheme, options):
        assert scheme == "mailto" and not options
        return True

    def respond(self, parent, options, sender, code):
        assert parent == f"x11:{int(window):x}"
        path = BASE + "/request/" + sender[1:].replace(".", "_") + "/" + options["handle_token"]
        signal = dbus.lowlevel.SignalMessage(path, PREFIX + "Request", "Response")
        signal.set_destination(sender)
        signal.append(code, {"uris": [output.as_uri()]}, signature="ua{sv}")
        bus.send_message(signal)
        return path

    @dbus.service.method(PREFIX + "FileChooser", in_signature="ssa{sv}", out_signature="o",
                         sender_keyword="sender")
    def SaveFile(self, parent, title, options, sender):
        assert options["current_name"] == "Glyph.png"
        self.calls.append("save")
        if len(self.calls) == 5:
            GLib.idle_add(lambda: (bus.release_name(DEST), False)[1])
            return BASE + "/request/interrupted"
        return self.respond(parent, options, sender, int(len(self.calls) == 1))

    @dbus.service.method(PREFIX + "Email", in_signature="sa{sv}", out_signature="o",
                         sender_keyword="sender")
    def ComposeEmail(self, parent, options, sender):
        assert set(options) == {"attachment_fds", "handle_token"}
        with os.fdopen(options["attachment_fds"][0].take(), "rb") as attachment:
            assert attachment.read() == output.read_bytes()
        self.calls.append("share")
        return self.respond(parent, options, sender, 0)


def pump(seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        GLib.MainContext.default().iteration(False)
        time.sleep(.005)


def click(x, y, repeat=1):
    sp.check_call(["xdotool", "mousemove", "--window", window, str(x*3), str(y*3),
                   "click", "--repeat", str(repeat), "1"])
    pump(.8)


def indicator(color):
    pixel = ImageGrab.grab().getpixel((left + 60, top + 45))
    assert pixel == bytes_to_rgb(color), (pixel, color, portal.calls)


def bytes_to_rgb(color):
    return tuple(bytes.fromhex(color))


if "--private" not in sys.argv:
    sys.exit(sp.call(["dbus-run-session", "--", sys.executable, *sys.argv, "--private"]))

DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
name = dbus.service.BusName(DEST, bus, do_not_queue=True)
portal = Portal(bus, BASE)
with tempfile.TemporaryDirectory() as tmp:
    output = Path(tmp) / "test image.png"
    env = dict(os.environ, XDG_CACHE_HOME=tmp, SDL_AUDIODRIVER="dummy",
               G_DEBUG="fatal-criticals", SDL_VIDEODRIVER="x11")
    # Add a navigation shortcut during rechecks without changing the shipped example.
    source = Path("examples/png-export/game.glyph").read_text()
    fixture = Path(tmp) / "game.glyph"
    fixture.write_text(source.replace("(= (png-status p) :busy) s", """
        (= (png-status p) :busy)
          (do (if (pressed? :confirm) (navigation/push "child.glyph") nil) s)"""))
    (Path(tmp) / "child.glyph").write_text("""
        (game child :title "Child" :size [320 180] :window-scale 3 :initial 0 :update step :view view)
        (defn step [dt n] (do (if (pressed? :confirm) (navigation/pop) nil) n))
        (defn view [n] (clear "#987654"))""")
    game = sp.Popen([sys.argv[1], "--desktop", fixture], env=env)
    try:
        window = sp.check_output(["xdotool", "search", "--sync", "--name", "Light Crossing PNG"],
                                 timeout=10, text=True).splitlines()[0]
        sp.check_call(["xdotool", "windowfocus", window])
        geo = sp.check_output(["xdotool", "getwindowgeometry", "--shell", window], text=True)
        coords = dict(line.split("=") for line in geo.splitlines())
        left, top = int(coords["X"]), int(coords["Y"])
        pump(.7)
        # A press must still release the preview while both probes are waiting.
        portal.delay = True
        click(100, 80)
        assert portal.delayed
        indicator("cccccc")
        click(100, 80)
        indicator("ff2080")
        portal.delay = False
        pump(.4)
        assert not portal.calls
        click(100, 80)
        indicator("ffffff")
        click(115, 150)
        assert not portal.calls
        # A delayed activation recheck must render busy without opening a
        # dialog. Focus loss retires this gesture before the reply arrives.
        portal.delay = True
        click(200, 150)
        indicator("ffcc55")
        sp.check_call(["xdotool", "windowfocus", "--sync", "root"])
        pump(1.2)
        assert not portal.calls
        portal.delay = False
        sp.check_call(["xdotool", "windowfocus", window])
        pump(.6)
        for key in ["F5", "Return"]:
            portal.delay = True
            click(200, 150)
            indicator("ffcc55")
            sp.check_call(["xdotool", "key", key])
            pump(.3)
            indicator("ff2080" if key == "F5" else "987654")
            portal.delay = False
            pump(1.3)
            assert not portal.calls
            if key == "F5":
                click(100, 80)
            else:
                sp.check_call(["xdotool", "key", "Return"])
                pump(.8)
        click(200, 150, 2)
        indicator("ff9080")
        assert not output.exists()
        click(200, 150)
        indicator("42ee91")
        with Image.open(output) as image:
            assert image.size == (960, 540)
            image.load()
        portal.email = 4
        click(100, 80)
        click(100, 80)
        # Compare the attachment against a save of this new freeze.
        click(200, 150)
        indicator("42ee91")
        click(115, 150, 2)
        indicator("68c5ff")
        assert portal.calls == ["save", "save", "save", "share"]
        click(200, 150)
        indicator("d72661")
        bus.request_name(DEST)
        portal.email = 2
        click(115, 150)
        indicator("d72661")
        assert ImageGrab.grab().getpixel((left + 270, top + 453)) != bytes_to_rgb("006c89")
        click(200, 150)
        indicator("42ee91")
    finally:
        game.terminate()
        game.wait(timeout=5)
