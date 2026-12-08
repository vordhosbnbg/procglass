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

TICK_MS = 1000 / os.sysconf("SC_CLK_TCK")
SOURCES = {"bpf": 1, "reference": 1, "iterator": 1, "scheduler": 3}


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


def processReading(pid):
    stat = Path("/proc", str(pid), "stat").read_text().rpartition(") ")[2].split()
    return readProcess(pid), int(stat[11]), int(stat[12])


def machineReading():
    with Path("/proc/stat").open() as stream:
        user, nice, system, _, _, irq, softirq, *_ = map(int, stream.readline().split()[1:])
    return user + nice, system + irq + softirq


def measure(pids, work):
    before = {name: processReading(pid) for name, pid in pids.items()}
    machineBefore = machineReading()
    start = time.monotonic_ns()
    work()
    end = time.monotonic_ns()
    machineAfter = machineReading()
    after = {name: processReading(pid) for name, pid in pids.items()}
    byProcess = {}
    for name in pids:
        old, oldUser, oldSystem = before[name]
        new, newUser, newSystem = after[name]
        byProcess[name] = {
            "cpuMs": (new.cpuNs - old.cpuNs) / 1e6,
            "userCpuMs": (newUser - oldUser) * TICK_MS,
            "systemCpuMs": (newSystem - oldSystem) * TICK_MS,
            "rssKiB": new.rssKiB,
            "voluntarySwitches": sum(value - old.voluntary.get(tid, 0)
                                     for tid, value in new.voluntary.items()),
        }
    duration = (end - start) / 1e9
    return {"startUs": start // 1000, "endUs": end // 1000, "seconds": duration, "processes": byProcess,
            "machineUserCpuMs": (machineAfter[0] - machineBefore[0]) * TICK_MS,
            "machineKernelCpuMs": (machineAfter[1] - machineBefore[1]) * TICK_MS,
            "combinedCpuMsPerSecond": sum(proc["cpuMs"] for proc in byProcess.values()) / duration}


