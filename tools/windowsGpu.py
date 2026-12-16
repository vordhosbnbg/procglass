"""Compare adjacent D3D11 worker bursts with three native GPU counter readers."""
import argparse
from contextlib import ExitStack
import csv
from pathlib import Path
import statistics
import subprocess
import time


def read(child):
    line = child.stdout.readline()
    if not line:
        raise RuntimeError(f"Child {child.pid} exited with code {child.wait(timeout=5)}")
    return list(map(int, line.split()))


def workers(children, commands):
    for child, cmd in zip(children, commands, strict=True):
        print(cmd, file=child.stdin, flush=True)
    return [read(child) for child in children]


def sample(reader, order, nodes):
    print(order % 3, file=reader.stdin, flush=True)
    raw = iter(read(reader))
    result = {}
    for source in ("pdh", "perflib", "direct"):
        before, after, rows, unmatched = (next(raw) for _ in range(4))
        clients = []
        for _ in range(2):
            size = next(raw)
            engines = [(next(raw), next(raw)) for _ in range(nodes)]
            clients.append((size, engines))
        result[source] = (before, after, rows, unmatched, clients)
    if next(raw, None) is not None:
        raise ValueError("Unexpected counter rows")
    return result


def busiest(before, after, frequency):
    candidates = []
    for node, ((start, a), (end, b)) in enumerate(zip(before, after, strict=True)):
        if not start or end <= start or b < a:
            return -1, 0, 0, -1
        # Both performance counters and the direct running-time field on this
        # build report the same raw counts. Check the scale against GPU time.
        delta = b - a
        fraction = delta / 10_000_000 / ((end - start) / frequency)
        candidates.append((fraction, -node, delta, end - start))
    fraction, negative, delta, elapsed = max(candidates)
    return -negative, delta, elapsed, round(fraction, 7)


def schedule(pairs):
    for kind in ("render", "compute", "copy", "allocate"):
        for _ in range(pairs):
            yield kind, "idle"
            yield "idle", kind
    for _ in range(pairs):
        yield "idle", "idle"
        yield "render", "compute"
    for _ in range(pairs):
        yield "saturate", "idle"
        yield "idle", "saturate"


def trial(options, stack):
    def launch(path, *args):
        return stack.enter_context(subprocess.Popen(
            [path, *map(str, args)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))

    children = [launch(options.worker, "--worker") for _ in range(2)]
    (a, high, low), (b, high2, low2) = map(read, children)
    if (high, low) != (high2, low2) or [a, b] != [p.pid for p in children]:
        raise RuntimeError("Workers do not match one adapter and two child PIDs")
    reader = launch(options.counters, a, b, low, high)
    nodes, hz = read(reader)
    for i, mode in enumerate(("render", "compute", "copy", "allocate", "idle", "idle")):
        workers(children, (mode, mode))
        time.sleep(.1)
        previous = sample(reader, i, nodes)
    deadline = time.perf_counter()
    for i, commands in enumerate(schedule(options.pairs)):
        deadline += options.period / 1000
        stamps = workers(children, commands)
        time.sleep(max(0, deadline - time.perf_counter()))
        current = sample(reader, i, nodes)
        for source, (start, end, rows, unmatched, clients) in current.items():
            baseline = previous[source]
            row = dict(period_ms=options.period, step=i, source=source, qpc_hz=hz,
                       luid=(high << 32) | low, nodes=nodes, rows=rows, unmatched=unmatched,
                       query_begin=start, query_end=end, previous_end=baseline[1])
            for w, (pid, mode, times, client) in enumerate(zip((a, b), commands, stamps, clients, strict=True)):
                begin, finish, gpu_start, gpu_end, gpu_hz = times
                size, engines = client
                node, delta, elapsed, fraction = busiest(baseline[4][w][1], engines,
                                                        hz if source == "direct" else 10_000_000)
                item = dict(pid=pid, mode=mode, start=begin, finish=finish, gpu_start=gpu_start,
                            gpu_end=gpu_end, gpu_hz=gpu_hz, bytes=size, node=node, running=delta,
                            elapsed=elapsed, fraction=fraction)
                row.update({f"{key}{w}": value for key, value in item.items()})
            yield row
        previous = current


def summarize(rows):
    for source in ("pdh", "perflib", "direct"):
        samples = [s for s in rows if s["source"] == source]
        costs = sorted((s["query_end"] - s["query_begin"]) * 1e6 / s["qpc_hz"] for s in samples)
        missing = sum(s["rows"] == 0 for s in samples)
        print(f"{source} cost_us p50={statistics.median(costs):.1f} p95={costs[int(.95*len(costs))]:.1f}"
              f" missing={missing}")
        for mode in ("render", "compute", "copy", "allocate", "idle", "overlap", "saturate"):
            checked = correct = late = 0
            errors = []
            for s in samples:
                pair = s["mode0"], s["mode1"]
                kind = ("overlap" if "idle" not in pair else pair[1] if pair[0] == "idle" else pair[0])
                if kind != mode or (kind == "allocate" and source == "direct"):
                    continue
                checked += 1
                if any(s[f"start{i}"] < s["previous_end"] or s[f"finish{i}"] >= s["query_begin"] for i in range(2)):
                    late += 1
                    continue
                amounts = [s[f"fraction{i}"] for i in range(2)]
                if kind == "allocate":
                    w = pair.index(mode)
                    correct += s[f"bytes{w}"] - s[f"bytes{1-w}"] >= 63 * 1024 * 1024 and s[f"bytes{1-w}"] >= 0
                elif all(0 <= amount <= 1 for amount in amounts):
                    if kind == "idle":
                        correct += max(amounts) == 0
                    elif kind == "overlap":
                        correct += min(amounts) > 0
                    else:
                        w = pair.index(mode)
                        correct += amounts[w] > amounts[1-w]
                        gpu = (s[f"gpu_end{w}"] - s[f"gpu_start{w}"]) / s[f"gpu_hz{w}"]
                        errors.append(abs(s[f"running{w}"] / 10_000_000 - gpu) * 1000)
            if checked:
                error = f" median_abs_ms={statistics.median(errors):.3f}" if errors else ""
                print(f"  {mode}={correct}/{checked} outside={late}{error}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    base = Path("build/windows-msvc-headless/Release")
    parser.add_argument("output", type=Path)
    parser.add_argument("--period", type=int, choices=(100, 500), default=100)
    parser.add_argument("--pairs", type=int, choices=range(1, 21), default=5)
    parser.add_argument("--worker", type=Path, default=base / "procglass_windows_gpu_probe.exe")
    parser.add_argument("--counters", type=Path, default=base / "procglass_windows_gpu_counters.exe")
    opts = parser.parse_args()
    with ExitStack() as cleanup, opts.output.open("x", newline="", encoding="utf-8") as file:
        observations = []
        for entry in trial(opts, cleanup):
            if not observations:
                writer = csv.DictWriter(file, fieldnames=entry)
                writer.writeheader()
            writer.writerow(entry)
            observations.append(entry)
    summarize(observations)
