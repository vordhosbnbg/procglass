"""Read the installed NVIDIA driver's capabilities and independent 100 ms worker observations."""
import argparse
from contextlib import ExitStack
import csv
import ctypes as c
from pathlib import Path
import statistics
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))  # Also support the isolated Windows Python distribution.
from windowsGpu import read, workers


class Sample(c.Structure):
    _fields_ = [("timestamp", c.c_uint64), ("value", c.c_uint), ("padding", c.c_uint)]


class ProcessSample(c.Structure):
    _fields_ = [("pid", c.c_uint), ("timestamp", c.c_uint64), ("sm", c.c_uint),
                ("memory", c.c_uint), ("encoder", c.c_uint), ("decoder", c.c_uint)]


class Monitor:
    def __init__(self, stack, index):
        self.api = c.WinDLL("nvml.dll", winmode=0x800)  # LOAD_LIBRARY_SEARCH_SYSTEM32
        self.api.nvmlErrorString.restype = c.c_char_p
        self.gpu = c.c_void_p()
        self.check(self.api.nvmlInit_v2())
        stack.callback(self.api.nvmlShutdown)
        self.check(self.api.nvmlDeviceGetHandleByIndex_v2(index, c.byref(self.gpu)))
        name = c.create_string_buffer(128)
        self.check(self.api.nvmlDeviceGetName(self.gpu, name, len(name)))
        driver = c.create_string_buffer(128)
        self.check(self.api.nvmlSystemGetDriverVersion(driver, len(driver)))
        print(name.value.decode(), driver.value.decode())
        support = (c.c_uint * 2)(1, 0)
        query = getattr(self.api, "nvmlGpmQueryDeviceSupport", None)
        status = query(self.gpu, c.byref(support)) if query else None
        print("GPM query status", status, "support", support[1] if status == 0 else "unknown")
        self.device = (Sample * 4096)()
        self.clients = (ProcessSample * 4096)()
        self.stamps = [0, 0, 0]

    def check(self, status):
        if status:
            raise RuntimeError(self.api.nvmlErrorString(status).decode())

    def latest(self, metric, pids):
        previous = self.stamps[metric]
        count = c.c_uint(len(self.clients))
        since = c.c_uint64(previous)
        if metric == 0:
            status = self.api.nvmlDeviceGetProcessUtilization(self.gpu, self.clients, c.byref(count), since)
        else:
            kind = c.c_uint()
            status = self.api.nvmlDeviceGetSamples(self.gpu, metric, since, c.byref(kind), c.byref(count), self.device)
            if not status and kind.value != 1:
                raise RuntimeError("Expected NVML_VALUE_TYPE_UNSIGNED_INT")
        if status == 6:  # NVML_ERROR_NOT_FOUND
            return {}
        self.check(status)
        result = {}
        for row in (self.clients if metric == 0 else self.device)[:count.value]:
            if row.timestamp <= previous:
                continue
            self.stamps[metric] = max(row.timestamp, self.stamps[metric])
            if metric:
                result[row.timestamp] = row.value
            elif row.pid in pids:
                result.setdefault(row.timestamp, {})[row.pid] = (row.sm, row.memory)
        return result

    def power(self):
        value = c.c_uint()
        self.check(self.api.nvmlDeviceGetPowerUsage(self.gpu, c.byref(value)))
        return value.value


