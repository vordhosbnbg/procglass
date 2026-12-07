"""Summarize PROCGLASS_TRACE_FRAMES paint attempts in an optional monotonic time range."""

import argparse
from collections import defaultdict
from pathlib import Path
from statistics import median


def summarize(path, start, end):
    groups = defaultdict(list)
    with path.open() as trace:
        for line in trace:
            if line.startswith("procglass work "):
                values = dict((k, int(v)) for k, v in
                              (field.split("=") for field in line.split()[2:]))
                if start <= values["us"] < end:
                    groups[values["causes"]].append(values)
    names = ("sample", "workload", "animation", "pointer", "input", "window")
    print("cause                     attempts  scans  series  vertices  layouts  upload B   allocs  submits  queued")
    for mask, attempts in sorted(groups.items()):
        cause = "+".join(name for bit, name in enumerate(names) if mask & (1 << bit))
        medians = (median(a[key] for a in attempts)
                   for key in ("plot_scans", "tessellations", "chart_vertices", "layouts", "geometry_bytes"))
        totals = (sum(a[key] for a in attempts) for key in ("imgui_allocs", "submissions", "presents_queued"))
        print(f"{cause:<25} {len(attempts):>8}", end="")
        print(" {:6g} {:7g} {:9g} {:7g} {:9g} {:8d} {:8d} {:7d}".format(*medians, *totals))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--since-us", type=int, default=0)
    parser.add_argument("--until-us", type=int, default=float("inf"))
    args = parser.parse_args()
    summarize(args.trace, args.since_us, args.until_us)
