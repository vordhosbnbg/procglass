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
from windowsNetwork import read, send

columns = ("hardware_due process_due ready qpc hw_begin hw_end hw_mask begin end missed no_memory no_disk "
           "net_begin net_end measured denied missing vram_time vram_ok vram_omitted engine_begin engine_end "
           "engine_ok engine_omitted busy_begin busy_end").split()
for suffix in "AB":
    columns += [name + suffix for name in "cpu ram read write received sent vram engine leaders".split()]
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
                send(network, "send" if action == "write" else "receive")
            traffic = [0, 0, 0] if idle else read(network)
            print(*read(pulse), *traffic, *read(gpu), flush=True)


def trial(exe, period, seconds, output):
    # A shell boundary makes each Python controller a separate job in the recorder.
    env = dict(os.environ, PG_INTERPRETER=sys.executable, PG_FIXTURE=str(Path(__file__).resolve()),
               PG_PROBE=str(exe.resolve()))
    command = 'cmd.exe /d /s /c ""%PG_INTERPRETER%" "%PG_FIXTURE%" --job "%PG_PROBE%""'
    hz = ctypes.c_longlong()
    if not ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(hz)):
        raise ctypes.WinError()
    with output.open("x", newline="") as log, ExitStack() as capture:
        writer = csv.writer(log, lineterminator="\n")
        writer.writerow([*columns, "qpc_hz", *events])
        with ExitStack() as workers:
            jobs = [launch(workers, command, executable=os.environ["ComSpec"], env=env) for _ in range(2)]
            roles = [read(child) for child in jobs]
            if roles[0][4:] != roles[1][4:]:
                raise RuntimeError("Workers on different adapters")
            pids = [str(pid) for role in roles for pid in role[:4]]
            sampler = launch(capture, [exe, "--record", str(period), str(seconds), *pids])
            event = [-1, "warmup"] + [0] * (len(events) - 2)
            while True:
                row = sampler.stdout.readline().split()
                if len(row) != len(columns):
                    raise RuntimeError(f"Bad sample {row}")
                writer.writerow([*row, hz.value, *event])
                log.flush()
                index = (int(row[0]) - 10000) // 100
                if index >= 10 * seconds + period // 100:
                    break
                if index >= 10 * seconds:
                    event = [-1, "drain"] + [0] * (len(events) - 2)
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
        args = parser.parse_args()
        if not 1 <= args.seconds <= 300:
            parser.error("--seconds must be between 1 and 300")
        trial(args.exe.resolve(), args.period, args.seconds, args.output)
