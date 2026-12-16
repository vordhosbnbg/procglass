"""Time two independent, non-elevated D3D11 workers against a separate Windows PM diagnostic."""

import argparse
from contextlib import ExitStack
import ctypes
import json
import math
from pathlib import Path
import statistics
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsGpu import read, workers


def plan(full):
    compute, copy = ("compute", "copy") if full else ("compute60", "copy120")
    for _ in range(8):
        yield "idle", "idle"
        yield compute, "idle"
        yield "idle", copy
        yield compute, copy
        yield "idle", compute


def records(text, key):
    rows = []
    for line in text.splitlines():
        if line.startswith(key + "="):
            rows.append(dict(token.split("=", 1) for token in line.split() if "=" in token))
    return rows


def capture(worker, pm, output, full):
    if pm.exists():
        raise ValueError("Choose a fresh PM log and start workers before the diagnostic")
    ticks = ctypes.c_longlong()

    def now():
        if not ctypes.windll.kernel32.QueryPerformanceCounter(ctypes.byref(ticks)):
            raise ctypes.WinError()
        return ticks.value

    with output.open("x", encoding="utf-8") as file, ExitStack() as stack:
        jobs = [stack.enter_context(subprocess.Popen(
            [worker, "--worker"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)) for _ in range(2)]
        (a, high, low), (b, h, low2) = map(read, jobs)
        if (high, low) != (h, low2) or [a, b] != [p.pid for p in jobs]:
            raise RuntimeError("Workers do not match one adapter and two child PIDs")
        pair = next(pair for pair in plan(full) if "idle" not in pair)
        for kind in (*pair, "idle"):
            workers(jobs, [kind] * 2)
        workers(jobs, pair)
        print("ready", flush=True)
        limit = time.monotonic() + 60
        while time.monotonic() < limit:
            header = pm.read_text(encoding="utf-8-sig") if pm.exists() else ""
            if len(records(header, "clock")) >= 2:
                break
            time.sleep(.025)
        else:
            raise TimeoutError("Missing PM start")
        device, = records(header, "luid")
        luid = high << 32 | low
        if luid != int(device["luid"]) or int(device["node_mask"]) != 1:
            raise ValueError("Adapter mismatch")
        if not ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(ticks)):
            raise ctypes.WinError()
        hz = ticks.value
        if int(device["qpc_hz"]) != hz:
            raise ValueError("Mismatched QPC frequency")
        origin = int(records(header, "clock")[1]["qpc_end"])
        rows = []
        for i, pair in enumerate(plan(full)):
            target = origin + (1002 + i * 100) * hz // 1000
            time.sleep(max(0, (target - now()) / hz))
            if now() - target > hz // 20:
                raise RuntimeError("Missed worker deadline")
            rows.append(dict(pair=pair, times=workers(jobs, pair)))
        json.dump(dict(luid=luid, hz=hz, pids=[a, b], origin=origin, rows=rows), file)


def checkMapping(pm, samples, started):
    history, = records(pm, "history_slot")
    clock, = records(pm, "origin_ms")
    origin, anchor = int(clock["origin_ms"]), int(clock["anchor_ns"])
    peaks = int(history["instructions_s"]), int(history["bytes_s"])
    device, = records(pm, "luid")
    if (peaks != (21_504_000_000_000, 912_096_000_000) or not 0 <= int(history["history_slot"]) < 16
            or int(device["node_mask"]) != 1 or "name=NVIDIA GeForce RTX 3080 Ti " not in pm
            or origin < 0 or anchor != started):
        raise ValueError("Invalid history configuration")

    def relative(stamp):
        return origin + (int(stamp) - anchor) // 1_000_000

    last = origin
    for sample, row in zip(samples, records(pm, "mapped"), strict=True):
        begin, end, now = int(row["start_ms"]), int(row["end_ms"]), int(row["clock_ms"])
        if (row["mapped"] != sample["sample"] or not last <= begin < end <= now
                or (begin, end) != (relative(sample["begin_ns"]), relative(sample["end_ns"]))
                or abs(relative(sample["delivered_ns"]) - now) > 2):
            raise ValueError("Incorrect history window")
        last = end
        duration = int(sample["end_ns"]) - int(sample["begin_ns"])
        for raw, fraction, reference in zip(("instructions", "bytes"), ("execution", "bandwidth"), peaks):
            expected = float(sample[raw]) * 1e9 / (duration * reference)
            value = float(row[fraction])
            if not 0 <= value <= 1 or not math.isclose(value, expected, rel_tol=1e-12):
                raise ValueError("Incorrect history value")