def summarizeTrace(log, result, mode):
    period = 4000 if mode == "four-second" else 100
    expectedSource = SOURCES.get(mode, 0)
    origin = None
    with log.open() as stream:
        samples, services, presentations, discards = [], [], [], 0
        for line in stream:
            fields = {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", line)}
            if line.startswith("procglass workload-sample "):
                origin = fields["origin_ms"] * 1000
                stamp = origin + fields["slot_ms"] * 1000
                if result["startUs"] <= stamp < result["endUs"]:
                    samples.append(fields)
                continue
            if line.startswith("procglass service-sample "):
                stamp = (fields["origin_ms"] + fields["slot_ms"]) * 1000
                if result["startUs"] <= stamp < result["endUs"]:
                    services.append(fields)
                continue
            stamp = fields.get("us", fields.get("paint_us", -1))
            if not result["startUs"] <= stamp < result["endUs"]:
                continue
            if line.startswith("procglass presented "):
                presentations.append(fields["presented_ns"])
            elif line.startswith("procglass discarded "):
                discards += 1
    if origin is None:
        raise RuntimeError(f"No workload trace in {log}")
    # Round up to include a deadline at the start and exclude one at the end.
    periodUs = period * 1000
    expected = range(max(0, -((origin - result["startUs"]) // periodUs)),
                     max(0, -((origin - result["endUs"]) // periodUs)))
    complete = {sample["slot_ms"] // period: sample for sample in samples
                if sample["source"] == expectedSource and sample["scan_ok"]}
    observed = [complete[slot] for slot in expected if slot in complete]
    missing = len(expected) - len(observed)
    late = sum(sample["completed_ms"] - sample["slot_ms"] >= period for sample in observed)
    groups = services or [sample for sample in observed if "groups" in sample]
    return {
        "workloadSources": {str(src): sum(sample["source"] == src for sample in samples) for src in range(4)},
        "sampleSpacingMs": [b["observed_ms"] - a["observed_ms"] for a, b in zip(observed, observed[1:])],
        "desktopSampleUs": [sample["desktop_us"] for sample in observed],
        "helperSampleUs": [sample["helper_us"] for sample in observed] if mode in SOURCES else [],
        "deadlineToCompletionMs": [sample["completed_ms"] - sample["slot_ms"] for sample in observed],
        "scheduledSlots": len(expected),
        "unobservedSlots": missing,
        "lateCompletions": late,
        "missedDeadlines": missing + late,
        "records": [sample["records"] for sample in observed],
        "groups": [sample["groups"] for sample in groups],
        "serviceSamples": sum(sample["scan_ok"] for sample in services),
        "serviceSampleSpacingMs": [b["observed_ms"] - a["observed_ms"] for a, b in zip(services, services[1:])],
        "omitted": sum(sample["omitted"] for sample in samples),
        "missingCpu": sum(sample["missed"] for sample in samples),
        "missedProcesses": sum(sample["proc_missed"] for sample in samples),
        "missedGroups": sum(sample["groups_missed"] for sample in groups),
        "unlabeled": [sample["unlabeled"] for sample in observed if "unlabeled" in sample],
        "unresolvedMembership": [sample["unresolved_membership"] for sample in observed
                                 if "unresolved_membership" in sample],
        "presentationSpacingMs": [(b - a) / 1e6 for a, b in zip(presentations, presentations[1:])],
        "presented": len(presentations),
        "discarded": discards,
    }


def runArm(bus, args, index, mode, trace, build):
    arguments = {
        "procfs": ["--workloads-procfs-cpu-100ms"],
        "bpf": ["--workloads-bpf-strict", args.socket],
        "reference": ["--workloads-bpf", args.socket],
        "iterator": ["--workloads-bpf", args.socket],
        "scheduler": ["--workloads-bpf-events", args.scheduler_socket],
        "four-second": ["--workloads"],
    }[mode]
    key = f"{index:02d}-{mode}" + ("-trace" if trace else "")
    log = args.output / f"{key}.log"
    desktop = args.reference_desktop if mode == "reference" else args.desktop
    result = {}
    with tempfile.TemporaryDirectory(prefix="procglass-benchmark-") as directory, log.open("w") as stderr:
        env = dict(os.environ, XDG_CONFIG_HOME=directory, SDL_VIDEODRIVER="wayland")
        env.pop("PROCGLASS_TRACE_FRAMES", None)
        if trace:
            env["PROCGLASS_TRACE_FRAMES"] = "1"
        app = subprocess.Popen([str(desktop), *arguments], stderr=stderr, env=env)
        try:
            service, path = waitFor(lambda: status(bus, app.pid))
            pids = {"desktop": app.pid}
            if mode in SOURCES:
                pids["helper"] = args.scheduler_pid if mode == "scheduler" else args.helper_pid
            warmup = args.trace_warmup if trace and args.trace_warmup else args.warmup
            print(f"{key} warming for {warmup:g}s", flush=True)
            time.sleep(warmup)
            result["tray"] = measure(pids, lambda: time.sleep(args.seconds))
            if build:
                subprocess.run(["ninja", "-C", str(build), "-t", "clean"], check=True, stdout=subprocess.DEVNULL)
                with (args.output / f"{key}-build.log").open("w") as buildLog:
                    result["build"] = measure(pids, lambda: subprocess.run(
                        ["cmake", "--build", str(build), "--target", "procglass_core", "procglass_linux",
                         "--parallel", "8"], stdout=buildLog, stderr=subprocess.STDOUT, check=True))
            openOverview(bus, app.pid, service, path, Path(directory))
            time.sleep(3)
            result["visible"] = measure(pids, lambda: time.sleep(args.seconds))
            if trace:
                # Preserve a request that was due inside the window and is still in flight.
                time.sleep(0.2)
            call(bus, service, "/MenuBar", MENU, "Event", "(isvu)", (2, "clicked", GLib.Variant("i", 0), 0))
            if app.wait(10):
                raise RuntimeError(f"ProcGlass failed, see {log}")
        finally:
            if app.poll() is None:
                app.terminate()
                app.wait(4)
    if trace:
        for record in result.values():
            record["trace"] = summarizeTrace(log, record, mode)
        if mode in SOURCES and not all(row["trace"]["workloadSources"][str(SOURCES[mode])] for row in result.values()):
            raise RuntimeError(f"The traced {mode} arm did not observe its requested workload source")
    (args.output / f"{key}.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(key, {name: round(window["combinedCpuMsPerSecond"], 2) for name, window in result.items()}, flush=True)


def headless(args, modes):
    rows = []
    if "bpf" in modes:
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
    parser.add_argument("--reference-desktop", type=lambda path: Path(path).resolve())
    parser.add_argument("--scheduler-socket", default="/run/procglass-dev/scheduler.sock")
    parser.add_argument("--scheduler-pid", type=int)
    parser.add_argument("--mode", action="append", choices=["reference", "iterator", "scheduler", "bpf", "procfs",
                                                          "four-second"])
    parser.add_argument("--probe", type=lambda path: Path(path).resolve())
    parser.add_argument("--baseline-only", action="store_true")
    parser.add_argument("--rounds", default=2, type=int)
    parser.add_argument("--warmup", default=32, type=float)
    parser.add_argument("--seconds", default=12, type=float)
    parser.add_argument("--trace-only", action="store_true")
    parser.add_argument("--trace-warmup", type=float)
    parser.add_argument("--skip-traces", action="store_true")
    args = parser.parse_args()
    if args.mode:
        modes = args.mode
    elif args.reference_desktop:
        modes = ["reference", "iterator", "four-second"]
        if args.scheduler_pid:
            modes.append("scheduler")
    else:
        modes = ["procfs", "four-second"] if args.baseline_only else ["procfs", "bpf", "four-second"]
    if set(modes) & {"bpf", "iterator", "reference"} and (
            not args.helper_pid or args.helper_pid <= 1 or not Path(args.socket).is_socket()):
        parser.error("Provide the live iterator helper's PID and socket")
    if "scheduler" in modes and (
            not args.scheduler_pid or args.scheduler_pid <= 1 or not Path(args.scheduler_socket).is_socket()):
        parser.error("Provide the live scheduler helper's PID and socket")
    if "reference" in modes and not args.reference_desktop:
        parser.error("Provide the reference desktop executable")
    if args.probe and set(modes) & {"reference", "iterator", "scheduler"}:
        parser.error("The headless parity probe compares the original CPU-only modes")
    if min(args.rounds, args.warmup, args.seconds) <= 0:
        parser.error("Use positive repetitions and durations")
    if args.trace_warmup is not None and args.trace_warmup <= 0:
        parser.error("Use a positive diagnostic warmup")
    if args.trace_only and args.skip_traces:
        parser.error("Select diagnostics, timing, or both")
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "display.txt").write_text(subprocess.check_output(["kscreen-doctor", "-o"], text=True), encoding="utf-8")
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)
    with ExitStack() as context:
        if set(modes) & {"bpf", "iterator", "reference"}:
            # Keep socket activation from retiring the helper PID between otherwise idle arms.
            keeper = context.enter_context(socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET))
            keeper.connect(args.socket)
        if args.probe and not args.trace_only:
            headless(args, modes)
        directory = context.enter_context(
            tempfile.TemporaryDirectory(prefix="procglass-benchmark-build-", dir=args.output))
        build = Path(directory)
        subprocess.run(["cmake", "-S", str(Path(__file__).resolve().parents[1]), "-B", str(build),
                        "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=clang",
                        "-DCMAKE_CXX_COMPILER=clang++", "-DPROCGLASS_BUILD_APP=OFF",
                        "-DBUILD_TESTING=OFF"], stdout=subprocess.DEVNULL, check=True)
        if not args.trace_only:
            index = 0
            for arm in range(args.rounds):
                for mode in (modes if arm % 2 == 0 else reversed(modes)):
                    runArm(bus, args, index, mode, False, build)
                    index += 1
        if not args.skip_traces:
            for index, mode in enumerate(modes):
                runArm(bus, args, index, mode, True, build)


if __name__ == "__main__":
    main()
