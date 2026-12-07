"""Summarize PROCGLASS_TRACE_FRAMES paint attempts in an optional monotonic time range."""

import argparse
from collections import Counter, defaultdict
from pathlib import Path
from statistics import median


def summarize(path, start, end):
    groups = defaultdict(list)
    presentations = []
    positions = {}
    discarded = 0
    with path.open() as trace:
        for line in trace:
            parts = line.split()
            if len(parts) < 3 or parts[0] != "procglass" or parts[1] not in ("work", "presented", "discarded"):
                continue
            values = dict((k, int(v)) for k, v in (field.split("=") for field in parts[2:]))
            if parts[1] == "work":
                if start <= values["us"] < end:
                    groups[values["causes"]].append(values)
                    if "left_ms" in values:
                        positions[values["us"]] = (values["left_ms"], values["right_ms"])
            elif start <= values["paint_us"] < end:
                if parts[1] == "presented":
                    presentations.append((values["presented_ns"], values.get("refresh_ns", 0), values["paint_us"]))
                else:
                    discarded += 1
    names = ("sample", "workload", "animation", "pointer", "input", "window")
    print("cause                     attempts  scans  series  vertices  layouts   ImGui B  history B   allocs  submits  queued")
    for mask, attempts in sorted(groups.items()):
        cause = "+".join(name for bit, name in enumerate(names) if mask & (1 << bit))
        medians = (median(a[key] for a in attempts)
                   for key in ("plot_scans", "tessellations", "chart_vertices", "layouts", "geometry_bytes"))
        history = (f"{median(a['history_bytes'] for a in attempts):g}"
                   if all("history_bytes" in a for a in attempts) else "—")
        totals = (sum(a[key] for a in attempts) for key in ("imgui_allocs", "submissions", "presents_queued"))
        print(f"{cause:<25} {len(attempts):>8}", end="")
        print(" {:6g} {:7g} {:9g} {:7g} {:9g} {:>10} {:8d} {:8d} {:7d}".format(*medians, history, *totals))

    if presentations or discarded:
        presentations.sort()
        intervals = [(b[0] - a[0]) / 1e6 for a, b in zip(presentations, presentations[1:])]
        print(f"Compositor feedback: {len(presentations)} presented, {discarded} discarded.")
        if intervals:
            print(f"Median presentation interval: {median(intervals):.3f} ms.")
            cycles = Counter(round((b[0] - a[0]) / b[1]) for a, b in zip(presentations, presentations[1:]) if b[1])
            if cycles:
                print("Refresh intervals between presentations:", ", ".join(f"{n} × {count}" for n, count in sorted(cycles.items())))
        observed = [positions[t] for _, _, t in presentations if t in positions]
        if observed:
            print(f"Distinct presented viewports: {len(set(observed))} across {len(observed)} matched frames.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--since-us", type=int, default=0)
    parser.add_argument("--until-us", type=int, default=float("inf"))
    args = parser.parse_args()
    summarize(args.trace, args.since_us, args.until_us)
