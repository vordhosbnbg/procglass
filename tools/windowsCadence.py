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
        return (child.pid, start), ((end - start) / 10000, (kernel + user) / 10000)


def report(output, truth):
    lines = output.splitlines()
    print(lines[0], lines[-1])
    found = usable = 0
    observed = 0
    edges = []
    for line in lines[1:-1]:
        row = fields(line)
        if "worker" not in row:
            continue
        key = int(row["worker"]), int(row["start"])
        if key not in truth:
            continue
        found += 1
        if int(row["deltas"]):
            usable += 1
            observed += float(row["cpu_ms"])
            edges.append(truth[key][0] - (int(row["last_ms"]) - int(row["first_ms"])))
    actual = sum(cpu for _, cpu in truth.values())
    edge = statistics.median(edges) if edges else float("nan")
    print(f"found={found}/{len(truth)} usable={usable} observed_ms={observed:.1f} "
          f"actual_ms={actual:.1f} recovered={100 * observed / actual:.1f}% median_uncovered_ms={edge:.1f}")


def compare(exe, workload):
    probes = []
    build = None
    try:
        for period in ("500", "100"):
            probe = subprocess.Popen([exe, "clang" if workload else "procglass", period],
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
    if len(sys.argv) not in (2, 3):
        sys.exit("Usage: windowsCadence.py SAMPLER_EXE [FRESH_HEADLESS_BUILD_DIRECTORY]")
    compare(pathlib.Path(sys.argv[1]).resolve(), sys.argv[2] if len(sys.argv) == 3 else None)
