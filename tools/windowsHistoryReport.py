"""Summarize a windowsHistory.py log without treating a repeated sample as fresh."""
import argparse
import csv
import gzip
import json
from math import ceil, isfinite
from pathlib import Path


def quantiles(data):
    values = sorted(data)
    if not values:
        return "-"
    return "/".join(f"{values[ceil(p * len(values)) - 1]:.3f}" for p in (.5, .95, .99))


def rows(path):
    opener = gzip.open if path.suffix == ".gz" else open
    with opener(path, "rt", newline="") as stream:
        for line in csv.DictReader(stream):
            # Keep the absolute D3D timestamps intact until their subtraction.
            for name, value in line.items():
                if name == "busy_batch":
                    line[name] = json.loads(value)
                elif name != "action":
                    line[name] = int(value) if value.lstrip("-").isdigit() else float(value)
            yield line


def gpuWindows(records, stream):
    """Expand buffered windows at their first delivery, retaining the clock of the reader."""
    latest = (-1, -1)
    for row in records:
        observed = row[stream + "_begin"], row[stream + "_end"]
        if stream != "busy" or "busy_batch" not in row:
            yield observed[0], observed[1], row
            continue
        for begin, end, percent in row["busy_batch"]:
            if begin < 0 or begin < latest[1] or end <= begin or not 0 <= percent <= 100:
                raise ValueError(f"Bad busy window {begin}, {end}, {percent}")
            latest = begin, end
            yield begin, end, row
        if observed != latest:
            if observed == (-1, -1) and not row["busy_batch"]:
                latest = observed
            else:
                raise ValueError(f"Latest busy window {observed} differs from batch tail {latest}")


