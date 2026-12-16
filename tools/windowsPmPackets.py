"""Replay Windows GA102 PM streams and check them against the SDK and D3D12 clocks."""

import argparse
from bisect import bisect_left
import csv
import json
from pathlib import Path
import statistics
import struct
import sys
from typing import NamedTuple
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsPmCalibration import compare, compareSamples, directStart
from windowsPmWorkers import checkSamples, records

archive = Path(__file__).resolve().parents[1] / "docs/performance/windows-nvidia-packets-0.18.1.zip"
directArchive = archive.with_name("windows-nvidia-direct-0.18.3.zip")
streamArchive = archive.with_name("windows-nvidia-sustained-0.18.4.zip")
packet = struct.Struct("<8I")
timeTag = 0x0E00FF
smTags = {0x0A0100 + group * 32 + lane for group in range(7) for lane in range(2, 14)
          if group >= 2 or lane not in (2, 8)}
dramTags = {0x0C0100 + group * 32 + lane for group in range(6) for lane in (2, 3)}
triggerBytes = packet.size * (1 + len(smTags) + len(dramTags))
periodNs = 100_000_000


class Trigger(NamedTuple):
    gpuNs: int
    instructions: int
    dramBytes: int


def decode(data, count=60):
    """Decode only this fixed two-counter profile. The first trigger supplies a boundary."""
    if not 1 <= count <= 3001 or len(data) != count * triggerBytes:
        raise ValueError("Missing or excess Windows GA102 triggers")
    view = memoryview(data)
    triggers = []
    for index in range(count):
        start = index * triggerBytes
        remaining = smTags | dramTags | {timeTag}
        gpuNs = instructions = traffic = 0
        for _, header, a, b, c, reserved, d, e in packet.iter_unpack(view[start:start + triggerBytes]):
            tag = header >> 8
            if tag not in remaining or reserved or (tag not in dramTags and b):
                raise ValueError("Unknown, duplicate or malformed packet")
            remaining.remove(tag)
            if (c if tag == timeTag else d) != index + 1:
                raise ValueError("Missing or mixed trigger sequence")
            if tag == timeTag:
                if a:
                    raise ValueError("Invalid time packet")
                gpuNs = d | e << 32
            elif c or e:
                raise ValueError("Invalid counter packet")
            elif tag in smTags:
                instructions += a * 128
            else:
                traffic += (a + b) * 128
        if not gpuNs or (triggers and gpuNs - triggers[-1].gpuNs != periodNs):
            raise ValueError("Missing or irregular GPU time boundary")
        triggers.append(Trigger(gpuNs, instructions, traffic))
    return triggers


