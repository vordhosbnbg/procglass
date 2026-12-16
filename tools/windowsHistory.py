"""Drive two Windows jobs through independent 100 ms bursts and log every publication."""
import argparse
from contextlib import ExitStack
import csv
import ctypes
import os
from pathlib import Path
import subprocess
import sys

# Embedded Python on the Windows build host omits the script directory.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsNetwork import counter, read, send

columns = ("hardware_due process_due ready qpc hw_begin hw_end hw_mask begin end missed no_memory no_disk "
           "net_begin net_end measured denied missing net_exited net_omitted vram_time vram_ok vram_omitted engine_begin engine_end "
           "engine_ok engine_omitted busy_begin busy_end no_cpu no_cycles omitted").split()
for suffix in "AB":
    columns += [name + suffix for name in
                ("cpu ram read write received sent vram engine leaders cycles reference job_cycles cycles_partial "
                 "time_reference selected job_ticks peer_ticks").split()]
columns.append("busy_batch")
events = ("job action cpu_start cpu_end cpu_ticks net_start net_finish payload gpu_start gpu_finish gpu_a gpu_b "
          "gpu_hz").split()


def launch(stack, args, **kwargs):
    return stack.enter_context(subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                                 text=True, **kwargs))


def job(exe):
    with ExitStack() as stack:
        pulse = launch(stack, [exe, "--pulse"])
        gpu = launch(stack, [exe, "--gpu"])
        network = launch(stack, [sys.executable, Path(__file__).with_name("windowsNetwork.py"), "--job", "tcp", "4"])
        worker, = read(pulse)
        render, high, low = read(gpu)
        _, hub, *_ = read(network)
        print(os.getpid(), worker, hub, render, high, low, flush=True)
        for line in sys.stdin:
            action = line.strip()
            idle = action == "idle"
            send(pulse, action)
            send(gpu, "idle" if idle else "allocate")
            if not idle:
                send(network, "send" if action.startswith("write") else "receive")
            traffic = [0, 0, 0] if idle else read(network)
            print(*read(pulse), *traffic, *read(gpu), flush=True)


def controllers(exe, workers):
    # A shell boundary makes each Python controller a separate job in the recorder.
    env = dict(os.environ, PG_INTERPRETER=sys.executable, PG_FIXTURE=str(Path(__file__).resolve()),
               PG_PROBE=str(exe.resolve()))
    command = 'cmd.exe /d /s /c ""%PG_INTERPRETER%" "%PG_FIXTURE%" --job "%PG_PROBE%""'
    jobs = [launch(workers, command, executable=os.environ["ComSpec"], env=env) for _ in range(2)]
    roles = [read(child) for child in jobs]
    if roles[0][4:] != roles[1][4:]:
        raise RuntimeError("Workers on different adapters")
    pids = [str(pid) for role in roles for pid in role[:4]]
    return jobs, roles, pids


def desktopCompletion(publication, active, idle):
    # Both jobs change their working sets and GPU allocations. The idle
    # job's cleanup must also precede the next publication.
    if len(active) != len(events) - 2 or len(idle) != len(active):
        raise RuntimeError("Bad worker timestamps")
    windows = [(active, i) for i in (0, 3, 6)] + [(idle, i) for i in (0, 6)]
    if not all(publication <= data[i] <= data[i + 1] for data, i in windows):
        raise RuntimeError("Bad worker timestamps")
    return max(data[i + 1] for data, i in windows)


def trayIntervals(windows, completed, period, quick, hz):
    """Check all command deadlines, including the final observation before worker shutdown."""
    start, stop = (2000, 10000) if quick else (10000, 310000)
    if len(windows) != len(completed) + 1 or len(completed) * period != stop - start:
        raise RuntimeError("Missing tray intervals")
    hidden = 0
    for i, (scan, network, published, due, ready, tray) in enumerate(windows):
        if due != start + i * period or not due <= min(scan, network) <= max(scan, network) <= ready:
            raise RuntimeError(f"Bad tray publication {i}")
        if tray not in (0, 1) or (hidden and not tray):
            raise RuntimeError("Unexpected tray visibility")
        if i == len(completed):
            break
        hidden += tray
        begin, finish = completed[i]
        # ready was read after the QPC stamp. Allow for whole-ms truncation
        # and require both jobs to finish before the following scan.
        if (begin != published or finish < begin or
                (finish - begin) * 1000 >= (min(windows[i + 1][:2]) - ready - 1) * hz):
            raise RuntimeError(f"Tray command {i} crossed the next observation")
    if hidden == 0 or hidden == len(completed):
        raise RuntimeError("Missing visible or hidden commands")
    return hidden


