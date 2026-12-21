"""Run via xvfb-run -a /usr/bin/python3 tests/platform/linux_png.py build/glyph."""
from contextlib import contextmanager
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
    mail = True
    stall = False
    hold = False
    drop_owner = False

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
        return self.mail

    def respond(self, parent, options, sender, code):
        if wayland and "--no-parent" not in sys.argv:
            assert parent.startswith("wayland:") and parent[8:], parent
        else:
            assert parent == ("" if wayland else f"x11:{int(window):x}"), parent
        path = BASE + "/request/" + sender[1:].replace(".", "_") + "/" + options["handle_token"]
        signal = dbus.lowlevel.SignalMessage(path, PREFIX + "Request", "Response")
        signal.set_destination(sender)
        signal.append(code, {"uris": [output.as_uri()]}, signature="ua{sv}")
        bus.send_message(signal)
        return path

    @dbus.service.method(PREFIX + "FileChooser", in_signature="ssa{sv}", out_signature="o",
                         sender_keyword="sender", async_callbacks=("success", "failure"))
    def SaveFile(self, parent, title, options, sender, success, failure):
        assert options["current_name"] == "Glyph.png"
        self.calls.append("save")
        if self.drop_owner:
            self.drop_owner = False
            GLib.idle_add(lambda: (bus.release_name(DEST), False)[1])
            return success(BASE + "/request/interrupted")

        def respond():
            success(self.respond(parent, options, sender, int(len(self.calls) == 1)))
            return False
        if self.stall:
            GLib.timeout_add(4000, respond)
        else:
            respond()

    @dbus.service.method(PREFIX + "Email", in_signature="sa{sv}", out_signature="o",
                         sender_keyword="sender")
    def ComposeEmail(self, parent, options, sender):
        assert set(options) == {"attachment_fds", "handle_token"}
        with os.fdopen(options["attachment_fds"][0].take(), "rb") as attachment:
            assert attachment.read() == output.read_bytes()
        self.calls.append("share")
        if self.hold:
            return BASE + "/request/held"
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


@contextmanager
def private_bus(root):
    # No host bus or activatable desktop services, even when testing absence.
    config = Path(root) / "bus.conf"
    config.write_text("""<busconfig>
      <type>session</type><listen>unix:tmpdir=/tmp</listen>
      <policy context="default"><allow send_destination="*"/><allow receive_sender="*"/>
        <allow own="*"/></policy>
    </busconfig>""")
    daemon = sp.Popen(["dbus-daemon", "--nofork", "--print-address=1", f"--config-file={config}"],
                      stdout=sp.PIPE, text=True)
    try:
        address = daemon.stdout.readline().strip()
        assert address
        yield daemon, address
    finally:
        daemon.terminate()
        daemon.wait(timeout=5)


def staged():
    return set(Path(tmp).glob("glyph-png/share-*/Glyph.png"))


def response_rules():
    rules = bus.call_blocking("org.freedesktop.DBus", "/org/freedesktop/DBus",
                              "org.freedesktop.DBus.Debug.Stats", "GetAllMatchRules", "", ())
    return [rule for group in rules.values() for rule in group
            if PREFIX + "Request" in rule and "Response" in rule]


def check_descriptors():
    for descriptor in Path(f"/proc/{game.pid}/fd").iterdir():
        try:
            assert "glyph-png/" not in os.readlink(descriptor)
        except FileNotFoundError:
            pass


def check_delayed_probes():
    click(100, 80)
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
    sp.check_call(["xdotool", "windowfocus", "--sync", "root"], timeout=5)
    pump(1.2)
    assert not portal.calls
    portal.delay = False
    sp.check_call(["xdotool", "windowfocus", window], timeout=5)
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


