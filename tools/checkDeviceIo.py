"""Verify direct block I/O and TCP/UDP loopback transfers against a running ProcGlass helper."""

import argparse
import fcntl
import mmap
import os
from pathlib import Path
import socket
import struct
import tempfile


def snapshot(client, sequence):
    # CollectorProtocol.hpp, local ABI. The task iterator and the device tables are independent.
    request = struct.pack("=IHHQ", 0x50474331, 1, 1 | 32, sequence)
    client.sendall(request)
    packet = client.recv(64 + 2048 * 56 + 16 + 1024 * 48)
    count, _, _, status = struct.unpack_from("=4I", packet, 48)
    assert packet[:16] == request and status == 0
    offset = 64 + count * 56
    rows, sources, _, _ = struct.unpack_from("=4I", packet, offset)
    assert sources == 3, "This test needs both block and network BPF support"
    assert len(packet) == offset + 16 + rows * 48
    started = int(Path("/proc/self/stat").read_text().rsplit(")", 1)[1].split()[19])
    result = {}
    for start, device, generation, rx, tx, pid, source in struct.iter_unpack("=5Q2I", packet[offset + 16:]):
        if pid == os.getpid():
            assert start == started
            result[source, device, generation] = rx, tx
    return result


def loopback(family, ip):
    with socket.socket(family) as server, socket.socket(family) as sender:
        server.bind((ip, 0))
        server.listen(1)
        sender.connect(server.getsockname())
        receiver, _ = server.accept()
        with receiver:
            sender.sendall(bytes(16384))
            receiver.recv(16384, socket.MSG_PEEK)
            assert len(receiver.recv(16384, socket.MSG_WAITALL)) == 16384
            receiver.sendall(bytes(1000))
            assert len(sender.recv(1000, socket.MSG_WAITALL)) == 1000
    with socket.socket(family, socket.SOCK_DGRAM) as receiver, socket.socket(family, socket.SOCK_DGRAM) as sender:
        receiver.bind((ip, 0))
        sender.sendto(bytes(1234), receiver.getsockname())
        receiver.recv(2000, socket.MSG_PEEK)
        assert len(receiver.recv(2000)) == 1234
    return 16384 + 1000 + 1234


def check(args):
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as client, tempfile.TemporaryFile(dir=args.directory) as f:
        client.connect(args.socket)
        dev = os.fstat(f.fileno()).st_dev
        path = Path(f"/sys/dev/block/{os.major(dev)}:{os.minor(dev)}").resolve(strict=True)
        fcntl.fcntl(f, fcntl.F_SETFL, os.O_DIRECT)
        before = snapshot(client, 1)
        network = loopback(socket.AF_INET, "127.0.0.1") + loopback(socket.AF_INET6, "::1")
        block = 65536
        with mmap.mmap(-1, block) as buffer:
            assert os.pwrite(f.fileno(), buffer, 0) == block
            assert os.preadv(f.fileno(), [buffer], 0) == block
        after = snapshot(client, 2)

        def verify(key, expected, label):
            old = before.get(key, (0, 0))
            actual = tuple(value - base for value, base in zip(after[key], old))
            assert actual == (expected, expected), (label, actual, expected)
            print(f"{label} recorded {expected} bytes in each direction")

        verify((2, socket.if_nametoindex("lo"), os.stat("/proc/self/ns/net").st_ino), network, "Loopback")
        disk = path.parent if (path / "partition").exists() else path
        for device in dict.fromkeys((path, disk)):
            major, minor = map(int, (device / "dev").read_text().split(":"))
            verify((1, (major << 32) | minor, int((disk / "diskseq").read_text())), block, device.name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--socket", default="/run/procglass-dev/collector.sock")
    parser.add_argument("--directory", default=".", help="local block-backed directory with direct I/O support")
    check(parser.parse_args())
