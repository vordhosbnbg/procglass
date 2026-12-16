"""Verify live and post-exit network observations with timed Windows loopback jobs."""
from contextlib import ExitStack
import csv
import ctypes
import os
from pathlib import Path
import socket
import subprocess
import sys


block = bytes(range(256)) * 32
payload = block * 8


def counter():
    ticks = ctypes.c_longlong()
    if not ctypes.windll.kernel32.QueryPerformanceCounter(ctypes.byref(ticks)):
        raise ctypes.WinError()
    return ticks.value


def read(child):
    line = child.stdout.readline()
    if not line:
        raise RuntimeError(f"Child {child.pid} stopped with code {child.wait(timeout=5)}")
    return list(map(int, line.split()))


def send(child, command):
    print(command, file=child.stdin, flush=True)


def endpoint(protocol, version, port):
    address = "127.0.0.1" if version == "4" else "::1"
    tcp = protocol == "tcp"
    with ExitStack() as stack:
        sock = stack.enter_context(socket.socket(socket.AF_INET if version == "4" else socket.AF_INET6,
                                                socket.SOCK_STREAM if tcp else socket.SOCK_DGRAM))
        sock.settimeout(4)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024 * 1024)
        if not port:
            sock.bind((address, 0))
            if tcp:
                sock.listen(2)
            print(sock.getsockname()[1], flush=True)
            if tcp:
                peers = [(stack.enter_context(sock.accept()[0]), None) for _ in range(2)]
                for conn, _ in peers:
                    conn.settimeout(4)
            else:
                peers = [(sock, sock.recvfrom(8)[1]) for _ in range(2)]
        else:
            sock.connect((address, port))
            if not tcp:
                sock.send(b"ready")
            peers = [(sock, None)]
        print(os.getpid(), flush=True)
        for line in sys.stdin:
            start = counter()
            if line.strip() == "send":
                for conn, remote in peers:
                    if tcp:
                        conn.sendall(payload)
                    else:
                        for _ in range(8):
                            size = conn.sendto(block, remote) if remote else conn.send(block)
                            if size != len(block):
                                raise RuntimeError("Short datagram")
            elif tcp:
                for conn, _ in peers:
                    received = bytearray()
                    while len(received) < len(payload):
                        data = conn.recv(len(payload) - len(received))
                        if not data:
                            raise EOFError("Short TCP transfer")
                        received.extend(data)
                    if received != payload:
                        raise RuntimeError("Incorrect stream contents")
            else:
                packets = {remote: 0 for _, remote in peers}
                for _ in range(8 * len(peers)):
                    data, sender = sock.recvfrom(len(block) + 1)
                    if data != block:
                        raise RuntimeError("Incorrect datagram")
                    packets[sender if not port else None] += 1
                if any(count != 8 for count in packets.values()):
                    raise RuntimeError("Incomplete datagram burst")
            print(start, counter(), len(peers) * len(payload), flush=True)


def job(protocol, version, exiting=False):
    with ExitStack() as stack:
        def launch(port):
            return stack.enter_context(subprocess.Popen(
                [sys.executable, __file__, "--endpoint", protocol, version, str(port)],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))

        hub = launch(0)
        port, = read(hub)
        workers = [hub, launch(port), launch(port)]
        print(os.getpid(), *(read(child)[0] for child in workers), flush=True)
        for line in sys.stdin:
            for index, child in enumerate(workers):
                send(child, "send" if (line.strip() == "send") == (index == 0) else "receive")
            if exiting:
                # Close all inputs together so peers can finish before the next scan.
                for child in workers:
                    child.stdin.close()
            events = [read(child) for child in workers]
            if [x[2] for x in events] != [2 * len(payload), len(payload), len(payload)]:
                raise RuntimeError("Inconsistent endpoint lengths")
            times = min(x[0] for x in events), max(x[1] for x in events), events[0][2]
            if exiting:
                if any(child.wait(timeout=5) for child in workers):
                    raise RuntimeError("Socket worker failed")
                print(*times, counter(), flush=True)
                return
            print(*times, flush=True)


def controllers(stack, protocol, version, mode):
    # A shell boundary gives each controller an independent job, as in a desktop build.
    env = dict(os.environ, PG_INTERPRETER=sys.executable, PG_FIXTURE=str(Path(__file__).resolve()))
    command = f'cmd.exe /d /s /c ""%PG_INTERPRETER%" "%PG_FIXTURE%" {mode} {protocol} {version}"'
    return [stack.enter_context(subprocess.Popen(
        command, executable=os.environ["ComSpec"], env=env, stdin=subprocess.PIPE,
        stdout=subprocess.PIPE, text=True)) for _ in range(2)]


