"""Measure workload capture on a Plasma session configured for 120 Hz."""

import argparse
from contextlib import ExitStack
import json
import os
from pathlib import Path
import re
import subprocess
import socket
import tempfile
import time

from gi.repository import Gio, GLib

from checkPlasmaTray import ITEM, MENU, PROPERTIES, WATCHER, waitFor
from measureBaseline import readProcess


def call(bus, service, path, interface, method, signature="", values=()):
    request = GLib.Variant(signature, values) if signature else None
    return bus.call_sync(service, path, interface, method, request, None, Gio.DBusCallFlags.NONE, 4000, None).unpack()


def status(bus, pid):
    items, = call(bus, WATCHER, "/StatusNotifierWatcher", PROPERTIES, "Get", "(ss)",
                  (WATCHER, "RegisteredStatusNotifierItems"))
    for item in items:
        service, _, path = item.partition("/")
        owner, = call(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                      "GetConnectionUnixProcessID", "(s)", (service,))
        if owner == pid:
            return service, "/" + path
    return None


def window(bus, pid):
    matches, = call(bus, "org.kde.KWin", "/WindowsRunner", "org.kde.krunner1", "Match", "(s)", ("ProcGlass",))
    for match in matches:
        uuid = match[0].partition("_")[2]
        info, = call(bus, "org.kde.KWin", "/KWin", "org.kde.KWin", "getWindowInfo", "(s)", (uuid,))
        if info.get("pid") == pid:
            return info
    return None


def openOverview(bus, pid, service, path, directory):
    call(bus, service, path, ITEM, "Activate", "(ii)", (0, 0))
    waitFor(lambda: window(bus, pid))
    script = directory / "size.js"
    script.write_text(
        f"for (const w of workspace.windowList()) {{ if (w.pid === {pid}) {{ "
        "w.frameGeometry={x:100,y:25,width:1200,height:820}; workspace.activeWindow=w; } }",
        encoding="utf-8",
    )
    interface = "org.kde.kwin.Scripting"
    name = f"procglass-benchmark-{pid}"
    scriptId, = call(bus, "org.kde.KWin", "/Scripting", interface, "loadScript", "(ss)", (str(script), name))
    try:
        call(bus, "org.kde.KWin", f"/Scripting/Script{scriptId}", "org.kde.kwin.Script", "run")
        def resized():
            info = window(bus, pid)
            return info and (info["width"], info["height"]) == (1200, 820)
        waitFor(resized)
    finally:
        call(bus, "org.kde.KWin", "/Scripting", interface, "unloadScript", "(s)", (name,))


def measure(pids, work):
    before = {name: readProcess(pid) for name, pid in pids.items()}
    start = time.monotonic_ns()
    work()
    end = time.monotonic_ns()
    after = {name: readProcess(pid) for name, pid in pids.items()}
    byProcess = {}
    for name in pids:
        old, new = before[name], after[name]
        byProcess[name] = {
            "cpuMs": (new.cpuNs - old.cpuNs) / 1e6,
            "rssKiB": new.rssKiB,
            "voluntarySwitches": sum(value - old.voluntary.get(tid, 0)
                                     for tid, value in new.voluntary.items()),
        }
    duration = (end - start) / 1e9
    return {"startUs": start // 1000, "endUs": end // 1000, "seconds": duration, "processes": byProcess,
            "combinedCpuMsPerSecond": sum(proc["cpuMs"] for proc in byProcess.values()) / duration}


