"""Compare Windows TCP retransmission, process charges and physical interface counters on loopback."""
from contextlib import ExitStack
import argparse
import csv
import ctypes as c
import json
import os
from pathlib import Path
import socket
import subprocess
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsNetwork import counter, read, send

payload = bytes(range(256)) * 1024


class TcpInfo(c.Structure):
    """TCP_INFO_v0 in mstcpip.h, Windows 10 1703 and later."""
    _fields_ = [
        ("state", c.c_uint32), ("mss", c.c_uint32), ("connectionMs", c.c_uint64),
        ("timestamps", c.c_ubyte), ("rtt", c.c_uint32), ("minRtt", c.c_uint32),
        ("inFlight", c.c_uint32), ("cwnd", c.c_uint32), ("sendWindow", c.c_uint32),
        ("receiveWindow", c.c_uint32), ("buffer", c.c_uint32),
        ("sent", c.c_uint64), ("received", c.c_uint64),
        ("reordered", c.c_uint32), ("retransmitted", c.c_uint32),
        ("fast", c.c_uint32), ("duplicateAcks", c.c_uint32),
        ("timeouts", c.c_uint32), ("synRetransmits", c.c_ubyte),
    ]


def info(sock):
    winsock = c.windll.ws2_32
    version = c.c_uint32(0)
    result = TcpInfo()
    count = c.c_uint32()
    # SIO_TCP_INFO = _WSAIORW(IOC_VENDOR, 39) in the Windows SDK.
    if winsock.WSAIoctl(c.c_size_t(sock.fileno()), c.c_uint32(0xd8000027),
                        c.byref(version), c.sizeof(version), c.byref(result), c.sizeof(result),
                        c.byref(count), None, None):
        raise c.WinError(winsock.WSAGetLastError())
    if count.value != c.sizeof(result):
        raise RuntimeError(f"TCP_INFO_v0 length {count.value}")
    return result


def endpoint(version, port):
    family, address = (socket.AF_INET, "127.0.0.1") if version == 4 else (socket.AF_INET6, "::1")
    with ExitStack() as stack:
        sock = stack.enter_context(socket.socket(family, socket.SOCK_STREAM))
        sock.settimeout(4)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1024 * 1024)
        if port:
            sock.connect((address, port))
            print(os.getpid(), port, flush=True)
        else:
            sock.bind((address, 0))
            sock.listen(1)
            print(os.getpid(), sock.getsockname()[1], flush=True)
            sock = stack.enter_context(sock.accept()[0])
            sock.settimeout(4)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        for line in sys.stdin:
            command = line.strip()
            start = counter()
            if command == "info":
                sample = info(sock)
                print(start, counter(), sample.received, sample.sent, sample.retransmitted, sample.timeouts,
                      sample.sendWindow, sample.receiveWindow, sample.inFlight, flush=True)
                continue
            if command == "receive":
                data = bytearray()
                while len(data) < len(payload):
                    part = sock.recv(len(payload) - len(data))
                    if not part:
                        raise EOFError("Incomplete TCP payload")
                    data.extend(part)
                if data != payload:
                    raise RuntimeError("TCP payload mismatch")
            elif command == "send":
                sock.sendall(payload)
            else:
                raise ValueError(command)
            print(start, counter(), len(payload), flush=True)


