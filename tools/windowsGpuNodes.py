"""Compare D3DKMT process node timing and packet counts with D3D11 worker logs."""

import argparse
from contextlib import ExitStack
import gzip
import json
from pathlib import Path
import statistics
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsGpu import read, schedule, workers


def commands(pairs):
    yield from schedule(pairs)
    # Timestamp queries alone, then a short and long command stream competing.
    for _ in range(pairs):
        yield "marker", "idle"
        yield "idle", "marker"
        yield "render", "marker"
        yield "marker", "compute"
    yield "idle", "idle"
    yield "idle", "idle"


def capture(base, period, pairs):
    with ExitStack() as stack:
        def launch(name, *args):
            exe = base / f"procglass_windows_gpu_{name}.exe"
            return stack.enter_context(subprocess.Popen(
                [exe, *map(str, args)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))

        children = [launch("probe", "--worker") for _ in range(2)]
        (a, high, low), (b, h, low2) = map(read, children)
        if (high, low) != (h, low2) or [a, b] != [p.pid for p in children]:
            raise RuntimeError("Workers do not match one adapter and two child PIDs")
        reader = launch("counters", a, b, low, high, "--nodes")
        nodes, hz, scheduling = read(reader)

        def sample(i):
            print(i % 2, file=reader.stdin, flush=True)
            data = read(reader)
            if len(data) != 2 * (2 + 12 * nodes):
                raise RuntimeError("Incomplete node data")
            values = iter(data)
            result = []
            for _ in range(2):
                start, end = next(values), next(values)
                clients = [[[next(values) for _ in range(6)] for _ in range(nodes)] for _ in range(2)]
                result.append([start, end, clients])
            return result

        for i, mode in enumerate(("render", "compute", "copy", "allocate", "idle", "idle")):
            workers(children, (mode, mode))
            time.sleep(.1)
            baseline = sample(i)
        data = dict(period=period, pairs=pairs, pids=[a, b], luid=high << 32 | low,
                    nodes=nodes, hz=hz, hardware_scheduling=scheduling, baseline=baseline, rows=[])
        step = period / 1000
        deadline = time.perf_counter()
        for i, pair in enumerate(commands(pairs)):
            deadline += step
            stamps = workers(children, pair)
            time.sleep(max(0, deadline - time.perf_counter()))
            current = sample(i)
            data["rows"].append(dict(step=i, pair=pair, stamps=stamps, samples=current))
            # Never squeeze a late pair and its successor into one period.
            if time.perf_counter() - deadline >= step / 2:
                deadline = time.perf_counter()
        return data


def measurements(previous, current, hz, nodes):
    start, end, clients = current
    if not 0 < previous[0] <= previous[1] < start <= end or len(clients) != 2:
        raise ValueError("Invalid batch")
    values = []
    for old, new in zip(previous[2], clients, strict=True):
        if len(new) != nodes:
            raise ValueError("Unexpected node count")
        peak = 0
        totals = [0] * 4
        for before, after in zip(old, new, strict=True):
            if not (len(after) == len(before) == 6 and previous[0] <= before[0] <= previous[1]
                    and start <= after[0] <= end):
                raise ValueError("Missing or mistimed node")
            if any(a < 0 or a > b for a, b in zip(before[1:], after[1:])):
                raise ValueError("Counter reset")
            # Deltas before reduction. This build's running time matches PDH
            # 100 ns units. An impossible fraction invalidates only this metric.
            fraction = (after[1] - before[1]) * hz / (after[0] - before[0]) / 10_000_000
            peak = max(peak, fraction)
            for i in range(4):
                totals[i] += after[2 + i] - before[2 + i]
        values.append([peak if peak <= 1 else None, *totals])
    return list(zip(*values))


def matches(pair, amounts):
    if None in amounts:
        return False
    return all((a > 0) == (kind != "idle") for kind, a in zip(pair, amounts, strict=True))


def winner(pair, amounts):
    if None in amounts or not any(kind in ("render", "compute", "copy", "saturate") for kind in pair):
        return False
    for i, kind in enumerate(pair):
        if kind in ("marker", "idle"):
            return amounts[1 - i] > amounts[i]
    return False


def replay(trial, source):
    hz, nodes = trial["hz"], trial["nodes"]
    if not (hz > 0 and 1 <= nodes <= 64 and len(trial["pids"]) == 2 and len(set(trial["pids"])) == 2
            and min(trial["pids"]) > 0 and trial["luid"] > 0 and trial["period"] in (100, 500)
            and 1 <= trial["pairs"] <= 20):
        raise ValueError("Invalid trial header")
    period = trial["period"] * hz / 1000
    previous = trial["baseline"][source]
    for i, (row, expected) in enumerate(zip(trial["rows"], commands(trial["pairs"]), strict=True)):
        if row["step"] != i or tuple(row["pair"]) != expected:
            raise ValueError("Unexpected worker schedule")
        current = row["samples"][source]
        amounts = measurements(previous, current, hz, nodes)
        gpu = []
        # A late worker delays the read. Check the requested period too.
        inside = .5 * period < current[1] - previous[1] < 1.5 * period
        for kind, stamp in zip(expected, row["stamps"], strict=True):
            begin, end, first, last, freq = stamp
            if (not 0 < begin <= end or (kind == "idle" and any(stamp[2:]))
                    or (kind != "idle" and (freq <= 0 or first < 0 or last < first))):
                raise ValueError("Invalid worker timestamp")
            inside &= previous[1] <= begin <= end < current[0] and end - previous[1] <= period
            gpu.append((last - first) * 1e6 / freq if freq else 0)
        if "idle" not in expected:
            kind = "competing" if "marker" in expected else "overlap"
        else:
            kind = expected[0] if expected[1] == "idle" else expected[1]
        if kind == "overlap":
            inside &= max(s[0] for s in row["stamps"]) < min(s[1] for s in row["stamps"])
        yield dict(kind=kind, pair=expected, inside=inside, gpu=gpu, amounts=amounts,
                   cost=(current[1] - current[0]) * 1e6 / hz,
                   exact=[inside and matches(expected, a) for a in amounts],
                   winners=[inside and winner(expected, a) for a in amounts])
        previous = current


def summarize(trial):
    print(f'{trial["period"]} ms, nodes={trial["nodes"]}, hardware scheduling={trial["hardware_scheduling"]}')
    for source in range(2):
        data = list(replay(trial, source))
        costs = sorted(r["cost"] for r in data)
        print(f'node{source+1} median/p95 us {statistics.median(costs):.1f}/{costs[int(.95*len(costs))]:.1f}')
        print("mode total outside exact_running submitted completed dma_submitted dma_completed"
              " winner_running winner_submitted")
        for kind in dict.fromkeys(r["kind"] for r in data):
            rows = [r for r in data if r["kind"] == kind]
            print(kind, len(rows), sum(not r["inside"] for r in rows),
                  *(sum(r["exact"][i] for r in rows) for i in range(5)),
                  *(sum(r["winners"][i] for r in rows) for i in range(2)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path)
    parser.add_argument("--base", type=Path, default=Path("build/windows-msvc-headless/Release"))
    parser.add_argument("--period", type=int, choices=(100, 500), default=100)
    parser.add_argument("--pairs", type=int, choices=range(1, 21), default=10)
    parser.add_argument("--replay", action="store_true")
    args = parser.parse_args()
    if args.replay:
        with gzip.open(args.file, "rt", encoding="utf-8") as file:
            for line in file:
                summarize(json.loads(line))
    else:
        with gzip.open(args.file, "xt", encoding="utf-8") as file:
            trial = capture(args.base, args.period, args.pairs)
            print(json.dumps(trial, separators=(",", ":")), file=file)
        summarize(trial)