def summarizeTrace(log, result):
    with log.open() as stream:
        samples, presentations, discards = [], [], 0
        for line in stream:
            fields = {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", line)}
            stamp = fields.get("us", fields.get("paint_us", fields.get("ms", -1) * 1000))
            if not result["startUs"] <= stamp < result["endUs"]:
                continue
            if line.startswith("procglass workload-sample "):
                samples.append(fields)
            elif line.startswith("procglass presented "):
                presentations.append(fields["presented_ns"])
            elif line.startswith("procglass discarded "):
                discards += 1
    return {
        "workloadSources": {str(src): sum(sample["source"] == src for sample in samples) for src in (0, 1, 2)},
        "sampleSpacingMs": [b["observed_ms"] - a["observed_ms"] for a, b in zip(samples, samples[1:])],
        "records": [sample["records"] for sample in samples],
        "omitted": sum(sample["omitted"] for sample in samples),
        "missingCpu": sum(sample["missed"] for sample in samples),
        "presentationSpacingMs": [(b - a) / 1e6 for a, b in zip(presentations, presentations[1:])],
        "presented": len(presentations),
        "discarded": discards,
    }


def runArm(bus, args, index, mode, trace, build):
    arguments = {
        "procfs": ["--workloads-procfs-cpu-100ms"],
        "bpf": ["--workloads-bpf-strict", args.socket],
        "four-second": ["--workloads"],
    }[mode]
    key = f"{index:02d}-{mode}" + ("-trace" if trace else "")
    log = args.output / f"{key}.log"
    result = {}
    with tempfile.TemporaryDirectory(prefix="procglass-benchmark-") as directory, log.open("w") as stderr:
        env = dict(os.environ, XDG_CONFIG_HOME=directory, SDL_VIDEODRIVER="wayland")
        env.pop("PROCGLASS_TRACE_FRAMES", None)
        if trace:
            env["PROCGLASS_TRACE_FRAMES"] = "1"
        app = subprocess.Popen([str(args.desktop), *arguments], stderr=stderr, env=env)
        try:
            service, path = waitFor(lambda: status(bus, app.pid))
            pids = {"desktop": app.pid}
            if mode == "bpf":
                pids["helper"] = args.helper_pid
            time.sleep(args.warmup)
            result["tray"] = measure(pids, lambda: time.sleep(args.seconds))
            if build and not trace:
                subprocess.run(["ninja", "-C", str(build), "-t", "clean"], check=True, stdout=subprocess.DEVNULL)
                with (args.output / f"{key}-build.log").open("w") as buildLog:
                    result["build"] = measure(pids, lambda: subprocess.run(
                        ["cmake", "--build", str(build), "--target", "procglass_core", "procglass_linux",
                         "--parallel", "8"], stdout=buildLog, stderr=subprocess.STDOUT, check=True))
            openOverview(bus, app.pid, service, path, Path(directory))
            time.sleep(3)
            result["visible"] = measure(pids, lambda: time.sleep(args.seconds))
            call(bus, service, "/MenuBar", MENU, "Event", "(isvu)", (2, "clicked", GLib.Variant("i", 0), 0))
            if app.wait(10):
                raise RuntimeError(f"ProcGlass failed, see {log}")
        finally:
            if app.poll() is None:
                app.terminate()
                app.wait(4)
    if trace:
        for record in result.values():
            record["trace"] = summarizeTrace(log, record)
        if mode == "bpf" and not all(row["trace"]["workloadSources"]["1"] for row in result.values()):
            raise RuntimeError("The traced BPF arm did not observe BPF snapshots")
    (args.output / f"{key}.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(key, {name: round(window["combinedCpuMsPerSecond"], 2) for name, window in result.items()}, flush=True)


def headless(args, modes):
    rows = []
    if not args.baseline_only:
        check = subprocess.run([str(args.probe), "parity", args.socket], capture_output=True, text=True)
        (args.output / "cpu-parity.log").write_text(check.stdout + check.stderr, encoding="utf-8")
        check.check_returncode()
    for arm in range(args.rounds):
        for mode in (modes if arm % 2 == 0 else reversed(modes)):
            if mode == "four-second":
                continue
            command = [str(args.probe), mode]
            if mode == "bpf":
                command.append(args.socket)
            command.append(str(round(args.seconds * 10)))
            with subprocess.Popen(command, stdout=subprocess.PIPE, text=True) as process:
                if process.stdout.readline().strip() != "begin":
                    raise RuntimeError(f"CPU probe failed to warm up for {mode}")
                pids = {"helper": args.helper_pid} if mode == "bpf" else {}
                stdout = []
                reading = measure(pids, lambda: stdout.append(process.communicate()[0]))
                fields = dict(re.findall(r"(\w+)=([^ ]+)", stdout[0].strip()))
                if not fields or process.returncode not in (0, 1):
                    raise RuntimeError(f"CPU probe failed for {mode}")
                reading["probe"] = fields
                reading["combinedCpuMsPerSecond"] += (float(fields["user_ms"]) + float(fields["system_ms"])) / reading["seconds"]
                rows.append(reading)
    (args.output / "headless.json").write_text(json.dumps(rows, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=lambda path: Path(path).resolve())
    parser.add_argument("output", type=lambda path: Path(path).resolve())
    parser.add_argument("--socket", default="/run/procglass-dev/collector.sock")
    parser.add_argument("--helper-pid", type=int)
    parser.add_argument("--probe", type=lambda path: Path(path).resolve())
    parser.add_argument("--baseline-only", action="store_true")
    parser.add_argument("--rounds", default=2, type=int)
    parser.add_argument("--warmup", default=32, type=float)
    parser.add_argument("--seconds", default=12, type=float)
    parser.add_argument("--trace-only", action="store_true")
    args = parser.parse_args()
    if not args.baseline_only and (not args.helper_pid or args.helper_pid <= 1 or not Path(args.socket).is_socket()):
        parser.error("Provide the live helper's PID and socket or select --baseline-only")
    if min(args.rounds, args.warmup, args.seconds) <= 0:
        parser.error("Use positive repetitions and durations")
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "display.txt").write_text(subprocess.check_output(["kscreen-doctor", "-o"], text=True), encoding="utf-8")
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)
    modes = ["procfs", "four-second"] if args.baseline_only else ["procfs", "bpf", "four-second"]
    with ExitStack() as context:
        if not args.baseline_only:
            # Keep socket activation from retiring the helper PID between otherwise idle arms.
            keeper = context.enter_context(socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET))
            keeper.connect(args.socket)
        if args.probe and not args.trace_only:
            headless(args, modes)
        directory = context.enter_context(
            tempfile.TemporaryDirectory(prefix="procglass-benchmark-build-", dir=args.output))
        build = None if args.trace_only else Path(directory)
        if build:
            subprocess.run(["cmake", "-S", str(Path(__file__).resolve().parents[1]), "-B", str(build),
                            "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=clang",
                            "-DCMAKE_CXX_COMPILER=clang++", "-DPROCGLASS_BUILD_APP=OFF",
                            "-DBUILD_TESTING=OFF"], stdout=subprocess.DEVNULL, check=True)
            index = 0
            for arm in range(args.rounds):
                for mode in (modes if arm % 2 == 0 else reversed(modes)):
                    runArm(bus, args, index, mode, False, build)
                    index += 1
        for index, mode in enumerate(modes):
            runArm(bus, args, index, mode, True, None)


if __name__ == "__main__":
    main()