def check_mail_and_timeout():
    portal.email = 4
    click(100, 80)
    click(100, 80)
    # Compare the attachment against a save of this new freeze.
    click(200, 150)
    indicator("42ee91")
    click(115, 150, 2)
    indicator("68c5ff")
    assert portal.calls == ["save", "save", "save", "share"]
    portal.drop_owner = True
    click(200, 150)
    indicator("d72661")
    bus.request_name(DEST)
    portal.email = 2
    click(115, 150)
    indicator("d72661")
    assert ImageGrab.grab().getpixel((left + 270, top + 453)) != bytes_to_rgb("006c89")
    click(200, 150)
    indicator("42ee91")

    assert len(staged()) == 1
    # A modern Email interface with no handler must leave File intact.
    portal.email = 4
    portal.mail = False
    click(100, 80)
    click(100, 80)
    indicator("ffffff")
    assert ImageGrab.grab().getpixel((left + 270, top + 453)) != bytes_to_rgb("006c89")
    output.unlink()
    portal.stall = True
    click(200, 150)
    indicator("ffcc55")
    pump(2.6)
    indicator("d72661")
    pump(1.0)
    assert not output.exists(), "late response after request timeout"
    portal.stall = False
    click(200, 150)
    indicator("42ee91")
    assert output.exists()


def check_disconnects():
    retained = staged()
    portal.mail = True
    portal.hold = True
    click(100, 80)
    click(100, 80)
    click(200, 150)
    indicator("42ee91")
    for disconnect in [False, True]:
        click(115, 150)
        indicator("ffcc55")
        assert len(staged() - retained) == 1
        assert len(response_rules()) == 1
        if disconnect:
            daemon.terminate()
            daemon.wait(timeout=5)
        else:
            bus.release_name(DEST)
        pump(.8)
        indicator("d72661")
        assert staged() == retained
        check_descriptors()
        if not disconnect:
            assert not response_rules()
            bus.request_name(DEST)
            pump(.8)
    assert game.poll() is None


wayland = "--wayland" in sys.argv
DBusGMainLoop(set_as_default=True)
with tempfile.TemporaryDirectory() as tmp, private_bus(tmp) as (daemon, address):
    bus = dbus.bus.BusConnection(address)
    bus.set_exit_on_disconnect(False)
    portal = Portal(bus, BASE)
    output = Path(tmp) / "test image.png"
    env = dict(os.environ, XDG_CACHE_HOME=tmp, SDL_AUDIODRIVER="dummy",
               GLYPH_PROFILE_PATH=str(Path(tmp) / "profile.glyphdata"),
               DBUS_SESSION_BUS_ADDRESS=address, G_DEBUG="fatal-criticals",
               SDL_VIDEODRIVER="wayland" if wayland else "x11")
    # Add a navigation shortcut during rechecks without changing the shipped example.
    source = Path("examples/png-export/game.glyph").read_text()
    if wayland:
        # The nested compositor grants focus after the client's first buffer.
        source = "(window/unfocused :continue :mute true :fps 30)\n" + source
        env.update(SDL_RENDER_DRIVER="software", SDL_VIDEO_WAYLAND_ALLOW_LIBDECOR="0",
                   LIBGL_ALWAYS_SOFTWARE="1")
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
        if wayland:
            pump(2)
            # The only X11 client on this private Xvfb screen is Sway.
            window = sp.check_output(["xdotool", "search", "--onlyvisible", "--name", ".*"],
                                     text=True).splitlines()[-1]
        else:
            window = sp.check_output(["xdotool", "search", "--sync", "--name", "Light Crossing PNG"],
                                     timeout=10, text=True).splitlines()[0]
        sp.check_call(["xdotool", "windowfocus", window], timeout=5)
        geo = sp.check_output(["xdotool", "getwindowgeometry", "--shell", window], text=True)
        coords = dict(line.split("=") for line in geo.splitlines())
        left, top = int(coords["X"]), int(coords["Y"])
        pump(.7)
        # No portal at first. The same prepared image should recover when
        # the service appears, without showing a stale route.
        click(100, 80)
        indicator("d72661")
        bus.request_name(DEST)
        pump(.7)
        indicator("ffffff")
        if not wayland:
            check_delayed_probes()
        click(200, 150, 2)
        indicator("ff9080")
        assert not output.exists()
        click(200, 150)
        indicator("42ee91")
        with Image.open(output) as image:
            assert image.size == (960, 540)
            image.load()
        if not wayland:
            check_mail_and_timeout()
            check_disconnects()
    finally:
        game.terminate()
        try:
            for _ in range(100):
                if game.poll() is not None:
                    break
                pump(.05)
            assert game.wait(timeout=1) == 0
        finally:
            if game.poll() is None:
                game.kill()
                game.wait()
