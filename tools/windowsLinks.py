"""Time two independent ProcGlass jobs on loopback or two explicitly selected Windows links."""

import argparse
from contextlib import ExitStack
import ctypes
import gzip
from ipaddress import ip_address
from itertools import islice
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import time

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsNetwork import counter, read, send
from windowsTcp import info, native


hello = struct.Struct("!8sBBH")
request = struct.Struct("!I")
reply = struct.Struct("!IiQQ")
packet_bytes = 1024
steps = 30
names = native[:12] + [f"{job}_{field}" for job in ("a", "b") for field in
                       ("rx", "tx", "ref_rx", "ref_tx")] + ["ref_qpc"]
timing = "begin_qpc end_qpc bytes peer_bytes peer_begin_ns peer_end_ns tcp_rx tcp_tx retransmitted".split()


def transfer(step, job):
    """Signed packet count at the monitored machine. Positive means transmit."""
    if not 1 <= step <= 24:
        return 0
    if step <= 12 and (step - 1) % 2 != job:
        return 0
    sending = ((step - 1) % 4 < 2) if step <= 12 else (step % 2 == job)
    return (32 if job == 0 else 16) * (1 if sending else -1)


def exact(sock, size):
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise EOFError("Short link transfer")
        data.extend(chunk)
    return bytes(data)