def trial(probe, protocol, version, writer):
    with ExitStack() as stack:
        jobs = controllers(stack, protocol, version, "--job")
        pids = [str(pid) for child in jobs for pid in read(child)]
        sampler = stack.enter_context(subprocess.Popen([probe, "--bursts", *pids], stdout=subprocess.PIPE, text=True))
        origin, = read(sampler)
        prior = origin
        hz = ctypes.c_longlong()
        if not ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(hz)):
            raise ctypes.WinError()
        for i in range(20):
            direction = "send" if i % 4 < 2 else "receive"
            active = i % 2
            send(jobs[active], direction)
            start, end, size = read(jobs[active])
            before, published, begin_ms, end_ms, measured, denied, missing, adapters, rx, tx, total, *values = read(sampler)
            if not prior < start < end < before < published:
                raise RuntimeError(f"Unbracketed operation in interval {i + 1}")
            expected = [0] * 16
            offset = active * 8
            column = int(direction == "send")
            expected[offset + 2 + column] = size
            for leaf in [4, 6]:
                expected[offset + leaf + 1 - column] = size // 2
            if values != expected or total != 2 * size:
                raise RuntimeError(f"{protocol}{version} interval {i + 1} expected {expected}, got {values}, {total=}")
            times = [(t - origin) * 1000000 // hz.value for t in (prior, start, end, before, published)]
            writer.writerow([protocol, version, i + 1, active, direction, begin_ms, end_ms, *times, size,
                             *values[offset + 2:offset + 4], total, measured, denied, missing, adapters, rx, tx])
            prior = published
        if sampler.wait(timeout=5):
            raise RuntimeError("Network sampler failed")


def exit_trial(probe, protocol, version, period, writer):
    """Stop three workers per job between two scans and verify both directions."""
    with ExitStack() as stack:
        jobs = controllers(stack, protocol, version, "--exit-job")
        roles = [read(child) for child in jobs]
        sampler = stack.enter_context(subprocess.Popen(
            [probe, "--exits", str(period), *(str(pid) for job_pids in roles for pid in job_pids)],
            stdout=subprocess.PIPE, text=True))
        prior, = read(sampler)
        hz = ctypes.c_longlong()
        if not ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(hz)):
            raise ctypes.WinError()
        results = []
        for active, direction in enumerate(("send", "receive")):
            send(jobs[active], direction)
            start, end, size, exited = read(jobs[active])
            before, published, begin_ms, end_ms, measured, denied, missing, adapters, rx, tx, total, *rest = read(sampler)
            values, post_exit, reference_time, raw = rest[:16], rest[16], rest[17], rest[18:]
            if not prior < start < end <= exited < before < published <= reference_time:
                raise RuntimeError(f"Unbracketed worker exit in {protocol}{version} at {period} ms")
            if size != 2 * len(payload) or len(raw) != 6 or post_exit < 3:
                raise RuntimeError("Missing post-exit observations")
            offset = 8 * active + 2
            observed = values[offset:offset+6]
            if any(values[:offset] + values[offset+6:]) or total != sum(observed):
                raise RuntimeError(f"Unexpected job network charges {values}, {total=}")
            if any(value > ref for value, ref in zip(observed, raw)):
                raise RuntimeError(f"Recorded more than the held handles: {observed}, {raw}")
            # TCP can include small send charges as each connection closes.
            # Report those separately from the independently checked payload.
            for worker in range(3):
                sent = (direction == "send") == (worker == 0)
                amount = size if worker == 0 else size // 2
                received, written = observed[2*worker:2*worker+2]
                if received != (0 if sent else amount) or written < (amount if sent else 0):
                    raise RuntimeError(f"Wrong network direction or short transfer: {observed}")
                if protocol == "udp" and written != (amount if sent else 0):
                    raise RuntimeError(f"Unexpected UDP charges: {observed}")
            results.append([period, protocol, version, direction, *roles[active], begin_ms, end_ms, hz.value,
                            prior, start, end, exited, before, published, reference_time, size, total,
                            measured, denied, missing, post_exit, adapters, rx, tx, *observed, *raw])
            prior = published
        reread, *later = read(sampler)
        if len(later) != 12 or sampler.wait(timeout=5) or any(job.wait(timeout=5) for job in jobs):
            raise RuntimeError("Post-exit replay or counter reread failed")
        for i, result in enumerate(results):
            after = later[i*6:i*6+6]
            if any(value > ref for value, ref in zip(result[-6:], after)):
                raise RuntimeError("Held process counter regressed after exit")
            writer.writerow([*result, reread, *after])


def exits(probe):
    writer = csv.writer(sys.stdout, lineterminator="\n")
    endpoints = [worker + "_" + direction for worker in ("hub", "leaf1", "leaf2") for direction in ("rx", "tx")]
    writer.writerow([*("period_ms protocol version direction job_pid hub_pid leaf1_pid leaf2_pid "
                      "begin_ms end_ms qpc_hz prior_qpc start_qpc end_qpc exited_qpc before_qpc "
                      "published_qpc reference_qpc payload job_bytes measured denied missing exited "
                      "adapters interface_received interface_sent").split(),
                     *endpoints, *("reference_" + e for e in endpoints), "later_qpc", *("later_" + e for e in endpoints)])
    for period in (100, 500):
        for protocol in ("tcp", "udp"):
            for version in ("4", "6"):
                exit_trial(probe, protocol, version, period, writer)


def main(probe):
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow("protocol version step job direction begin_ms end_ms prior_published_us start_us end_us "
                    "next_query_us published_us payload hub_received hub_sent job_combined measured denied "
                    "missing adapters interface_received interface_sent".split())
    for protocol in ("tcp", "udp"):
        for version in ("4", "6"):
            trial(probe, protocol, version, writer)


if __name__ == "__main__":
    if len(sys.argv) == 5 and sys.argv[1] == "--endpoint":
        endpoint(sys.argv[2], sys.argv[3], int(sys.argv[4]))
    elif len(sys.argv) == 4 and sys.argv[1] in ("--job", "--exit-job"):
        job(*sys.argv[2:], exiting=sys.argv[1] == "--exit-job")
    elif len(sys.argv) == 3 and sys.argv[1] == "--exits":
        exits(Path(sys.argv[2]))
    elif len(sys.argv) == 2:
        main(Path(sys.argv[1]))
    else:
        sys.exit("Usage: python tools/windowsNetwork.py [--exits] path/to/procglass_windows_network_probe.exe")
