"""Exercise the ProcGlass tray on a running Plasma desktop. Requires Python GObject bindings."""

import argparse
from pathlib import Path
import subprocess
import tempfile
import time

from gi.repository import Gio, GLib


WATCHER = "org.kde.StatusNotifierWatcher"
PROPERTIES = "org.freedesktop.DBus.Properties"
ITEM = "org.kde.StatusNotifierItem"
MENU = "com.canonical.dbusmenu"


def waitFor(readValue):
    deadline = time.monotonic() + 6
    while time.monotonic() < deadline:
        result = readValue()
        if result:
            return result
        time.sleep(0.1)
    raise RuntimeError(f"Timed out waiting for {readValue.__name__}")


def checkTray(executable, live):
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)

    def call(service, path, interface, method, signature="", values=()):
        args = GLib.Variant(signature, values) if signature else None
        return bus.call_sync(service, path, interface, method, args, None,
                             Gio.DBusCallFlags.NONE, 4000, None).unpack()

    def registered():
        return call(WATCHER, "/StatusNotifierWatcher", PROPERTIES, "Get", "(ss)",
                    (WATCHER, "RegisteredStatusNotifierItems"))[0]

    previous = set(registered())
    app = subprocess.Popen([executable] if live else [executable, "--tray-replay"])
    try:
        def ownItem():
            for item in set(registered()) - previous:
                name, _, path = item.partition("/")
                pid, = call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                            "GetConnectionUnixProcessID", "(s)", (name,))
                if pid == app.pid:
                    return name, "/" + path
        service, path = waitFor(ownItem)

        def pixmap():
            props, = call(service, path, PROPERTIES, "GetAll", "(s)", (ITEM,))
            width, height, data = props["IconPixmap"][0]
            assert props["Id"] == "procglass" and not props["ItemIsMenu"]
            assert (width, height, len(data)) == (32, 32, 4096)
            return data

        initial = pixmap()
        waitFor(lambda: pixmap() != initial)
        assert "libvulkan.so" not in Path(f"/proc/{app.pid}/maps").read_text()
        menuPath, = call(service, path, PROPERTIES, "Get", "(ss)", (ITEM, "Menu"))
        _, tree = call(service, menuPath, MENU, "GetLayout", "(iias)", (0, -1, []))
        entries = {item[1]["label"]: item[0] for item in tree[2]}

        def click(label):
            call(service, menuPath, MENU, "Event", "(isvu)",
                 (entries[label], "clicked", GLib.Variant("i", 0), 0))

        def windowInfo():
            matches, = call("org.kde.KWin", "/WindowsRunner", "org.kde.krunner1", "Match",
                            "(s)", ("ProcGlass",))
            for match in matches:
                if ("Live CPU history" if live else "CPU replay") in match[1]:
                    uuid = match[0].partition("_")[2]
                    info, = call("org.kde.KWin", "/KWin", "org.kde.KWin", "getWindowInfo", "(s)", (uuid,))
                    if info.get("pid") == app.pid:
                        return info
            return None

        call(service, path, ITEM, "Activate", "(ii)", (0, 0))
        state = waitFor(windowInfo)
        assert state["width"] > 0 and state["height"] > 0
        with tempfile.TemporaryDirectory() as tmp:
            script = Path(tmp, "close.js")
            script.write_text(f"for (const w of workspace.windowList()) {{ if (w.pid === {app.pid}) w.closeWindow(); }}")
            tag = f"procglass-tray-check-{app.pid}"
            interface = "org.kde.kwin.Scripting"
            sid, = call("org.kde.KWin", "/Scripting", interface, "loadScript", "(ss)", (str(script), tag))
            try:
                call("org.kde.KWin", f"/Scripting/Script{sid}", "org.kde.kwin.Script", "run")
                waitFor(lambda: not windowInfo())
            finally:
                call("org.kde.KWin", "/Scripting", interface, "unloadScript", "(s)", (tag,))
        hidden = pixmap()
        waitFor(lambda: pixmap() != hidden)
        click("Open")
        waitFor(windowInfo)
        click("Quit")
        assert app.wait(5) == 0
        waitFor(lambda: service + path not in registered())
        print("Plasma tray, activation, close/reopen, advancing hidden history, and Quit passed.")
    finally:
        if app.poll() is None:
            app.terminate()
            try:
                app.wait(2)
            except subprocess.TimeoutExpired:
                app.kill()
                app.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--live", action="store_true", help="exercise the resident Linux recorder")
    args = parser.parse_args()
    checkTray(args.executable.resolve(), args.live)
