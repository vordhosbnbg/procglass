"""Measure a Linux process across an idle interval or an external build command."""

import argparse
import ctypes
from dataclasses import dataclass
import json
from pathlib import Path
import subprocess
import time


@dataclass
class Reading:
    cpuNs: int
    rssKiB: int
    voluntary: dict[int, int]


def readProcess(pid):
    # The POSIX process CPU clock includes exited threads and avoids rounding to clock ticks.
    clock = ctypes.c_int()
    error = ctypes.CDLL(None).clock_getcpuclockid(pid, ctypes.byref(clock))
    if error:
        raise OSError(error, "clock_getcpuclockid")
    root = Path("/proc", str(pid))
    switches = {}
    for task in (root / "task").iterdir():
        try:
            status = (task / "status").read_text()
        except (FileNotFoundError, ProcessLookupError):
            continue
        switches[int(task.name)] = statusValue(status, "voluntary_ctxt_switches")
    rss = statusValue((root / "status").read_text(), "VmRSS")
    return Reading(time.clock_gettime_ns(clock.value), rss, switches)


def statusValue(text, key):
    for line in text.splitlines():
        field, _, value = line.partition(":")
        if field == key:
            return int(value.split()[0])
    raise ValueError(f"Missing status field {key}")


def measure(pid, run):
    before = readProcess(pid) if pid else None
    start = time.monotonic_ns()
    run()
    duration = (time.monotonic_ns() - start) / 1e9
    result = {"seconds": duration}
    if before:
        after = readProcess(pid)
        result.update(
            cpuMs=(after.cpuNs - before.cpuNs) / 1e6,
            rssKiB=after.rssKiB,
            voluntarySwitches=sum(count - before.voluntary.get(tid, 0)
                                  for tid, count in after.voluntary.items()),
            exitedThreads=len(before.voluntary.keys() - after.voluntary.keys()),
        )
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", type=int, help="omit for the absent baseline")
    parser.add_argument("--seconds", type=float)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if bool(command) == (args.seconds is not None) or (args.seconds is not None and args.seconds <= 0):
        parser.error("supply a positive --seconds value or a command after --")
    def run():
        if command:
            subprocess.run(command, check=True)
        else:
            time.sleep(args.seconds)

    print(json.dumps(measure(args.pid, run)))
