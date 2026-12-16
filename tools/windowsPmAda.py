"""Audit hypothetical Ada PM programs offline. Never export settings or access a device."""

import hashlib
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsPmGa102 import counterSeed
from windowsPmMetrics import sourceTag, targets
from windowsPmProgram import blockBytes, generate, unitOrder


def slots(masks, limit, lanes):
    if not 1 <= len(masks) <= limit or any(type(m) is not int or not 0 <= m < 1 << lanes for m in masks):
        raise ValueError("Invalid group masks")
    result = [32 * group + 2 + lane for group, mask in enumerate(masks) for lane in range(lanes)
              if mask & (1 << lane)]
    if not result:
        raise ValueError("Missing sources")
    return result


def candidate(chip, tpcs, subpartitions):
    """Expand enabled physical slots, preserving holes in the group and lane masks."""
    if targets.get(chip) != "ad102":
        raise ValueError("Expected an AD10x target")
    first = slots(tpcs, 12, 6)
    sms = sorted(first + [unit + 6 for unit in first])
    memory = slots(subpartitions, 6, 2)
    seed = counterSeed(chip)
    blocks, groups, _ = unitOrder(seed, sms, memory)
    graphics = sum(bool(mask) for mask in tpcs)
    fbps = sum(bool(mask) for mask in subpartitions)
    sources = len(sms) + len(memory)
    expected = 12 + 4 * graphics + 10 * fbps + len(first) + sources
    if (len(blocks) != expected or len(set(blocks)) != expected or len(groups) != 1 + graphics + fbps
            or len(set(groups)) != len(groups) or set(groups).intersection(blocks)):
        raise ValueError("Unexpected group or unit population")

    program = generate(seed, sms, memory)
    _, settings, requests = program
    if len(settings) != 66 + 4 * len(groups) + 6 * expected + 28 * sources:
        raise ValueError("Wrong number of Ada settings")
    # Check tag values independently of the sweep order and low-byte
    # assumptions. Source IDs above group seven must retain bit 8.
    tags = {}
    for units, base, domain in ((sms, seed["smBase"], 4), (memory, seed["dramBase"], 30)):
        for unit in units:
            tags[(base + unit) * blockBytes + 0x128] = sourceTag("ad102", domain, *divmod(unit, 32))
    if len(set(tags.values())) != sources:
        raise ValueError("Duplicate source ID")
    for address, value, mask in settings:
        if address in tags and (value != tags.pop(address) or mask != 0xffffffff):
            raise ValueError("Incorrect source tag")
    if tags:
        raise ValueError("Missing source tag")

    position = markers = 0
    for start, count in requests:
        if (start, count) == (0, 0):
            markers += 1
        elif start != position or not 1 <= count <= 124:
            raise ValueError("Unexpected request boundary")
        position += count
    if markers != 3 or position != len(settings):
        raise ValueError("Incomplete Ada requests")
    return program


def summarize(chip, tpcs, subpartitions):
    _, settings, requests = candidate(chip, tpcs, subpartitions)
    digest = hashlib.sha256()
    for row in settings:
        digest.update(struct.pack("<III", *row))
    for batch in requests:
        digest.update(struct.pack("<II", *batch))
    sms = 2 * sum(mask.bit_count() for mask in tpcs)
    memory = sum(mask.bit_count() for mask in subpartitions)
    print(f"chip={chip} sms={sms} memory_sources={memory} settings={len(settings)} batches={len(requests)} "
          f"assumed_packets={1 + sms + memory} program_sha256={digest.hexdigest()}")


if __name__ == "__main__":
    print("synthetic_masks=1 live_verified=0")
    # Compare against the known 80-SM footprint and exercise all twelve
    # physical groups. Neither example is a discovered Ada configuration.
    summarize("AD102", [0x3e, 0x3e] + [0x3f] * 5, [3] * 6)
    summarize("AD102", [0x3f] * 12, [3] * 6)