def checkSamples(pm):
    device, = records(pm, "luid")
    before, start, stop = records(pm, "clock")
    hz = int(device["qpc_hz"])
    mask = int(device["node_mask"])
    if hz <= 0 or int(device["luid"]) <= 0 or mask <= 0 or mask & (mask - 1):
        raise ValueError("Invalid clock or device")
    for marker, name in zip((before, start, stop), ("before", "started", "stopped")):
        ns = int(marker["cupti_ns"])
        if marker["clock"] != name or not (int(marker["qpc_begin"]) * 10**9 <= ns * hz
                                          <= int(marker["qpc_end"]) * 10**9):
            raise ValueError("Counter clock outside QPC bracket")
    for key in ("enable", "configure", "start", "stop", "decode", "overflow", "disable", "host_deinitialize",
                "deinitialize"):
        status, = records(pm, key)
        if int(status[key]) != 0:
            raise ValueError(f"{key} failed")
    config, = records(pm, "config_bytes")
    metrics = [(row["metric"], row["scope"]) for row in records(pm, "metric")]
    if (config["passes"] != "1" or config["device_scope"] != "1" or metrics != [
            ("sm__thread_inst_executed_pred_on_realtime.sum", "device"), ("dram__bytes.sum", "device")]):
        raise ValueError("Expected both device counters in one pass")
    stream = records(pm, "stream_seconds")
    baseline, = records(pm, "baseline_begin_ns")
    last = int(baseline["baseline_end_ns"])
    samples = records(pm, "sample")
    counts, = records(pm, "populated")
    expected = 60
    if stream:
        params, = stream
        expected = int(params["stream_seconds"]) * 10
        capacity = int(params["capacity"])
        if not 60 <= expected <= 3200 or capacity != 128 or not 0 < int(params["counter_bytes"]) <= 32 * 1024**2:
            raise ValueError("Invalid stream limits")
        resets = records(pm, "reset")
        prior = 0
        for number, reset in enumerate(resets, 1):
            at = int(reset["completed"])
            if int(reset["reset"]) != number or not 96 <= at - prior <= capacity or at >= expected:
                raise ValueError("Unexpected counter image reset")
            prior = at
        if int(counts["resets"]) != len(resets) or expected - prior > capacity:
            raise ValueError("Missing counter image reset")
    begin, end = int(start["cupti_ns"]), int(stop["cupti_ns"])
    if (len(samples) != expected - 1 or int(counts["completed"]) != expected or int(counts["populated"]) != expected
            or int(before["cupti_ns"]) > begin or not begin < last < end or last - begin > 101_000_000):
        raise ValueError("Missing data or invalid baseline")
    periods, offsets, delays = [], [], []
    delivery = begin
    for number, row in enumerate(samples, 1):
        a, b = int(row["begin_ns"]), int(row["end_ns"])
        values = [float(row[k]) for k in ("instructions", "bytes")]
        if (int(row["sample"]) != number or abs(a - last) > (10_000 if stream else 0)
                or not 99_000_000 <= b - a <= 101_000_000 or b > end
                or not all(math.isfinite(x) and x >= 0 for x in values)):
            raise ValueError("Invalid sample or discontinuity")
        if stream:
            observed = int(row["delivered_ns"])
            if (observed < max(b, delivery) or not int(row["qpc_first"]) * 10**9 <= observed * hz
                    <= int(row["qpc_last"]) * 10**9):
                raise ValueError("Invalid delivery clock")
            delays.append(observed - b)
            delivery = observed
        offsets.append(a - last)
        periods.append(b - a)
        last = b
    if end - last > 101_000_000:
        raise ValueError("Missing final trigger")
    print(f"intervals={len(periods)} min_ns={min(periods)} max_ns={max(periods)}")
    if stream:
        delays.sort()
        latency = [delays[math.ceil(p * len(delays)) - 1] / 1e6 for p in (.5, .95, .99, 1)]
        print(f"p50/p95/p99/max_ms={latency} over_100ms={sum(d > 100_000_000 for d in delays)} "
              f"gaps={sum(s > 0 for s in offsets)} overlaps={sum(s < 0 for s in offsets)} "
              f"min/max_ns={min(offsets)}/{max(offsets)} cpu_ms_s={int(counts['cpu_100ns']) * 1e5 / (end - begin):.3f}")
    if any(records(pm, key) for key in ("history_slot", "mapped", "origin_ms")):
        checkMapping(pm, samples, begin)
    return device, start, samples