def verify_busy(options, stack, file):
    monitor = Monitor(stack, options.index)
    count = c.c_uint()
    monitor.check(monitor.api.nvmlDeviceGetCount_v2(c.byref(count)))
    if count.value != 1 or options.index != 0:
        raise RuntimeError("The recorder comparison requires a single NVML device")
    worker = stack.enter_context(subprocess.Popen(
        [options.worker, "--worker"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
    read(worker)
    monitor.latest(1, ())
    recorder = stack.enter_context(subprocess.Popen(
        [options.worker, "--busy", str(options.busy)], stdout=subprocess.PIPE, text=True))
    before, elapsed, after = read(recorder)
    if not 0 <= after - before <= 1000:
        raise RuntimeError("Unable to bracket the capture clock within one millisecond")
    origin = (before + after) // 2 - elapsed * 1000
    deadline = time.perf_counter()
    reference = {}
    for i in range(160):
        deadline += .1
        workers([worker], [("idle", "compute", "copy", "idle")[(i // 20) % 4]])
        time.sleep(max(0, deadline - time.perf_counter()))
        reference.update(monitor.latest(1, ()))
    lines, _ = recorder.communicate(timeout=5)
    reference.update(monitor.latest(1, ()))
    if recorder.returncode or not reference:
        raise RuntimeError("Missing timestamped busy readings")
    output = csv.writer(file)
    output.writerow(("hardware_ms", "begin_ms", "end_ms", "percent", "nvml_begin_us", "nvml_end_us",
                     "nvml_percent", "origin_us"))
    errors = []
    duration_errors = []
    widths = []
    seen = set()
    mismatches = 0
    for text in lines.splitlines():
        slot, begin, end, value = map(int, text.split())
        if slot != options.index:
            continue
        a = min(reference, key=lambda stamp: abs(stamp - origin - begin * 1000))
        b = min(reference, key=lambda stamp: abs(stamp - origin - end * 1000))
        output.writerow((options.busy, begin, end, value, a, b, reference[b], origin))
        # Two NVML clients can apply different clock corrections to the same
        # device sample. Compare both endpoints, and report duration drift separately.
        if begin < 6000 or a >= b or b in seen or value != reference[b]:
            mismatches += 1
        seen.add(b)
        errors.extend((abs(a - origin - begin * 1000), abs(b - origin - end * 1000)))
        duration_errors.append(abs((b-a) - (end-begin)*1000))
        widths.append(end - begin)
    if not widths:
        raise RuntimeError("No matching busy history")
    print(f"hardware={options.busy} ms intervals={len(widths)} spacing_ms="
          f"{min(widths)}/{statistics.median(widths)}/{max(widths)} max_offset_us={max(errors)}"
          f" max_duration_error_us={max(duration_errors)} mismatches={mismatches}")
    if mismatches or max(errors) > 10000 or max(duration_errors) > 4000:
        raise RuntimeError("Device busy observations did not match the reference clock")


def trial(options, stack, file):
    monitor = Monitor(stack, options.index)
    children = [stack.enter_context(subprocess.Popen(
        [options.worker, "--worker"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)) for _ in range(2)]
    (a, high, low), (b, high2, low2) = map(read, children)
    if (high, low) != (high2, low2):
        raise RuntimeError("Workers use different adapters")
    for mode in ("render", "compute", "copy", "idle"):
        workers(children, (mode, mode))
    time.sleep(8)  # Let startup, shader compilation and the board power average settle.
    for metric in range(3):
        monitor.latest(metric, (a, b))
    writer = csv.writer(file)
    writer.writerow(("step", "pid_a", "pid_b", "worker_pid", "work", "begin_qpc", "end_qpc", "gpu_ticks", "gpu_hz",
                     "read_us", "busy_stamp_us", "busy_pct", "memory_stamp_us", "memory_pct",
                     "client_stamp_us", "sm_a", "memory_a", "sm_b", "memory_b", "power_mW"))
    timestamps = [[], [], []]
    power = []
    deadline = time.perf_counter()
    cpu = time.process_time()
    for i in range(120):
        mode = ("idle", "compute", "copy", "render")[i // 30]
        active = (i + options.phase) % 2
        commands = ("idle", mode) if active else (mode, "idle")
        begin, end, first, last, hz = workers(children, commands)[active]
        deadline += .1
        time.sleep(max(0, deadline - time.perf_counter()))
        readings = [monitor.latest(metric, (a, b)) for metric in range(3)]
        finished = time.time_ns() // 1000
        power.append(monitor.power())
        for stamps, records in zip(timestamps, readings, strict=True):
            stamps.extend(sorted(records))
        clients, busy, memory = readings
        # A late poll can yield more than one sample. Keep every distinct timestamp.
        for stamp in sorted(set(clients) | set(busy) | set(memory)) or [None]:
            sample = clients.get(stamp, {})
            writer.writerow((i, a, b, (a, b)[active], mode, begin, end, last-first, hz, finished,
                             stamp if stamp in busy else "", busy.get(stamp, ""),
                             stamp if stamp in memory else "", memory.get(stamp, ""),
                             stamp if stamp in clients else "", *sample.get(a, ("", "")),
                             *sample.get(b, ("", "")), power[-1]))
    print(f"probe CPU ms={(time.process_time()-cpu)*1000:.2f}"
          f" last 1 s idle median W={statistics.median(power[20:30])/1000:.2f}")
    for name, stamps in zip(("worker", "busy", "memory"), timestamps, strict=True):
        periods = [(y-x)/1000 for x, y in zip(stamps, stamps[1:])]
        print(name, len(stamps), "min/median/max ms",
              (min(periods), statistics.median(periods), max(periods)) if periods else "no intervals")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--index", type=int, default=0, help="NVML adapter index matching the D3D11 default device")
    parser.add_argument("--phase", type=int, choices=(0, 1), default=0, help="Choose the first active worker")
    parser.add_argument("--busy", type=int, choices=(100, 500), help="Verify recorded windows against NVML timestamps")
    parser.add_argument("--worker", type=Path,
                        default=Path("build/windows-clang-headless-release/procglass_windows_gpu_probe.exe"))
    with ExitStack() as cleanup:
        opts = parser.parse_args()
        run = verify_busy if opts.busy else trial
        run(opts, cleanup, cleanup.enter_context(opts.output.open("x", encoding="utf-8", newline="")))