def desktop_trial(exe, period, output, desktop, quick, pulse_ms, continuous):
    """Send one pulse per process publication, optionally continuing in the tray."""
    mode = ("smoke" if quick else "reopen") + ("-fast" if period == 100 else "")
    hz = ctypes.c_longlong()
    if not ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(hz)):
        raise ctypes.WinError()
    with output.open("x", newline="") as log, ExitStack() as capture:
        writer = csv.writer(log, lineterminator="\n")
        extra = ["due", "ready", "hidden"] if continuous else []
        writer.writerow(["trigger", "scan", "network", "qpc", "qpc_hz", "pulse_ms", "root", "pulse", "hub", "gpu", *events,
                         "idle_cpu_start", "idle_cpu_end", "idle_gpu_start", "idle_gpu_finish", *extra])
        with ExitStack() as workers:
            jobs, roles, pids = controllers(exe, workers)
            flag = "--tray-bursts" if continuous else "--inspect"
            app = launch(capture, [desktop.resolve(), flag, mode, *pids])
            windows = []
            triggers = 0
            completed = []
            while True:
                row = app.stdout.readline().split()
                if row == ["exit"]:
                    break
                if continuous and len(row) == 8 and int(row[1]) == triggers:
                    windows.append(tuple(map(int, row[2:])))
                    if row[0] == "exit":
                        print("terminal", *row[1:], flush=True)
                        break
                if len(row) != 5 + len(extra) or row[0] != "burst" or int(row[1]) != triggers:
                    raise RuntimeError(f"Bad desktop publication {row}")
                active = triggers % 2
                action = "write" if triggers % 4 < 2 else "read"
                send(jobs[1-active], "idle")
                send(jobs[active], f"{action}-{pulse_ms}")
                result = read(jobs[active])
                idle = read(jobs[1-active])
                published = int(row[4])
                completed.append((published, desktopCompletion(published, result, idle)))
                writer.writerow([*row[1:5], hz.value, pulse_ms, *roles[active][:4], active, action, *result,
                                 idle[0], idle[1], idle[6], idle[7], *row[5:]])
                log.flush()
                triggers += 1
        if any(child.returncode for child in jobs):
            raise RuntimeError("A controller failed")
        bracketed = sum(a[1] <= b[0] for a, b in zip(completed, completed[1:]))
        print(f"period={period} exited after {triggers} bursts, bracketed={bracketed}/{triggers-1}", flush=True)
        for line in app.stdout:
            print(line.strip(), flush=True)
        status = app.wait(timeout=10)
        if continuous:
            hidden = trayIntervals(windows, completed, period, quick, hz.value)
            print(f"commands={triggers} visible={triggers - hidden} hidden={hidden}", flush=True)
        if bracketed != triggers - 1:
            raise RuntimeError("Desktop worker overlapped a later publication")
        if status:
            raise RuntimeError("Reopened selection failed")


def canStartPulse(hz, published, due, ready, now):
    # The active CPU worker needs at least 32 ms before the next 100 ms deadline.
    return (now - published) * 1000 < (100 - 32 - (ready - due)) * hz


def trial(exe, period, seconds, output):
    hz = ctypes.c_longlong()
    if not ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(hz)):
        raise ctypes.WinError()
    with output.open("x", newline="") as log, ExitStack() as capture:
        writer = csv.writer(log, lineterminator="\n")
        writer.writerow([*columns, "qpc_hz", *events])
        with ExitStack() as workers:
            jobs, roles, pids = controllers(exe, workers)
            sampler = launch(capture, [exe, "--record", str(period), str(seconds), *pids])
            event = [-1, "warmup"] + [0] * (len(events) - 2)
            while True:
                row = sampler.stdout.readline().split()
                if len(row) != len(columns):
                    raise RuntimeError(f"Bad sample {row}")
                writer.writerow([*row, hz.value, *event])
                log.flush()
                index = (int(row[0]) - 10000) // 100
                if index >= 10 * seconds + 15:  # 1.5 s drain matches the native reader
                    break
                if index >= 10 * seconds:
                    event = [-1, "drain"] + [0] * (len(events) - 2)
                    continue
                # A slow worker can leave several old publications in the pipe.
                # Preserve these deadlines without replaying bursts back to back.
                due, _, ready, published = map(int, row[:4])
                if not canStartPulse(hz.value, published, due, ready, counter()):
                    event = [-1, "skipped"] + [0] * (len(events) - 2)
                    continue
                active = index % 2
                action = "write" if index % 4 < 2 else "read"
                send(jobs[1 - active], "idle")
                send(jobs[active], action)
                event = [active, action, *read(jobs[active])]
                read(jobs[1 - active])
        if any(child.returncode for child in jobs):
            raise RuntimeError("A controller failed")
        send(sampler, "verify")
        (matched, frames, first, last, vram, engine, lost_vram, lost_engine,
         snapshots, values, peak, span) = read(sampler)
        if sampler.wait(timeout=10):
            raise RuntimeError("Post-exit validation failed")
        print(f"period={period} frames={frames} retained_ms={last-first} rechecked={matched} "
              f"vram={vram} engine={engine} expired_vram={lost_vram} expired_engine={lost_engine} "
              f"vram_snapshots={snapshots} values={values} peak={peak} vram_span_ms={span} "
              f"adapter={roles[0][4:]} log={output}", flush=True)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--job":
        job(sys.argv[2])
    else:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("exe", type=Path)
        parser.add_argument("period", type=int, choices=(100, 500))
        parser.add_argument("output", type=Path)
        parser.add_argument("--seconds", type=int, default=300)
        parser.add_argument("--desktop", type=Path, help="scrub probe executable for the tray reopen test")
        parser.add_argument("--quick", action="store_true", help="use the 15-second desktop fixture")
        parser.add_argument("--tray-bursts", action="store_true", help="keep sending bursts while hidden")
        parser.add_argument("--pulse-ms", type=int, choices=(32, 64), default=32, help="desktop pulse duration")
        args = parser.parse_args()
        if not 1 <= args.seconds <= 300:
            parser.error("--seconds must be between 1 and 300")
        if args.desktop:
            if args.seconds != 300:
                parser.error("--desktop uses a fixed duration")
            desktop_trial(args.exe.resolve(), args.period, args.output, args.desktop, args.quick,
                          args.pulse_ms, args.tray_bursts)
        else:
            if args.quick or args.pulse_ms != 32 or args.tray_bursts:
                parser.error("--quick, --pulse-ms and --tray-bursts require --desktop")
            trial(args.exe.resolve(), args.period, args.seconds, args.output)
