"""Compare two live samplers against the same short-lived workers on Windows."""
import ctypes
import pathlib
import statistics
import subprocess
import sys
import time


def fields(line):
    return dict(word.split("=") for word in line.split())


def worker(exe, duration):
    with subprocess.Popen([exe, "--worker", str(duration)]) as child:
        if child.wait(timeout=10):
            raise RuntimeError("Worker failed")
        # Keep the original process handle through exit, even if the PID gets reused.
        times = [ctypes.c_ulonglong() for _ in range(4)]
        if not ctypes.windll.kernel32.GetProcessTimes(
            ctypes.c_void_p(int(child._handle)), *(ctypes.byref(t) for t in times)
        ):
            raise ctypes.WinError()
        start, end, kernel, user = (value.value for value in times)
        return (child.pid, start), (end, (kernel + user) / 10000)


def report(output, truth):
    lines = output.splitlines()
    print(lines[0], lines[-1])
    found = set()
    usable = exits = 0
    queries = []
    observed = 0
    edges = []
    for line in lines[1:-1]:
        row = fields(line)
        if "query_begin" in row:
            queries.append((int(row["query_begin"]), int(row["query_end"])))
        if "allocations" in row:
            print(line)
        if "worker" not in row:
            continue
        key = int(row["worker"]), int(row["start"])
        if key not in truth:
            continue
        found.add(key)
        exits += int(row.get("exits", 0))
        if int(row["deltas"]):
            usable += 1
            observed += float(row["cpu_ms"])
            edges.append((truth[key][0] - key[1]) / 10000 - (int(row["last_ms"]) - int(row["first_ms"])))
    actual = sum(cpu for _, cpu in truth.values())
    edge = statistics.median(edges) if edges else float("nan")
    print(f"found={len(found)}/{len(truth)} usable={usable} exits={exits} observed_ms={observed:.1f} "
          f"actual_ms={actual:.1f} recovered={100 * observed / actual:.1f}% median_outside_live_scans_ms={edge:.1f}")
    if queries:
        if any(a > b for a, b in queries) or any(b > c for (_, b), (c, _) in zip(queries, queries[1:])):
            raise RuntimeError("Discontinuous scan clock")
        between = {key for key, (end, _) in truth.items()
                   if any(b < key[1] <= end < c for (_, b), (c, _) in zip(queries, queries[1:]))}
        if between & found:
            raise RuntimeError("Worker lifetime contradicts scan brackets")
        print(f"between_scans={len(between)} other_misses={len(truth.keys() - found - between)}")


def compare(exe, workload, diagnose):
    probes = []
    build = None
    try:
        for period in ("500", "100"):
            command = [exe, "clang" if workload else "procglass", period]
            if diagnose:
                command.append("--diagnose")
            probe = subprocess.Popen(command,
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
            probes.append(probe)
            if probe.stdout.readline().strip() != "Ready":
                raise RuntimeError("Probe did not start")
        time.sleep(1)
        if workload:
            build = subprocess.Popen(["cmake", "--build", workload, "--target",
                                      "procglass_windows", "procglass_presentation", "-j", "6"],
                                     stdout=subprocess.DEVNULL)
        truth = {}
        for duration in [50, 150, 300, 650, 1100] * 4:
            key, data = worker(exe, duration)
            truth[key] = data
            time.sleep(.037)
        if build and build.wait():
            raise RuntimeError("Workload build failed")
        time.sleep(1)
        for probe in probes:
            output, _ = probe.communicate("\n", timeout=10)
            if probe.returncode:
                raise RuntimeError("Sampler did not observe the workload")
            report(output, truth)
    finally:
        for probe in probes:
            if probe.poll() is None:
                probe.communicate("\n")
        if build:
            build.wait()


if __name__ == "__main__":
    diagnose = sys.argv[-1] == "--diagnose"
    if diagnose:
        sys.argv.pop()
    if len(sys.argv) not in (2, 3):
        sys.exit("Usage: windowsCadence.py SAMPLER_EXE [FRESH_HEADLESS_BUILD_DIRECTORY] [--diagnose]")
    compare(pathlib.Path(sys.argv[1]).resolve(), sys.argv[2] if len(sys.argv) == 3 else None, diagnose)
