"""R-005 workload on a private Windows desktop. Run from the repository root."""
import argparse
from contextlib import ExitStack
import csv
from pathlib import Path
import subprocess
import sys
import time

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsNetwork import read, send

modes = ("absent", "sampler", "cold", "hidden", "visible", "scrub")
fields = ("mode period workload seconds cpu_ms_s rss_mib private_mib timer_wakes_s scans_s frames_s "
          "engine_windows busy_percent build_s bursts path_batches_s gpu_batches_s gpu_overruns").split()


def query(child, command=b"?"):
    child.stdin.write(command)
    child.stdin.flush()
    line = child.stdout.readline()
    if not line:
        raise RuntimeError(f"No probe output, exit={child.wait(timeout=10)}")
    row = list(map(float, line.split()))
    if len(row) != 14:
        raise ValueError(f"Bad sample {line!r}")
    return row


def window(writer, mode, period, workload, child, action):
    before = query(child) if child else None
    wall = time.perf_counter()
    bursts = action()
    duration = time.perf_counter() - wall
    row = dict(mode=mode, period=period, workload=workload, seconds=round(duration, 3))
    if workload == "build":
        row["build_s"] = round(duration, 3)
    elif workload == "mixed":
        row["bursts"] = bursts
    if child:
        after = query(child)
        if bool(after[7]) != (mode in ("visible", "scrub")) or after[7:9] != before[7:9] or after[7] != after[8]:
            raise RuntimeError(f"Unexpected window/renderer state in {mode}: {before} {after}")
        elapsed = (after[0] - before[0]) / 1000
        scans, paths, gpu, overruns = (after[i] - before[i] for i in (5, 11, 12, 13))
        # One request may already be running at the beginning of the window.
        if not (0 <= paths <= scans and 0 <= gpu <= scans and 0 <= overruns <= gpu + 1):
            raise RuntimeError(f"Inconsistent worker counts in {mode}: {before} {after}")
        row.update(seconds=round(elapsed, 3), cpu_ms_s=round((after[1]-before[1])/10000/elapsed, 3),
                   rss_mib=round(after[2]/2**20, 2), private_mib=round(after[3]/2**20, 2),
                   timer_wakes_s=round((after[4]-before[4])/elapsed, 3),
                   scans_s=round(scans/elapsed, 3), path_batches_s=round(paths/elapsed, 3),
                   gpu_batches_s=round(gpu/elapsed, 3), gpu_overruns=int(overruns),
                   frames_s=round((after[6]-before[6])/elapsed, 3),
                   engine_windows=int(after[9]), busy_percent=after[10] if after[9] else "")
    writer.writerow(row)


def mix(worker, seconds):
    start = time.perf_counter()
    count = 0
    for i in range(10 * seconds):
        time.sleep(max(0, start + i/10 - time.perf_counter()))
        send(worker, ("write", "idle", "read", "idle")[i % 4])
        read(worker)
        count += int(i % 2 == 0)
    time.sleep(max(0, start + seconds - time.perf_counter()))
    return count


def measure(writer, root, desktop, probe, mode, period, quick, nvidia=False):
    # A new, dedicated tree for each clean build. Never clean the user's build.
    tree = root / f"{mode}-{period}"
    tree.mkdir()
    with (tree / "build.log").open("x") as log, ExitStack() as stack:
        def cmake(*args):
            subprocess.run(["cmake", *args], stdout=log, stderr=subprocess.STDOUT, check=True)

        if not quick:
            cmake("--preset", "windows-clang-headless-release", "-B", tree, "-DBUILD_TESTING=OFF")
        child = None
        if mode != "absent":
            child = stack.enter_context(subprocess.Popen(
                [desktop, "--cost", mode, str(period)] + (["--nvidia"] if nvidia else []),
                stdin=subprocess.PIPE, stdout=subprocess.PIPE))
            if mode == "hidden":
                time.sleep(3)
                if query(child)[6] <= 0:
                    raise RuntimeError("Renderer never submitted before hiding")
                child.stdin.write(b"h")
                child.stdin.flush()
            time.sleep(2 if quick else 12)
        try:
            window(writer, mode, period, "idle", child, lambda: time.sleep(1 if quick else 8))
            if not quick:
                window(writer, mode, period, "build", child, lambda: cmake(
                    "--build", tree, "--target", "procglass_windows", "procglass_presentation", "-j", "8"))
                with subprocess.Popen([sys.executable, Path(__file__).with_name("windowsHistory.py"), "--job", probe],
                                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as worker:
                    read(worker)
                    mix(worker, 2)
                    window(writer, mode, period, "mixed", child, lambda: mix(worker, 8))
                if worker.returncode:
                    raise RuntimeError("Mixed workload failed")
            if mode == "sampler":
                row = query(child, b"p")
                writer.writerow(dict(mode=mode,period=period,workload="publication",rss_mib=round(row[2]/2**20,2),
                                     private_mib=round(row[3]/2**20,2)))
        finally:
            if child and child.poll() is None:
                child.stdin.write(b"q")
                child.stdin.flush()
                if child.wait(timeout=10):
                    raise RuntimeError("Desktop probe failed")
    print(mode, period, "done", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path)
    parser.add_argument("probe", type=Path)
    parser.add_argument("root", type=Path)
    parser.add_argument("--quick", action="store_true")
    parser.add_argument("--nvidia", action="store_true", help="require an active Windows NVIDIA session in each probe")
    parser.add_argument("--modes", nargs="+", choices=modes, default=modes)
    parser.add_argument("--reverse", action="store_true")
    args = parser.parse_args()
    args.root.mkdir()
    trials = [(mode, p) for i, mode in enumerate(args.modes)
              for p in ([0] if mode == "absent" else ((500,100) if i%2 else (100,500)))]
    with (args.root / "costs.csv").open("x", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields, lineterminator="\n")
        writer.writeheader()
        for mode, period in (reversed(trials) if args.reverse else trials):
            measure(writer, args.root, args.desktop.resolve(), args.probe.resolve(), mode, period, args.quick, args.nvidia)
            stream.flush()


if __name__ == "__main__":
    main()
