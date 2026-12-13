"""Check the native task iterator against procfs and a multithreaded process clock."""

import argparse
import hashlib
import os
from pathlib import Path
import socket
import statistics
import struct
import threading
import time


def snapshot(client, sequence, fields):
    request = struct.pack("=IHHQ", 0x50474331, 1, fields, sequence)
    client.sendall(request)
    data = client.recv(64 + 2048 * 56)
    start, end, _, _, count, omitted, _, status = struct.unpack_from("=4Q4I", data, 16)
    assert data[:16] == request and status == 0 and not omitted
    assert len(data) == 64 + count * 56
    rows = {pid: (birth, cpu, rss, group, mask)
            for birth, cpu, rss, _, _, group, pid, mask in struct.iter_unpack("=6Q2I", data[64:])}
    assert len(rows) == count and 0 not in rows
    return rows, (end - start) / 1e6


def processes():
    result = {}
    for path in Path("/proc").glob("[0-9]*/stat"):
        try:
            fields = path.read_text(errors="replace").rsplit(")", 1)[1].split()
            result[int(path.parent.name)] = int(fields[19]), int(fields[21]) * os.sysconf("SC_PAGE_SIZE")
        except OSError:
            continue  # Exited during the scan.
    return result


def compare(client):
    before = processes()
    rows, _ = snapshot(client, 1, 11)
    after = processes()
    stable = {pid for pid in before if before[pid] == after.get(pid)}
    assert stable <= rows.keys()
    resident = 0
    for pid in stable:
        birth, _, rss, _, mask = rows[pid]
        assert birth == before[pid][0]
        if mask & 2:
            assert rss == before[pid][1], (pid, rss, before[pid][1])
            resident += 1
    assert resident and rows[os.getpid()][4] == 11
    print(f"{len(stable)} stable lifetimes, {resident} matching RSS readings")


def exercise(client):
    stop = threading.Event()

    def work():
        block = bytes(256 * 1024)
        while not stop.is_set():
            hashlib.sha256(block).digest()

    threads = [threading.Thread(target=work) for _ in range(2)]
    for thread in threads:
        thread.start()
    try:
        for i in range(20):
            fields = (1, 3, 9, 11)[i % 4]
            rows, _ = snapshot(client, i + 2, fields)
            clock = time.process_time_ns()
            _, cpu, rss, group, mask = rows[os.getpid()]
            assert mask == fields and bool(rss) == bool(fields & 2) and bool(group) == bool(fields & 8)
            if not i:
                first, origin = cpu, clock
            time.sleep(.1)
        # sum_exec_runtime can lag the process clock until the next scheduler update.
        delta = (cpu - first) / 1e9
        expected = (clock - origin) / 1e9
        print(f"Two workers measured {delta:.3f} CPU s, process clock {expected:.3f} s")
        assert expected > 0 and abs(delta - expected) < max(.05, expected * .03)
    finally:
        stop.set()
        for thread in threads:
            thread.join()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--socket", default="/run/procglass-dev/collector.sock")
    parser.add_argument("--samples", type=int, default=0, help="Additional 100 ms scans per field set")
    args = parser.parse_args()
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as client:
        client.connect(args.socket)
        compare(client)
        exercise(client)
        if args.samples > 0:
            sequence = 22
            for fields in (1, 3, 11):
                readings = []
                for i in range(args.samples):
                    started = time.monotonic()
                    _, elapsed = snapshot(client, sequence, fields)
                    sequence += 1
                    readings.append(elapsed)
                    time.sleep(max(0, .1 - (time.monotonic() - started)))
                print(f"Fields {fields}, {args.samples} scans, median {statistics.median(readings):.3f} ms")


if __name__ == "__main__":
    main()
