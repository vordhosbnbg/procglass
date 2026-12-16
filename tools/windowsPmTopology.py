"""Replay SM identification pulses and optionally audit the pinned Windows profile offline."""

import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import sys
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsPmPackets import (decode, directStart, dramTags, mapClocks, packet, smTags,
                              triggerBytes, verifyStream)

archive = Path(__file__).resolve().parents[1] / "docs/performance/windows-nvidia-topology-0.18.8.zip"


def identify(phases, reverse):
    """Match one pulse code per SM and check it against an independent permutation."""
    if len(phases) != 28 or any(row.keys() != smTags for row in phases):
        raise ValueError("Incomplete SM observations")
    if reverse:
        phases = phases[:14][::-1] + phases[14:][::-1]
    multiplier, offset = (53, 91) if reverse else (37, 17)
    mapping = {}
    ratios = []
    for tag in sorted(smTags):
        code = 0
        for bit in range(14):
            low, high = phases[2 * bit][tag], phases[2 * bit + 1][tag]
            if min(low, high) < 0 or max(low, high) < 2 * max(1, min(low, high)):
                raise ValueError("Ambiguous pulse")
            ratios.append(max(low, high) / max(1, min(low, high)))
            code |= (high > low) << bit
        sm = code & 127
        if code >> 7 != (multiplier * sm + offset) % 128:
            raise ValueError("Check pulses disagree with SM identity")
        mapping[tag & 255] = sm
    if set(mapping.values()) != set(range(80)):
        raise ValueError("Expected a one-to-one SM mapping")
    return mapping, min(ratios)


def replay(raw, pm, clock, worker, reverse):
    triggers = decode(raw, 101)
    verifyStream(triggers, clock, pm)
    luid, hz, origin = directStart(pm)
    if (worker["luid"], worker["hz"], worker["origin"]) != (luid, hz, origin):
        raise ValueError("Different worker or clock")
    ends = mapClocks(triggers, clock, dict(luid=str(luid), qpc_hz=hz))
    phases = []
    for i, (start, launches, observed) in enumerate(worker["pulses"]):
        if (start != origin + 1_000_000_000 + i * 300_000_000 or observed != 80 or len(launches) != 60):
            raise ValueError("Unexpected pulse schedule")
        previous = start
        for begin, end in launches:
            if not previous <= begin < end <= start + 300_000_000:
                raise ValueError("Overlapping or late launch")
            previous = end
        # Pick the complete middle trigger using measured GPU edges. Leave
        # at least 45 ms on each side so phase transitions cannot dominate.
        index, = [j for j in range(1, len(ends))
                  if start + 45_000_000 <= ends[j-1] and ends[j] <= start + 255_000_000]
        left, right = ends[index-1], ends[index]
        inside = [(a, b) for a, b in launches if a < right and b > left]
        if len(inside) != 20 or inside[0][0] < left or inside[-1][1] > right:
            raise ValueError("Expected 20 complete launches per scored interval")
        data = raw[index * triggerBytes:(index + 1) * triggerBytes]
        phases.append({p[1] >> 8: p[2] * 128 for p in packet.iter_unpack(data) if p[1] >> 8 in smTags})
    return identify(phases, reverse)


def audit(settings, mapping):
    """Check structure only. Never output program data or generate settings."""
    blocks = defaultdict(list)
    for address, value, mask in settings:
        block, local = divmod(address, 512)
        blocks[block].append((local, value, mask))
    # In the recorded profile one value per 34-operation block encodes
    # the packet ID. Normalize only that byte, preserving local order.
    templates = defaultdict(set)
    common = Counter()
    for block, rows in blocks.items():
        if len(rows) == 6:
            common[tuple(rows)] += 1
        if len(rows) != 34:
            continue
        local, value, mask = rows[31]
        unit = block & 255
        if value & 255 != unit:
            raise ValueError("Profile unit ID does not match its block")
        rows[31] = local, value & ~255, mask
        ids = templates[tuple(rows)]
        if unit in ids:
            raise ValueError("Duplicate unit in template")
        ids.add(unit)
    expected = [set(mapping), {tag & 255 for tag in dramTags}]
    if (len(templates) != 2 or any(ids not in templates.values() for ids in expected)
            or list(common.values()) != [139] or len(settings) != 4084):
        raise ValueError("Profile layout differs from the two recorded templates")
    return 34 * sum(map(len, expected)), 6 * sum(common.values())


def auditProfile(path, mapping):
    with path.open("rb") as file:
        data = file.read(150001)
    if hashlib.sha256(data).hexdigest() != "92faa2112e60ea17c2b59ac79e7771b2d936fdb1db920fddba83dd92dd5bab0a":
        raise ValueError("Expected the pinned Windows 616.64 profile")
    table = data.split(b"constexpr Setting settings[]")[1].split(b"constexpr Batch batches[]")[0]
    settings = [tuple(int(field, 16) for field in row)
                for row in re.findall(rb"\{(0x\w+),(0x\w+),(0x\w+)\}", table)]
    units, common = audit(settings, mapping)
    print(f"unit_settings={units} repeated_settings={common} other_settings={len(settings)-units-common}")


def verify():
    results = []
    with ZipFile(archive) as logs:
        for name in ("a", "b"):
            mapping, ratio = replay(logs.read(name + ".bin"), logs.read(name + ".log").decode(),
                                    logs.read(name + "-d3d.log").decode(), json.loads(logs.read(name + ".json")),
                                    name == "b")
            print(f"run={name} sms={len(mapping)} min_pulse_ratio={ratio:.2f}")
            results.append(mapping)
    if results[0] != results[1]:
        raise ValueError("The two sessions disagree")
    return results[0]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", type=Path, help="optionally compare the local profile without loading a driver")
    args = parser.parse_args()
    measured = verify()
    if args.profile:
        auditProfile(args.profile, measured)