def mapClocks(triggers, clockLog, device):
    """Interpolate timestamps between adjacent same-adapter clock pairs. Never fill gaps."""
    clock, = records(clockLog, "luid")
    hz = int(clock["qpc_hz"])
    if (clock["luid"] != device["luid"] or hz != int(device["qpc_hz"]) or hz <= 0
            or int(clock["gpu_hz"]) != 10**9):
        raise ValueError("Different adapter or clock frequency")
    gpu, cpu = [], []
    for pair in records(clockLog, "gpu"):
        g, c = int(pair["gpu"]), int(pair["cpu"])
        if (not int(pair["begin"]) <= c <= int(pair["end"])
                or (gpu and (g <= gpu[-1] or c <= cpu[-1]))):
            raise ValueError("Invalid D3D12 clock pair")
        gpu.append(g)
        cpu.append(c)
    mapped = []
    for trigger in triggers:
        right = bisect_left(gpu, trigger.gpuNs)
        left = right - 1
        if left < 0 or right == len(gpu) or gpu[right] - gpu[left] > periodNs:
            raise ValueError("Missing D3D12 clock bracket")
        # Work with integer differences to retain sub-microsecond precision.
        span = gpu[right] - gpu[left]
        elapsed = (trigger.gpuNs - gpu[left]) * (cpu[right] - cpu[left])
        mapped.append(((cpu[left] * span + elapsed) * 10**9 + hz * span // 2) // (hz * span))
    return mapped


def verify(data, clockLog, pm):
    triggers = decode(data)
    device, _, samples = checkSamples(pm)
    if (records(pm, "chip") != [{"chip": "GA102"}] or "name=NVIDIA GeForce RTX 3080 Ti " not in pm
            or int(device["node_mask"]) != 1 or records(pm, "stream_seconds")):
        raise ValueError("Expected a single-node GA102 batch")
    mapped = mapClocks(triggers, clockLog, device)
    # The SDK's initial begin timestamp may be invalid. Compare only the
    # baseline end and the following complete, contiguous intervals.
    reference = [int(samples[0]["begin_ns"])]
    for i, (trigger, sample) in enumerate(zip(triggers[1:], samples, strict=True), 1):
        if (trigger.instructions, trigger.dramBytes) != (int(sample["instructions"]), int(sample["bytes"])):
            raise ValueError(f"Device totals differ at interval {i}")
        reference.append(int(sample["end_ns"]))
    errors = [abs(a - b) for a, b in zip(mapped, reference, strict=True)]
    if max(errors) > 1_000_000:
        raise ValueError("D3D12 and SDK boundaries differ by more than 1 ms")
    drift = (triggers[-1].gpuNs - triggers[0].gpuNs) - (reference[-1] - reference[0])
    print(f"exact_pairs={len(samples)} elapsed_difference_ns={drift} "
          f"clock_abs_median_ns={statistics.median(errors)} clock_abs_max_ns={max(errors)}")
    return drift, errors


def readTriggers(text):
    """Read portable per-trigger totals after the raw packet membership checks."""
    triggers = []
    for i, row in enumerate(csv.DictReader(text.splitlines()), 1):
        item = Trigger(int(row["gpuNs"]), int(row["instructions"]), int(row["dramBytes"]))
        if (int(row["sequence"]) != i or i > 3001 or item.gpuNs <= 0
                or min(item.instructions, item.dramBytes) < 0 or item.instructions % 128 or item.dramBytes % 128):
            raise ValueError("Invalid trigger summary")
        triggers.append(item)
    return triggers


def verifyStream(triggers, clockLog, pm):
    """Match complete GPU records to the first poll that copied each ending byte."""
    luid, hz, origin = directStart(pm)
    stopped, = records(pm, "stopped")
    released, = records(pm, "released")
    buffers, = records(pm, "ring_bytes")
    acquired, = records(pm, "acquired")
    if (luid <= 0 or acquired != dict(acquired="1", partial="0", credits="256")
            or released != dict(released="1", closed="1") or int(buffers["ring_bytes"]) != 4194304
            or int(buffers["status_bytes"]) != 4096 or int(buffers["channel"]) != 0):
        raise ValueError("Invalid stream buffer or teardown")
    if not 61 <= len(triggers) <= 3001 or (len(triggers) - 1) % 10:
        raise ValueError("Unexpected stream length")
    times = mapClocks(triggers, clockLog, dict(luid=str(luid), qpc_hz=hz))
    stop = int(stopped["stopped"]) * 10**9 // hz
    if abs(times[0] - origin - periodNs) > 1_000_000 or not times[-1] <= stop < times[-1] + periodNs:
        raise ValueError("Unpaired stream start or stop")
    delivered = []
    lastSize, lastNs = 0, origin
    for row in records(pm, "received"):
        size = int(row["received"])
        now = int(row["qpc"]) * 10**9 // hz
        if not (0 < size - lastSize <= 4194304 and size <= len(times) * triggerBytes and lastNs <= now <= stop):
            raise ValueError("Invalid byte acknowledgement")
        delivered.extend([now] * (size // triggerBytes - len(delivered)))
        lastSize, lastNs = size, now
    if lastSize != len(times) * triggerBytes:
        raise ValueError("Incomplete final trigger")
    for i, trigger in enumerate(triggers):
        if (trigger.gpuNs != triggers[0].gpuNs + i * periodNs or delivered[i] < times[i]
                or (i and abs(times[i] - times[i-1] - periodNs) > 1_000_000)):
            raise ValueError("Invalid GPU interval or delivery clock")
    delays = sorted(a - b for a, b in zip(delivered[1:], times[1:], strict=True))
    summary = [delays[(p * len(delays) - 1) // 100] for p in (50, 95, 99, 100)]
    print(f"intervals={len(delays)} wraps={lastSize // 4194304} delivery_ns_p50_p95_p99_max={summary} "
          f"over_100ms={sum(delay > periodNs for delay in delays)}")
    return summary


def replayStream(prefix, seconds):
    if not 6 <= seconds <= 300:
        raise ValueError("Stream duration must be 6 to 300 seconds")
    def read(suffix):
        return Path(str(prefix) + suffix).read_text(encoding="utf-8-sig")
    count = seconds * 10 + 1
    with Path(str(prefix) + ".bin").open("rb") as packetFile:
        triggers = decode(packetFile.read(count * triggerBytes + 1), count)
    return verifyStream(triggers, read("-d3d.log"), read("-pm.txt"))


def verifyDirect(data, clockLog, pm, worker):
    """Compare raw WDDM packets with a separate clock reader and CUDA worker."""
    luid, hz, origin = directStart(pm)
    if (luid <= 0 or (luid, 1, hz, origin) != (worker["luid"], worker["mask"], worker["qpcHz"], worker["origin"])
            or worker["hardware"]["pci"].lower() != "0000:03:00.0"):
        raise ValueError("Different capture or device")
    acquired, = records(pm, "acquired")
    buffers, = records(pm, "ring_bytes")
    size, = records(pm, "available")
    released, = records(pm, "released")
    stopped, = records(pm, "stopped")
    if (acquired != dict(acquired="1", partial="0", credits="256")
            or buffers != dict(ring_bytes="4194304", status_bytes="4096", channel="0")
            or size != dict(available=str(len(data)), expected=str(len(data)))
            or released != dict(released="1", closed="1")):
        raise ValueError("Incomplete direct capture or teardown")
    triggers = decode(data)
    times = mapClocks(triggers, clockLog, dict(luid=str(luid), qpc_hz=hz))
    count, warmStart, warmEnd = worker["warmup"]
    stop = int(stopped["stopped"]) * 10**9 // hz
    if (abs(times[0] - origin - periodNs) > 1_000_000 or not times[-1] <= stop < times[-1] + periodNs
            or count <= 0 or not origin <= warmStart < warmEnd < times[9]):
        raise ValueError("Unpaired start, stop or warm-up")
    # Never use the first trigger's counts or the time that the buffer was read.
    samples = []
    for begin, end, trigger in zip(times[:-1], times[1:], triggers[1:], strict=True):
        if abs(end - begin - periodNs) > 1_000_000:
            raise ValueError("Discontinuous direct clock")
        samples.append(dict(begin_ns=begin, end_ns=end, instructions=trigger.instructions, bytes=trigger.dramBytes))
    print(f"direct_intervals={len(samples)} first_offset_ns={times[0] - origin - periodNs}")
    return compareSamples(samples, worker)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", nargs="?", type=Path)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--stream", type=int, metavar="SECONDS", help="use a direct log prefix instead of an archive")
    modes.add_argument("--sustained", action="store_true", help="replay the five-minute direct archive")
    modes.add_argument("--direct", action="store_true", help="replay the driver-only captures")
    options = parser.parse_args()
    if options.stream is not None:
        if not options.archive:
            parser.error("Provide the capture prefix for --stream")
        replayStream(options.archive, options.stream)
        sys.exit(0)
    if options.sustained:
        with ZipFile(options.archive or streamArchive) as logs:
            verifyStream(readTriggers(logs.read("triggers.csv").decode()), logs.read("d3d.log").decode(),
                         logs.read("pm.txt").decode())
        sys.exit(0)
    with ZipFile(options.archive or (directArchive if options.direct else archive)) as logs:
        runs = ("release", "debug") if options.direct else ("f", "g")
        for run in runs:
            print(f"capture={run}")
            pm = logs.read(run + "-pm.txt").decode()
            data = logs.read(run + ".bin")
            clock = logs.read(run + "-d3d.log").decode()
            worker = json.loads(logs.read(run + "-worker.json"))
            if options.direct:
                verifyDirect(data, clock, pm, worker)
            else:
                verify(data, clock, pm)
                compare(pm, worker)
