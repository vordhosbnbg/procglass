"""Exercise the ProcGlass tray on a running Plasma desktop. Requires Python GObject bindings."""

import argparse
import os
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
    with tempfile.TemporaryFile() as trace, tempfile.TemporaryDirectory() as config:
        try:
            exerciseTray(executable, live, trace, config)
        except Exception as error:
            error.add_note(os.pread(trace.fileno(), 65536, 0).decode(errors="replace"))
            raise


def exerciseTray(executable, live, trace, config):
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)

    def lastEvent(event):
        prefix = f"procglass {event} "
        end = os.fstat(trace.fileno()).st_size
        tail = os.pread(trace.fileno(), min(end, 65536), max(0, end - 65536)).decode(errors="replace")
        for line in reversed(tail.rpartition("\n")[0].splitlines()):
            if line.startswith(prefix):
                return dict(field.split("=") for field in line[len(prefix):].split())
        return {}

    def call(service, path, interface, method, signature="", values=()):
        args = GLib.Variant(signature, values) if signature else None
        return bus.call_sync(service, path, interface, method, args, None,
                             Gio.DBusCallFlags.NONE, 4000, None).unpack()

    def registered():
        return call(WATCHER, "/StatusNotifierWatcher", PROPERTIES, "Get", "(ss)",
                    (WATCHER, "RegisteredStatusNotifierItems"))[0]

    previous = set(registered())
    env = {**os.environ, "PROCGLASS_TRACE_FRAMES": "1", "XDG_CONFIG_HOME": config}
    customPixels = env.get("PROCGLASS_TRAY_PIXELS", "")
    size = int(customPixels) if customPixels.isascii() and customPixels.isdecimal() and (
        16 <= int(customPixels) <= 128) else 64
    app = subprocess.Popen([executable] if live else [executable, "--tray-replay"], env=env, stderr=trace)
    try:
        def ownItems():
            owned = {}
            for item in set(registered()) - previous:
                name, _, path = item.partition("/")
                try:
                    pid, = call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                                "GetConnectionUnixProcessID", "(s)", (name,))
                    if pid == app.pid:
                        address = (name, "/" + path)
                        identity, = call(*address, PROPERTIES, "Get", "(ss)", (ITEM, "Id"))
                        owned[identity] = address
                except GLib.Error:
                    # An unrelated item may leave the bus during discovery.
                    continue
            return owned

        expected = {"procglass"} if live else {
            "procglass", "procglass-RAM", "procglass-GPU", "procglass-VRAM", "procglass-Disk", "procglass-Network"
        }

        def ready():
            owned = ownItems()
            return owned if owned.keys() >= expected else None

        own = waitFor(ready)
        service, path = own["procglass"]

        def pixmap(address=(service, path)):
            props, = call(*address, PROPERTIES, "GetAll", "(s)", (ITEM,))
            images = props["IconPixmap"]
            assert not props["ItemIsMenu"]
            assert [(width, height, len(data)) for width, height, data in images] == [(size, size, size * size * 4)]
            return [data for _, _, data in images]

        initial = {address: pixmap(address) for address in own.values()}
        waitFor(lambda: all(pixmap(address) != pixels for address, pixels in initial.items()))
        assert "libvulkan.so" not in Path(f"/proc/{app.pid}/maps").read_text()

        def tooltip(address):
            _, _, heading, detail = call(*address, PROPERTIES, "Get", "(ss)", (ITEM, "ToolTip"))[0]
            return heading, detail.splitlines()

        if not live:
            def cpuDetails():
                title, lines = tooltip(own["procglass"])
                return (title, lines) if lines else None

            title, lines = waitFor(cpuDetails)
            assert title.startswith("CPU ") and title.endswith("%") and len(lines) == 3
            assert all(" → " in line for line in lines), lines  # Replay jobs run their CPU work in children.
            shares = [float(line.rsplit(" - ", 1)[1].removesuffix("%")) for line in lines]
            assert shares == sorted(shares, reverse=True) and all(0 <= share <= 100 for share in shares)
            for label, unit in (("RAM", "B"), ("Disk", "B/s"), ("GPU", "%"), ("VRAM", "B"), ("Network", "B/s")):
                title, lines = tooltip(own[f"procglass-{label}"])
                assert title.startswith(f"{label} ") and title.endswith(unit)
                assert len(lines) <= 3 and all(line.endswith(unit) for line in lines)
                if label == "RAM":
                    assert " · Swap " in title and " / " in title
                    assert lines and all("RSS " in line and "Swap " in line for line in lines)
                if label == "Network":
                    assert not lines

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
                if ("Live hardware history" if live else "Hardware replay") in match[1]:
                    uuid = match[0].partition("_")[2]
                    info, = call("org.kde.KWin", "/KWin", "org.kde.KWin", "getWindowInfo", "(s)", (uuid,))
                    if info.get("pid") == app.pid:
                        return info
            return None

        def activate(address):
            call(*address, ITEM, "Activate", "(ii)", (0, 0))

        activate((service, path))
        state = waitFor(windowInfo)
        assert state["width"] > 0 and state["height"] > 0

        def submittedWork():
            work = lastEvent("work")
            return work if work.get("submissions") == "1" and work.get("presents_queued") == "1" else None
        waitFor(submittedWork)
        def windowAction(action, observed):
            with tempfile.TemporaryDirectory() as tmp:
                script = Path(tmp, "window.js")
                script.write_text(f"for (const w of workspace.windowList()) {{ if (w.pid === {app.pid}) {{ {action} }} }}")
                tag = f"procglass-tray-check-{app.pid}"
                interface = "org.kde.kwin.Scripting"
                sid, = call("org.kde.KWin", "/Scripting", interface, "loadScript", "(ss)", (str(script), tag))
                try:
                    call("org.kde.KWin", f"/Scripting/Script{sid}", "org.kde.kwin.Script", "run")
                    waitFor(observed)
                finally:
                    call("org.kde.KWin", "/Scripting", interface, "unloadScript", "(s)", (tag,))

        windowAction("w.minimized = true;", lambda: (windowInfo() or {}).get("minimized"))
        def minimizedSample():
            state = lastEvent("sample")
            return state if state.get("visible") == "0" and state.get("renderer") == "1" else None
        first = waitFor(minimizedSample)
        waitFor(lambda: int(lastEvent("sample")["capture_ms"]) >= int(first["capture_ms"]) + 500)
        assert lastEvent("sample")["frames"] == first["frames"]
        activate((service, path))
        waitFor(lambda: (windowInfo() or {}).get("minimized") is False)
        waitFor(lambda: int(lastEvent("frame").get("frames", 0)) > int(first["frames"]))

        def hiddenSample():
            state = lastEvent("sample")
            return state if state.get("visible") == "0" and state.get("renderer") == "0" else None

        for address in own.values():
            activate(address)
            waitFor(lambda: not windowInfo())
            hidden = waitFor(hiddenSample)
            activate(address)
            waitFor(windowInfo)
            waitFor(lambda: int(lastEvent("frame").get("frames", 0)) > int(hidden["frames"]))

        windowAction("w.closeWindow();", lambda: not windowInfo())
        hidden = pixmap()
        first = waitFor(hiddenSample)
        waitFor(lambda: pixmap() != hidden)
        waitFor(lambda: lastEvent("sample").get("capture_ms") != first["capture_ms"])
        assert lastEvent("sample")["frames"] == first["frames"]
        click("Open")
        waitFor(windowInfo)
        waitFor(lambda: int(lastEvent("frame").get("frames", 0)) > int(first["frames"]))
        capture = lastEvent("sample").get("capture_ms")
        click("Open")
        waitFor(lambda: lastEvent("sample").get("capture_ms") != capture)
        assert windowInfo() and lastEvent("sample").get("visible") == "1"
        click("Quit")
        assert app.wait(5) == 0
        waitFor(lambda: set(registered()).isdisjoint(name + path for name, path in own.values()))
        print("Tray icon toggles, minimize/restore, close/reopen, advancing hidden history, and menu actions passed.")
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