def compare(pm, log, full=False):
    device, start, samples = checkSamples(pm)
    hz = int(device["qpc_hz"])
    if (int(device["node_mask"]) != 1 or (log["hz"], log["luid"]) != (hz, int(device["luid"]))
            or log["origin"] != int(start["qpc_end"]) or len(log["pids"]) != 2 or len(set(log["pids"])) != 2):
        raise ValueError("Different capture or device")
    used = set()
    grouped = {}
    for index, (pair, row) in enumerate(zip(plan(full), log["rows"], strict=True)):
        if tuple(row["pair"]) != pair:
            raise ValueError("Unexpected workload")
        for kind, stamp in zip(pair, row["times"], strict=True):
            submit, done, first, final, frequency = stamp
            if (not log["origin"] < submit <= done or (kind == "idle" and any(stamp[2:]))
                    or (kind != "idle" and (frequency <= 0 or final <= first))):
                raise ValueError("Invalid D3D11 timestamp")
        begin = min(s[0] for s in row["times"]) * 10**9
        end = max(s[1] for s in row["times"]) * 10**9
        matches = [s for s in samples if int(s["begin_ns"]) * hz <= begin and end < int(s["end_ns"]) * hz]
        if len(matches) != 1 or matches[0]["sample"] in used:
            raise ValueError("Missing, shared or straddled PM observation")
        if int(matches[0]["sample"]) != 10 + index:
            raise ValueError("Worker missed its scheduled sample")
        if "idle" not in pair and max(s[0] for s in row["times"]) >= min(s[1] for s in row["times"]):
            raise ValueError("Workers failed to overlap")
        used.add(matches[0]["sample"])
        grouped.setdefault(pair, []).append(matches[0])
    for pair, batch in grouped.items():
        medians = [statistics.median(float(s[k]) for s in batch) for k in ("instructions", "bytes")]
        print(*pair, len(batch), *medians)
    return grouped


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pm", type=Path)
    parser.add_argument("workers", type=Path, nargs="?")
    parser.add_argument("--replay", action="store_true")
    parser.add_argument("--full", action="store_true", help="use 180 dispatches and 350 copies for overrun controls")
    parser.add_argument("--worker", type=Path,
                        default=Path("build/windows-msvc-headless/Release/procglass_windows_gpu_probe.exe"))
    options = parser.parse_args()
    if options.workers is None:
        if not options.replay:
            parser.error("Provide a worker log to capture or --replay to verify the PM stream")
        checkSamples(options.pm.read_text(encoding="utf-8-sig"))
    elif options.replay:
        compare(options.pm.read_text(encoding="utf-8-sig"), json.loads(options.workers.read_text(encoding="utf-8")),
                options.full)
    else:
        capture(options.worker, options.pm, options.workers, options.full)
