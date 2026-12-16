"""Audit hypothetical Ada PM programs offline. Never export settings or access a device."""

import argparse
import hashlib
import json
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


def programDigest(settings, requests):
    digest = hashlib.sha256()
    for row in settings:
        digest.update(struct.pack("<III", *row))
    for batch in requests:
        digest.update(struct.pack("<II", *batch))
    return digest.hexdigest()


def summarize(chip, tpcs, subpartitions):
    _, settings, requests = candidate(chip, tpcs, subpartitions)
    sms = 2 * sum(mask.bit_count() for mask in tpcs)
    memory = sum(mask.bit_count() for mask in subpartitions)
    print(f"chip={chip} sms={sms} memory_sources={memory} settings={len(settings)} batches={len(requests)} "
          f"assumed_packets={1 + sms + memory} program_sha256={programDigest(settings, requests)}")


def layoutInputs(layout):
    """Validate the bounded output of windows_pm_layout --read-ada."""
    if not isinstance(layout, dict) or not isinstance(layout.get("chip"), str) or targets.get(layout["chip"]) != "ad102":
        raise ValueError("Expected an Ada chip identifier")

    def masks(name, count, limit):
        items = layout.get(name)
        if (not isinstance(items, list) or len(items) != count
                or any(type(x) is not int or not 0 <= x <= limit for x in items)):
            raise ValueError(f"Bad {name} masks")
        return items

    def membership(name, items):
        expected = sum(1 << i for i, mask in enumerate(items) if mask)
        if type(layout.get(name)) is not int or not expected or layout[name] != expected:
            raise ValueError(f"Inconsistent {name} membership")

    tpcs = masks("tpc", 12, 63)
    subpartitions = masks("subp", 6, 3)
    membership("gpc", tpcs)
    membership("fbp", subpartitions)
    membership("fbp", masks("fbpa", 6, 1))
    # Logical SM pairs use ordinals within each enabled group. Validate
    # their bijection before expanding the physical mask for the program.
    expected = {(g, ordinal) for g, mask in enumerate(tpcs) for ordinal in range(mask.bit_count())}
    routes = layout.get("sm")
    if not isinstance(routes, list) or len(routes) != len(expected) * 2:
        raise ValueError("Incomplete Ada route table")
    for first, second in zip(routes[::2], routes[1::2], strict=True):
        if (not isinstance(first, list) or not isinstance(second, list) or len(first) != 2 or first != second
                or any(type(x) is not int for x in first + second) or tuple(first) not in expected):
            raise ValueError("Invalid or duplicate Ada SM pair")
        expected.remove(tuple(first))
    return layout["chip"], tpcs, subpartitions


def readInputs(stream):
    data = stream.read(4097)
    if not data or len(data) > 4096:
        raise ValueError("Expected a nonempty layout of at most 4096 bytes")
    return layoutInputs(json.loads(data))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--layout", type=Path, help="read --read-ada JSON from a file or - for stdin")
    args = parser.parse_args()
    if args.layout is None:
        print("synthetic_masks=1 live_verified=0")
        # Compare against the known 80-SM footprint and exercise all twelve
        # physical groups. Neither example is a discovered Ada configuration.
        summarize("AD102", [0x3e, 0x3e] + [0x3f] * 5, [3] * 6)
        summarize("AD102", [0x3f] * 12, [3] * 6)
        return
    try:
        if str(args.layout) == "-":
            inputs = readInputs(sys.stdin.buffer)
        else:
            with args.layout.open("rb") as stream:
                inputs = readInputs(stream)
        print("layout_input=1 live_verified=0")
        summarize(*inputs)
    except (OSError, ValueError, RecursionError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