def launch(stack, version, port):
    # The shell boundary creates a separate controller job for each of the two socket workers.
    env = dict(os.environ, PG_INTERPRETER=sys.executable, PG_FIXTURE=str(Path(__file__).resolve()))
    command = f'cmd.exe /d /s /c ""%PG_INTERPRETER%" "%PG_FIXTURE%" --job {version} {port}"'
    job = stack.enter_context(subprocess.Popen(command, executable=os.environ["ComSpec"], env=env,
                                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
    root, = read(job)
    child, bound = read(job)
    return job, (root, child), bound


native = ("step before_qpc published_qpc begin_ms end_ms measured denied missing exited omitted "
          "io_begin_qpc io_end_qpc sender_rx sender_tx sender_ref_rx sender_ref_tx "
          "receiver_rx receiver_tx receiver_ref_rx receiver_ref_tx ref_qpc").split()
transport = "query_qpc result_qpc tcp_rx tcp_tx retransmitted timeouts send_window receive_window in_flight".split()
columns = ("version period_ms pause_ms qpc_hz sender_job sender_pid receiver_job receiver_pid "
           "send_begin send_end sent receive_begin receive_end received").split() + native + [
               prefix + name for prefix in ("sender_", "receiver_") for name in transport] + ["interfaces"]


def verify(rows):
    first, last = rows[0], rows[-1]
    period, pause = first["period_ms"], first["pause_ms"]
    if len(rows) != 3000 // period + 1 or any(r["step"] != i for i, r in enumerate(rows)):
        raise ValueError("Missing publication")
    slots = None
    for row in rows:
        if not (row["before_qpc"] < row["published_qpc"] <= row["io_begin_qpc"] <=
                row["io_end_qpc"] <= row["ref_qpc"]):
            raise ValueError("Unordered process and interface readings")
        for role in ("sender", "receiver"):
            if not row["ref_qpc"] <= row[role + "_query_qpc"] <= row[role + "_result_qpc"]:
                raise ValueError("Unordered socket query")
        interfaces = json.loads(row["interfaces"])
        current = [slot for slot, _, _ in interfaces]
        if not current or len(set(current)) != len(current) or (slots is not None and slots != current):
            raise ValueError("Missing or changed physical interface")
        slots = current
    for prior, row in zip(rows, rows[1:]):
        ready = max(prior["sender_result_qpc"], prior["receiver_result_qpc"])
        if not (prior["end_ms"] == row["begin_ms"] < row["end_ms"] and ready < row["before_qpc"]):
            raise ValueError("Missing or unordered network interval")
        if row["sender_retransmitted"] < prior["sender_retransmitted"]:
            raise ValueError("TCP retransmission counter reset")
        for action, expected in (("send", 1), ("receive", 1 + pause // period)):
            size = row["sent" if action == "send" else "received"]
            if row["step"] == expected:
                if size != len(payload) or not ready < row[action + "_begin"] < row[action + "_end"] < row["before_qpc"]:
                    raise ValueError("Unbracketed payload")
            elif size:
                raise ValueError("Unexpected payload")
    extra = last["sender_retransmitted"] - first["sender_retransmitted"]
    if pause:
        stalled = rows[1:pause // period + 1]
        if not any(r["sender_send_window"] == 0 and r["sender_retransmitted"] > first["sender_retransmitted"]
                   for r in stalled):
            raise ValueError("No verified zero-window retransmission")
    elif extra:
        raise ValueError("Control also retransmitted")
    # Compare cumulative values at each boundary. A change between observations
    # fails the timing check even when the eventual totals match.
    for role, field in (("sender", "tx"), ("receiver", "rx")):
        for direction in ("rx", "tx"):
            key = role + "_" + direction
            socket_key = role + "_tcp_" + direction
            total = 0
            for row in rows:
                total += row[key]
                if total != row[role + "_ref_" + direction] or total != row[socket_key] - first[socket_key]:
                    raise ValueError(f"{key} disagreement at step {row['step']}")
            expected = len(payload) + extra if field == direction else 0
            if total != expected:
                raise ValueError(f"{key} total {total}, expected {expected}")
    return extra


def trial(probe, writer, version, period, pause):
    hz = c.c_longlong()
    if not c.windll.kernel32.QueryPerformanceFrequency(c.byref(hz)):
        raise c.WinError()
    with ExitStack() as stack:
        receiver, listening, port = launch(stack, version, 0)
        sender, connected, _ = launch(stack, version, port)
        sampler = stack.enter_context(subprocess.Popen(
            [probe, "--transport", str(period), *map(str, connected + listening)], stdout=subprocess.PIPE, text=True))
        events = [0] * 6
        rows = []
        for step in range(3000 // period + 1):
            values = read(sampler)
            if len(values) < len(native) or (len(values) - len(native)) % 3:
                raise RuntimeError("Invalid process or interface readings")
            interfaces = [values[i:i+3] for i in range(len(native), len(values), 3)]
            send(sender, "info")
            send(receiver, "info")
            row = dict(zip(columns, [version, period, pause, hz.value, *connected, *listening, *events,
                                     *values[:len(native)], *read(sender), *read(receiver),
                                     json.dumps(interfaces, separators=(",", ":"))], strict=True))
            writer.writerow(row)
            rows.append(row)
            events = [0] * 6
            if step * period == pause:
                send(receiver, "receive")
            if step == 0:
                send(sender, "send")
                events[:3] = read(sender)
            if step * period == pause:
                events[3:] = read(receiver)
        if sampler.wait(timeout=5):
            raise RuntimeError("Network ranking check failed")
    extra = verify(rows)
    print(f"IPv{version} period={period} ms pause={pause} ms payload={len(payload)} retransmitted={extra}")


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "--job":
        print(os.getpid(), flush=True)
        sys.exit(subprocess.call([sys.executable, __file__, "--endpoint", *sys.argv[2:]]))
    if len(sys.argv) == 4 and sys.argv[1] == "--endpoint":
        endpoint(*map(int, sys.argv[2:]))
    else:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("probe", type=Path)
        parser.add_argument("output", type=Path)
        options = parser.parse_args()
        with options.output.open("x", encoding="utf-8", newline="") as file:
            csv_output = csv.DictWriter(file, fieldnames=columns, lineterminator="\n")
            csv_output.writeheader()
            for interval in (100, 500):
                for ip in (4, 6):
                    for delay in (0, 2000):
                        trial(options.probe.resolve(), csv_output, ip, interval, delay)