def gpuCoverage(records, stream, first, last):
    """Intersect the actual GPU windows with the requested 100 ms grid.

    Older logs contain only the latest window at each publication. A repeated row
    supplies no new evidence. Report duration and delivery separately from
    native resolution and the completeness of the contributor list.
    """
    if last <= first or (last - first) % 100:
        raise ValueError("Expected whole 100 ms intervals")
    count = (last - first) // 100
    covered = [0] * count
    ready = [0] * count
    coarse = [False] * count
    omitted = [False] * count
    previous = None
    windows = ahead = 0
    for begin, end, row in gpuWindows(records, stream):
        if end <= first or begin >= last or not row.get(stream + "_ok", True):
            continue
        if previous == (begin, end):
            continue
        if begin < 0 or end <= begin or (previous and begin < previous[1]):
            raise ValueError(f"Invalid or overlapping {stream} windows {previous}, {(begin, end)}")
        previous = (begin, end)
        windows += 1
        ahead += end > row["ready"]
        left, right = max(first, begin) - first, min(last, end) - first
        for i in range(left // 100, (right + 99) // 100):
            covered[i] += min(right, (i + 1) * 100) - max(left, i * 100)
            ready[i] = max(ready[i], row["ready"])
            coarse[i] |= end - begin > 100
            omitted[i] |= bool(row.get(stream + "_omitted", 0))
    delay = [ready[i] - (first + (i + 1) * 100) for i in range(count) if covered[i] == 100]
    late = sum(d >= 100 for d in delay)
    return dict(scheduled=count, windows=windows, timely=len(delay) - late, late=late,
                partial=sum(0 < ms < 100 for ms in covered), empty=covered.count(0),
                covered_ms=sum(covered), wider_than_100ms=sum(coarse), omissions=sum(omitted),
                end_ahead_of_reader=ahead, delivery_ms=quantiles(delay))


def controlWindows(hardware, first, last):
    """Exclude missed commands and any later window touched by their outstanding work."""
    valid = set()
    sent = bracketed = skipped = 0
    outstanding = 0
    for due in range(first + 100, last + 1, 100):
        event, prior = hardware.get(due), hardware.get(due - 100)
        if not event:
            continue
        if event["action"] == "skipped":
            skipped += 1
            continue
        sent += 1
        ranges = [(event[a], event[b]) for a, b in
                  (("cpu_start", "cpu_end"), ("net_start", "net_finish"), ("gpu_start", "gpu_finish"))]
        if prior and all(prior["qpc"] < a < b < event["qpc"] for a, b in ranges):
            bracketed += 1
            if outstanding < prior["qpc"]:
                valid.add(due)
        outstanding = max(outstanding, *(end for _, end in ranges))
    return valid, sent, bracketed, skipped


def report(path, period, seconds):
    first = 10000
    last = first + seconds * 1000
    schedule = range(first + period, last + 1, period)
    hardware = {}
    process = {}
    delayed = {}
    previous = None
    for row in rows(path):
        due = int(row["hardware_due"])
        at = int(row["process_due"])
        if due in hardware or due % 100 or at % period:
            raise ValueError(f"Bad deadline {due}/{at}")
        hardware[due] = row
        if at not in process:
            process[at] = row
            if previous is not None:
                delayed[previous] = row
            previous = at
    if not hardware or min(hardware) > first or max(hardware) < last + period:
        raise ValueError("Incomplete recording")

    def coverage(name, deadlines, series, cadence, observed, valid, partial):
        samples = [(due, series[due]) for due in deadlines if due in series and valid(due, series[due])]
        late = sum(row["ready"] >= due + cadence for due, row in samples)
        partial_count = sum(bool(partial(r)) for _, r in samples)
        print(f"{name:10s} scheduled={len(deadlines)} fresh={len(samples) - late} late={late} "
              f"missed={len(deadlines) - len(samples)} partial={partial_count} "
              f"offset_ms={quantiles(r[observed] - d for d, r in samples)} "
              f"queryable_ms={quantiles(r['ready'] - d for d, r in samples)}")

    hw = range(first + 100, last + 1, 100)
    for bit, name in enumerate(("cpu", "ram", "disk", "network", "vram")):
        coverage("hw_" + name, hw, hardware, 100, "hw_end",
                 lambda d, r: int(r["hw_mask"]) & (1 << bit) and r["hw_begin"] < r["hw_end"],
                 lambda r: False)
    cycles = "cyclesA" in next(iter(hardware.values()))
    if cycles:
        coverage("cycles", schedule, process, period, "end",
                 lambda d,r: r["end"] > r["begin"] and min(r["cyclesA"], r["cyclesB"]) >= 0,
                 lambda r: r["cycles_partialA"] or r.get("no_cycles"))
    for name in ("cpu", "ram", "disk"):
        coverage(name, schedule, process, period, "end",
                 lambda d, r: r["end"] > r["begin"] and all(
                     isfinite(r[k + job]) and r[k + job] >= 0
                     for k in (["read", "write"] if name == "disk" else [name]) for job in "AB"),
                 lambda r: r["missed"] or r.get("omitted") or (name == "cpu" and r.get("no_cpu")) or
                 (name == "ram" and r["no_memory"]) or (name == "disk" and r["no_disk"]))
    coverage("network", schedule, process, period, "net_end",
             lambda d, r: r["net_end"] >= r["end"] and r["net_begin"] < r["net_end"] and r["measured"],
             lambda r: r["denied"] + r["missing"] + r.get("net_exited", 0) + r.get("net_omitted", 0))
    coverage("vram", schedule, delayed, period, "vram_time",
             lambda d, r: r["vram_ok"] and process[d]["end"] <= r["vram_time"] <= r["end"]
             and r["vramA"] >= 0 and r["vramB"] >= 0, lambda r: r["vram_omitted"])
    coverage("engine", range(first + 1000, last + 1, 1000), delayed, 1000, "engine_end",
             lambda d, r: r["engine_ok"] and process[d]["end"] <= r["engine_end"] <= r["end"],
             lambda r: r["engine_omitted"])
    busy = {(a, b) for a, b, _ in gpuWindows(hardware.values(), "busy") if first < b <= last}
    print(f"busy windows={len(busy)} duration_ms={quantiles(b-a for a, b in busy)} "
          f"covered_ms={sum(b-max(first, a) for a,b in busy):.0f}")
    for stream in ("busy", "engine"):
        result = gpuCoverage(hardware.values(), stream, first, last)
        print(f"{stream} 100ms grid", *(f"{key}={value}" for key, value in result.items()))
    print("network denied per observation", quantiles(r["denied"] for d, r in process.items() if d in schedule))

    if "net_exited" in next(iter(hardware.values())):
        print("network post-exit observations", sum(r["net_exited"] for d, r in process.items() if d in schedule))

    # Process memory is held from the left endpoint. VRAM is joined on the
    # next scan. Both describe the state established by the last burst.
    hits = dict.fromkeys(("cpu", "ram", "disk", "network", "vram"), 0)
    leaders = dict.fromkeys(("cpu", "ram", "disk", "network"), 0)
    whole_process = "time_referenceA" in next(iter(hardware.values()))
    selections = dict.fromkeys(("cpu", "ram", "disk", "network"), 0)
    pairs = exact_times = time_ties = active_times = 0
    job_ties = job_losses = peer_ties = peer_losses = unexplained = false_leads = 0
    if cycles:
        hits["cycles"] = leaders["cycles"] = 0
        exact = checked = job_winners = latest_job_wins = resolved_ties = cycle_ties = 0
    error = {key: [] for key in hits}
    latency = {key: [] for key in hits}
    isolated, burst_count, brackets, skipped = controlWindows(hardware, first, last)
    compared = cpu_ties = measured_ties = wrong = 0
    for due in schedule:
        group = [hardware[d] for d in range(due - period + 100, due + 1, 100) if d in isolated]
        if len(group) != period // 100 or due not in process or due not in delayed:
            continue
        if any(e["job"] != ((e["hardware_due"] - first) // 100 - 1) % 2 for e in group):
            continue
        compared += 1
        row, later = process[due], delayed[due]
        last_burst = group[-1]
        job = "AB"[int(last_burst["job"])]
        other = "B" if job == "A" else "A"
        for name, bit in (("cpu",1),("ram",2),("disk",4),("network",8)):
            leaders[name] += bool(int((later if name == "ram" else row)["leaders" + job]) & bit)
            if whole_process:
                if name != "cpu":
                    selections[name] += bool((later if name == "ram" else row)["selected" + job] & bit)
        if whole_process:
            # Older logs could rank equal tick counts differently after adding per-worker rates.
            for k, peer in ((job, other), (other, job)):
                false_leads += bool(row["selected" + k] & 1) and row["job_ticks" + k] <= row["job_ticks" + peer]
            selected = (bool(row["selected" + job] & 1) and row["job_ticks" + job] > row["job_ticks" + other]
                        and row["cpu" + job] > row["peer_ticks" + job])
            selections["cpu"] += selected
        if whole_process and not selected:
            # Classify the job comparison first, then the member within a winning job.
            if row["job_ticks" + job] == row["job_ticks" + other]:
                job_ties += 1
            elif row["job_ticks" + job] < row["job_ticks" + other]:
                job_losses += 1
            elif row["cpu" + job] == row["peer_ticks" + job]:
                peer_ties += 1
            elif row["cpu" + job] < row["peer_ticks" + job]:
                peer_losses += 1
            else:
                unexplained += 1
        if whole_process and due - period in process:
            previous_scan = process[due - period]
            if all(row["time_reference" + k] >= previous_scan["time_reference" + k] >= 0 for k in "AB"):
                times = {k: row["time_reference" + k] - previous_scan["time_reference" + k] for k in "AB"}
                pairs += 1
                exact_times += all(row["cpu" + k] == times[k] for k in "AB")
                time_ties += times[job] == times[other]
                active_times += times[job] > times[other]
        cpu = {suffix: sum(e["cpu_ticks"] for e in group if e["job"] == i) for i,suffix in enumerate("AB")}
        cpu_job = max(cpu, key=cpu.get)
        if cpu["A"] == cpu["B"]:
            cpu_ties += 1
        elif row["cpuA"] == row["cpuB"]:
            measured_ties += 1
        elif row["cpu" + cpu_job] > row["cpu" + ("B" if cpu_job == "A" else "A")]:
            hits["cpu"] += 1
        else:
            wrong += 1
        error["cpu"].append(sum(abs(row["cpu" + k] - cpu[k]) for k in "AB") / 10000)
        if cycles and due - period in process:
            prior = process[due - period]
            valid = all(row["cycles" + k] >= 0 and row["reference" + k] >= prior["reference" + k] >= 0
                        for k in "AB")
            if valid:
                reference = {k: row["reference" + k] - prior["reference" + k] for k in "AB"}
                difference = sum(abs(row["cycles" + k] - reference[k]) for k in "AB")
                checked += 1
                exact += difference == 0
                error["cycles"].append(difference)
                best = max(reference, key=reference.get)
                second = "B" if best == "A" else "A"
                if reference[best] == reference[second]:
                    cycle_ties += 1
                else:
                    # At 500 ms use the aggregate independent counter winner across five pulses.
                    correct = row["cycles" + best] > row["cycles" + second]
                    hits["cycles"] += correct
                    leaders["cycles"] += bool(row["leaders" + best] & 16)
                    selected = (row["job_cycles" + best] > row["job_cycles" + second] and
                                bool(row["leaders" + best] & 32))
                    job_winners += selected
                    latest_job_wins += selected and best == job
                    resolved_ties += selected and (cpu["A"] == cpu["B"] or row["cpuA"] == row["cpuB"])
                latency["cycles"].extend((row["qpc"] - e["cpu_end"]) * 1000 / e["qpc_hz"] for e in group)
        for name, target in (("ram",48),("vram",64)):
            delta = (later[name + job] - later[name + other]) / (1024*1024)
            hits[name] += delta > 0
            error[name].append(abs(delta - target))
        for name, fields, sizes in (("disk",("read","write"),256*1024), ("network",("received","sent"),131072)):
            differences = []
            for i, suffix in enumerate("AB"):
                for action, field in zip(("read","write"),fields):
                    expected = sum(e["job"] == i and e["action"] == action for e in group) * sizes
                    differences.append(abs(row[field+suffix]-expected))
            hits[name] += not any(differences)
            error[name].append(sum(differences))
        for name,key in (("cpu","cpu_end"),("disk","cpu_end"),("network","net_finish"),
                         ("ram","cpu_end"),("vram","gpu_finish")):
            source = later if name in ("ram","vram") else row
            latency[name].extend((source["qpc"]-e[key])*1000/e["qpc_hz"] for e in group
                                 if name not in ("ram","vram") or e is last_burst)
    print(f"bursts={burst_count} bracketed_by_publications={brackets} scheduled={len(hw)} "
          f"skipped={skipped} isolated={len(isolated)}")
    print(f"controlled process intervals={compared}/{len(schedule)} "
          f"excluded={len(schedule) - compared} (missing, mistimed or overlapping worker logs)")
    print(f"CPU worker-clock ties={cpu_ties} recorder ties={measured_ties} reversed={wrong}")
    if whole_process:
        print(f"whole_process_time pairs={pairs} exact={exact_times} ties={time_ties} latest_active={active_times}")
        print(f"controlled selections out of {compared}", selections)
        print(f"CPU selection misses job_ties={job_ties} job_losses={job_losses} "
              f"peer_ties={peer_ties} peer_losses={peer_losses} unexplained={unexplained} "
              f"false_job_leads_either_side={false_leads}")
    if cycles:
        print(f"cycle reference pairs={checked} ties={cycle_ties} exact={exact} "
              f"controlled_job_and_worker_hover_point_range={job_winners}/{compared} "
              f"latest_active_job={latest_job_wins} unique_on_cpu_ties={resolved_ties}")
    for key in hits:
        finite = [v for v in error[key] if isfinite(v)]
        print(f"{key:10s} correct={hits[key]}/{compared} global_job_and_worker={leaders.get(key,'-')} "
              f"error={quantiles(finite)} completion_to_publication_ms={quantiles(latency[key])}")
    print("d3d_duration_us", quantiles((r["gpu_b"]-r["gpu_a"])*1e6/r["gpu_hz"]
                                       for d, r in hardware.items() if first < d <= last and r["gpu_hz"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("period", type=int, choices=(100, 500))
    parser.add_argument("--seconds", type=int, default=300)
    args = parser.parse_args()
    report(args.log, args.period, args.seconds)