def payload(sock, step, count, udp):
    # Split the burst to allow both workers to overlap. Sequence numbers also detect
    # a duplicate replacing a missing datagram, even for an otherwise correct total.
    def packet(index):
        return struct.pack("!II", step, index) * (packet_bytes // 8)

    n = abs(count)
    if count > 0:
        sent = 0
        data = [packet(i) for i in range(n)]
        for part, half in enumerate((data[:n // 2], data[n // 2:])):
            if udp:
                for piece in half:
                    written = sock.send(piece)
                    if written != packet_bytes:
                        raise RuntimeError("Short UDP send")
                    sent += written
            else:
                block = b"".join(half)
                sock.sendall(block)
                sent += len(block)
            if not part:
                time.sleep(.005)
        return sent
    if udp:
        received = 0
        pending = {packet(i) for i in range(n)}
        for _ in range(n):
            part = sock.recv(packet_bytes + 1)
            if part not in pending:
                raise ValueError("Unexpected or duplicate UDP payload")
            pending.remove(part)
            received += len(part)
        return -received
    block = exact(sock, n * packet_bytes)
    if block != b"".join(packet(i) for i in range(n)):
        raise ValueError("TCP payload mismatch")
    return -len(block)


def family(address):
    return socket.AF_INET if ip_address(address).version == 4 else socket.AF_INET6


def open_socket(stack, address, udp=False):
    sock = stack.enter_context(socket.socket(family(address), socket.SOCK_DGRAM if udp else socket.SOCK_STREAM))
    sock.settimeout(8)
    if udp:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 256 * 1024)
    else:
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    return sock


def validate_pair(local, remote):
    a, b = ip_address(local), ip_address(remote)
    if a.version != b.version or any(ip.is_unspecified or ip.is_multicast for ip in (a, b)):
        raise ValueError("Supply two unicast addresses of the same family")
    if a.is_loopback != b.is_loopback or (int(a) == int(b) and not a.is_loopback):
        raise ValueError("Expected distinct hosts or a loopback control")
    return a.version


def peer(protocol, job, local, remote, port):
    """Serve exactly one fixed trial from the specified client, then close."""
    validate_pair(local, remote)
    udp = protocol == "udp"
    with ExitStack() as stack:
        listener = open_socket(stack, local)
        listener.bind((local, port))
        listener.listen(1)
        listener.settimeout(60)
        port = listener.getsockname()[1]
        data = open_socket(stack, local, True) if udp else None
        if udp:
            data.bind((local, port))
        print(port, flush=True)
        client, origin = listener.accept()
        stack.enter_context(client)
        listener.close()
        if int(ip_address(origin[0])) != int(ip_address(remote)):
            raise ValueError("Unexpected peer address")
        client.settimeout(10)
        client.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        greeting = exact(client, hello.size)
        magic, role, datagrams, source = hello.unpack(greeting)
        if (magic, role, datagrams) != (b"PGlinks1", job, udp) or bool(source) != udp:
            raise ValueError("Unexpected peer configuration")
        if udp:
            data.connect((remote, source))
        client.sendall(greeting)
        for step in range(1, steps + 1):
            count = transfer(step, job)
            if not count:
                continue
            if request.unpack(exact(client, request.size)) != (step,):
                raise ValueError("Unexpected trial sequence")
            start = time.monotonic_ns()
            size = payload(data if udp else client, step, -count, udp)
            client.sendall(reply.pack(step, size, start, time.monotonic_ns()))
        # Keep FIN outside the observed interval.
        if client.recv(1):
            raise ValueError("Unexpected data after final burst")


def bind_link(sock, index, local):
    # IP_UNICAST_IF and IPV6_UNICAST_IF are both 31 in ws2ipdef.h. Setting
    # IPv4 takes network byte order. Both getters return host byte order.
    ipv4 = sock.family == socket.AF_INET
    level = socket.IPPROTO_IP if ipv4 else socket.IPPROTO_IPV6
    sock.setsockopt(level, 31, struct.pack("!I" if ipv4 else "=I", index))
    sock.bind((local, 0))
    if sock.getsockopt(level, 31) != index:
        raise ValueError("Unicast interface selection did not take effect")


def endpoint():
    protocol, job, index, local, remote, port = json.loads(input())
    udp = protocol == "udp"
    luid = ctypes.c_uint64()
    status = ctypes.windll.iphlpapi.ConvertInterfaceIndexToLuid(index, ctypes.byref(luid))
    if status:
        raise ctypes.WinError(status)
    with ExitStack() as stack:
        control = open_socket(stack, local)
        bind_link(control, index, local)
        control.connect((remote, port))
        data = control
        if udp:
            data = open_socket(stack, local, True)
            bind_link(data, index, local)
            data.connect((remote, port))
        greeting = hello.pack(b"PGlinks1", job, udp, data.getsockname()[1] if udp else 0)
        control.sendall(greeting)
        if exact(control, len(greeting)) != greeting:
            raise ValueError("Peer did not confirm configuration")
        base = info(control)
        print(os.getpid(), luid.value, flush=True)
        for line in sys.stdin:
            step, due, hz = map(int, line.split())
            count = transfer(step, job)
            if not count:
                raise ValueError("Command for idle worker")
            time.sleep(max(0, (due - counter()) / hz - .001))
            while counter() < due:
                pass
            begin = counter()
            control.sendall(request.pack(step))
            size = payload(data, step, count, udp)
            received, peer_size, t0, t1 = reply.unpack(exact(control, reply.size))
            if received != step:
                raise ValueError("Incorrect peer acknowledgement")
            after = info(control)
            print(begin, counter(), size, peer_size, t0, t1, after.received - base.received, after.sent - base.sent,
                  after.retransmitted - base.retransmitted, flush=True)


def worker(stack, protocol, job, index, local, remote, port):
    # Only the interpreter and script paths go through the shell boundary.
    # Send endpoint parameters over the child's private input pipe.
    env = dict(os.environ, PG_INTERPRETER=sys.executable, PG_FIXTURE=str(Path(__file__).resolve()))
    command = 'cmd.exe /d /s /c ""%PG_INTERPRETER%" "%PG_FIXTURE%" --job"'
    proc = stack.enter_context(subprocess.Popen(command, executable=os.environ["ComSpec"], env=env,
                                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
    root, = read(proc)
    send(proc, json.dumps([protocol, job, index, local, remote, port]))
    pid, luid = read(proc)
    return proc, dict(root=root, pid=pid, index=index, luid=luid)


def capture(probe, protocol, version, links, local_test, output):
    frequency = ctypes.c_longlong()
    if not ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(frequency)):
        raise ctypes.WinError()
    hz = frequency.value
    with ExitStack() as stack:
        processes, identities = [], []
        for job, (index, local, remote, port) in enumerate(links):
            if local_test:
                server = stack.enter_context(subprocess.Popen(
                    [sys.executable, __file__, "peer", protocol, str(job), local, remote, "0"],
                    stdout=subprocess.PIPE, text=True))
                port, = read(server)
            child, identity = worker(stack, protocol, job, index, local, remote, port)
            processes.append(child)
            identities.append(identity)
        pids = [str(d[field]) for d in identities for field in ("root", "pid")]
        sampler = stack.enter_context(subprocess.Popen(
            [probe, "--links", "100", *pids], stdout=subprocess.PIPE, text=True))
        header = dict(protocol=protocol, version=version, mode="loopback" if local_test else "dual",
                      hz=hz, jobs=identities)
        print(json.dumps(header), file=output, flush=True)
        events = [None, None]
        rows = []
        for step in range(steps + 1):
            raw = read(sampler)
            if len(raw) < len(names) or (len(raw) - len(names)) % 4:
                raise ValueError("Malformed native sample")
            adapters = [raw[i:i+4] for i in range(len(names), len(raw), 4)]
            row = dict(zip(names, raw[:len(names)], strict=True), adapters=adapters, events=events)
            print(json.dumps(row, separators=(",", ":")), file=output, flush=True)
            rows.append(row)
            if row["step"] != step:
                raise ValueError("Missing publication")
            if not step and not local_test:
                active = {item[1] for item in adapters}
                if any(job["luid"] not in active for job in identities):
                    raise ValueError("Requested hardware interfaces not observed")
            events = [None, None]
            due = counter() + hz // 200
            for job, proc in enumerate(processes):
                if transfer(step + 1, job):
                    send(proc, f"{step + 1} {due} {hz}")
            for job, proc in enumerate(processes):
                if transfer(step + 1, job):
                    events[job] = dict(zip(timing, read(proc), strict=True))
        if sampler.wait(timeout=5):
            raise RuntimeError("Native ranking checks failed")
        for proc in processes:
            proc.stdin.close()
            if proc.wait(timeout=5):
                raise RuntimeError("Worker shutdown failed")
    return header, rows


def verify(header, rows):
    jobs, hz = header["jobs"], header["hz"]
    dual = header["mode"] == "dual"
    if (header["mode"] not in ("loopback", "dual") or header["protocol"] not in ("tcp", "udp") or
            header["version"] not in (4, 6) or hz <= 0 or len(jobs) != 2 or
            len({job[key] for job in jobs for key in ("root", "pid")}) != 4 or
            any(value <= 0 for job in jobs for value in (job["pid"], job["root"], job["index"], job["luid"]))):
        raise ValueError("Invalid trial configuration")
    if any((jobs[0][field] != jobs[1][field]) != dual for field in ("index", "luid")):
        raise ValueError("Expected distinct adapters for dual traffic and one adapter for loopback")
    if len(rows) != steps + 1:
        raise ValueError("Missing publication")
    slots = None
    octets = {}
    totals = [[0, 0], [0, 0]]
    tcp = [[0, 0], [0, 0]]
    last_peer = [0, 0]
    overlap = bursts = 0
    durations = []
    for step, row in enumerate(rows):
        if (row["step"] != step or not row["measured"] or
                not row["before_qpc"] < row["published_qpc"] <= row["io_begin_qpc"] <= row["io_end_qpc"] <= row["ref_qpc"]
                or not 50 <= row["end_ms"] - row["begin_ms"] <= 150):
            raise ValueError(f"Unordered or missed reading at step {step}")
        if step:
            prior = rows[step - 1]
            if prior["end_ms"] != row["begin_ms"] or prior["ref_qpc"] >= row["before_qpc"]:
                raise ValueError("Gap or overlapping reads")
        identities = {}
        for slot, luid, rx, tx in row["adapters"]:
            if (slot < 0 or luid <= 0 or slot in identities or luid in identities.values() or
                    rx < 0 or tx < 0 or (not step and (rx or tx))):
                raise ValueError("Invalid physical reading")
            identities[slot] = luid
            values = octets.setdefault(luid, [0, 0])
            values[0] += rx
            values[1] += tx
        if not identities or (slots is not None and slots != identities):
            raise ValueError("Missing or changed physical interface")
        slots = identities
        if any((job["luid"] in octets) != dual for job in jobs):
            raise ValueError("Selected link does not match physical identities")
        if len(row["events"]) != 2:
            raise ValueError("Missing worker evidence")
        for job, event in enumerate(row["events"]):
            count = transfer(step, job)
            if (event is not None) != bool(count):
                raise ValueError(f"Unexpected activity at step {step}")
            received = sent = 0
            if count:
                if not rows[step - 1]["ref_qpc"] < event["begin_qpc"] < event["end_qpc"] < row["before_qpc"]:
                    raise ValueError(f"Transfer outside publication at step {step}")
                if not last_peer[job] < event["peer_begin_ns"] < event["peer_end_ns"]:
                    raise ValueError("Peer clock overlap")
                last_peer[job] = event["peer_end_ns"]
                durations.append((event["end_qpc"] - event["begin_qpc"]) * 1000 / hz)
                if event["bytes"] != count * packet_bytes or event["peer_bytes"] != -event["bytes"]:
                    raise ValueError(f"Payload or peer mismatch at step {step}")
                received = reply.size + max(0, -event["bytes"])
                sent = request.size + max(0, event["bytes"])
                tcp[job][0] += received if header["protocol"] == "tcp" else reply.size
                tcp[job][1] += sent if header["protocol"] == "tcp" else request.size
                if event["retransmitted"] or tcp[job] != [event["tcp_rx"], event["tcp_tx"]]:
                    raise ValueError(f"TCP control or payload mismatch at step {step}")
                bursts += 1
            for i, (direction, amount) in enumerate((("rx", received), ("tx", sent))):
                totals[job][i] += amount
                prefix = "ab"[job] + "_"
                if row[prefix + direction] != amount or row[prefix + "ref_" + direction] != totals[job][i]:
                    raise ValueError(f"Wrong job, direction or bytes at step {step}")
        a, b = row["events"]
        if a and b:
            if max(a["begin_qpc"], b["begin_qpc"]) >= min(a["end_qpc"], b["end_qpc"]):
                raise ValueError(f"Workers did not overlap at step {step}")
            overlap += 1
    # Interface updates may be coarser than process reads. Use the complete
    # trial including the six drain intervals, and retain every raw delta.
    if dual:
        for j, job in enumerate(jobs):
            if any(observed < amount for observed, amount in zip(octets[job["luid"]], totals[j], strict=True)):
                raise ValueError(f"Insufficient interface octets for link {j}")
    return dict(mode=header["mode"], protocol=header["protocol"], version=header["version"],
                bursts=bursts, simultaneous=overlap, max_ms=round(max(durations), 3),
                process_rx_tx=totals, physical_rx_tx=octets)


def recordings(path):
    opener = gzip.open if path.suffix == ".gz" else open
    with opener(path, "rt", encoding="utf-8") as file:
        for line in file:
            yield json.loads(line), [json.loads(row) for row in islice(file, steps + 1)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    serve = modes.add_parser("peer", help="accept one trial from an explicit client address")
    serve.add_argument("protocol", choices=["tcp", "udp"])
    serve.add_argument("job", type=int, choices=[0, 1])
    serve.add_argument("local")
    serve.add_argument("client")
    serve.add_argument("port", type=int)
    check = modes.add_parser("verify")
    check.add_argument("log", type=Path)
    run = modes.add_parser("measure")
    run.add_argument("protocol", choices=["tcp", "udp"])
    run.add_argument("probe", type=Path)
    run.add_argument("output", type=Path)
    targets = run.add_mutually_exclusive_group(required=True)
    targets.add_argument("--loopback", choices=(4, 6), type=int)
    targets.add_argument("--link", action="append", nargs=4, metavar=("INDEX", "LOCAL", "PEER", "PORT"),
                         help="supply once per physical link, job 0 first and job 1 second")
    args = parser.parse_args()
    if args.mode == "peer":
        peer(args.protocol, args.job, args.local, args.client, args.port)
        return
    if args.mode == "verify":
        checked = 0
        for header, rows in recordings(args.log):
            print(json.dumps(verify(header, rows)))
            checked += 1
        if not checked:
            raise ValueError("Empty trial log")
        return
    else:
        version = args.loopback
        if version:
            address = "127.0.0.1" if version == 4 else "::1"
            links = [(1, address, address, 0)] * 2
        else:
            links = [(int(i), local, remote, int(port)) for i, local, remote, port in args.link]
            versions = {validate_pair(a, b) for _, a, b, _ in links}
            if (len(links) != 2 or len(versions) != 1 or len({i for i, *_ in links}) != 2 or
                    len({int(ip_address(a)) for _, a, *_ in links}) != 2 or
                    any(ip_address(a).is_loopback or not 0 < port < 65536 or not 0 < i < 2**32
                        for i, a, _, port in links)):
                parser.error("Provide two distinct non-loopback links of the same IP version")
            version = versions.pop()
        with args.output.open("x", encoding="utf-8", newline="\n") as file:
            header, rows = capture(args.probe.resolve(), args.protocol, version, links, bool(args.loopback), file)
    print(json.dumps(verify(header, rows)))


if __name__ == "__main__":
    if sys.argv[1:] == ["--job"]:
        print(os.getpid(), flush=True)
        sys.exit(subprocess.call([sys.executable, __file__, "--endpoint"]))
    if sys.argv[1:] == ["--endpoint"]:
        endpoint()
    else:
        main()
