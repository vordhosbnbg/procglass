"""Run the optional SDL cursor probe with a pointer over its Wayland window."""

import argparse
import os
from pathlib import Path
import re
import subprocess


def checkCursor(executable):
    env = dict(os.environ, WAYLAND_DEBUG="client")
    result = subprocess.run([executable], env=env, stderr=subprocess.PIPE, text=True, timeout=20)
    log = result.stderr
    if result.returncode or "still attached" in log or "ERROR: wayland:" in log:
        errors = "\n".join(line for line in log.splitlines() if not line.startswith("["))
        raise RuntimeError(f"Cursor probe exited with {result.returncode}\n{errors[-2000:]}")

    for index in range(2):
        begin = f"animation {index} begin\n"
        end = f"animation {index} end\n"
        interval = log.partition(begin)[2].partition(end)
        if not interval[1]:
            raise RuntimeError("Missing animated cursor interval")
        # No app presents or event pumping during this interval. Both buffers
        # must be attached by the cursor worker, even after hide and reopen.
        buffers = re.findall(r"wl_surface[#@]\d+\.attach\(wl_buffer[#@](\d+)", interval[0])
        if len(set(buffers)) != 2:
            raise RuntimeError(f"Animation {index} did not cycle through two buffers")
    print("System, static and animated cursors, worker reuse, hide/reopen and shutdown passed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    checkCursor(parser.parse_args().executable.resolve())
