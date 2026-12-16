"""Verify the Windows GA102 execution and bandwidth program offline without an NVIDIA SDK."""

import argparse
import hashlib
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsPmProgram import blockBytes, encode, generate, layoutHeader, seedHeader
from windowsPmTopology import compareLayout, readLayout, verify


# Little-endian address, value and mask triples for reference settings [1263, 3842).
# The comparison below needs only this digest, without a private profile or template.
sweepDigest = "1b07534d01b6e7a1cea0b0363ab1f1400df6c6915f5263aba25ad44a334887aa"


def checkSweep(seed, sms, dram):
    digest = hashlib.sha256()
    rows = seed["constants"]["beforeMetrics"]
    for row in rows:
        digest.update(struct.pack("<III", *row))
    count = len(rows)
    # The reference visits the first SM on every TPC before the second.
    for name, units in (("sm", sorted(sms, key=lambda unit: (unit % 32 >= 8, unit))), ("dram", dram)):
        for unit in units:
            base = (seed[name + "Base"] + unit) * blockBytes
            for index, (local, value, mask) in enumerate(seed[name]):
                if index == 26:
                    value |= unit
                digest.update(struct.pack("<III", base + local, value, mask))
                count += 1
    if count != 2579 or digest.hexdigest() != sweepDigest:
        raise ValueError("Reconstructed metric sweep differs from the GA102 reference")
    return count


# All accepted numeric operations followed by the request boundaries. The UUID
# declaration in the historical private header is separate from the program.
programDigest = "05eb2c90cf9205c1e3fd3674b5e692f93e103fd14d0ba9d5113abb2d5b8dc427"


def checkProgram(program):
    _, settings, batches = program
    if len(settings) != 4084 or len(batches) != 60:
        raise ValueError("Unexpected GA102 program dimensions")
    digest = hashlib.sha256()
    for row in settings:
        digest.update(struct.pack("<III", *row))
    for batch in batches:
        digest.update(struct.pack("<II", *batch))
    if digest.hexdigest() != programDigest:
        raise ValueError("Reconstructed program differs from the GA102 reference")


def triggerTicks(frequency, nanoseconds):
    if nanoseconds != 1_000_000_000 or frequency <= 0 or frequency % 10:
        raise ValueError("Unexpected GA102 time conversion")
    return frequency // 10


def packEvent(source, mode, count, high=0):
    # The target packs four fields. Bits 12 through 18 remain clear.
    if not (0 <= source < 16 and 0 <= mode < 64 and 0 <= count < 4096 and 0 <= high < 8):
        raise ValueError("Invalid GA102 event fields")
    return (high << 29) | (source << 25) | (mode << 19) | count


# These are private build inputs. Keep the assembler and layout byte-identical
# to their existing pins, and leave the original static probe without a UUID.
headerDigests = {
    "WindowsCounterProfile.inc": "8b7bcc5e541123b5c031ef6517767180ea428f1f93997d9f1cd551633f6545f6",
    "WindowsCounterSeed.inc": "5e1b7724e70a893a5389f853e580f9115aa1fc4c37f71392b2756b7e42e0a30f",
    "WindowsCounterLayout.inc": "3ebf19ff5d8e3a39ea248fb89782ffeb02d17f923120078d4e5ba2216aa9cf2d",
}


def desktopInputs(directory, seed, program, layout):
    checkProgram(program)
    headers = {
        "WindowsCounterProfile.inc": encode(('constexpr char expectedGpu[] = "";\n', *program[1:])),
        "WindowsCounterSeed.inc": seedHeader(seed),
        "WindowsCounterLayout.inc": layoutHeader(layout),
    }
    for name, data in headers.items():
        if hashlib.sha256(data).hexdigest() != headerDigests[name]:
            raise ValueError(f"Unrecognized GA102 output {name}")
    directory.mkdir()
    for name, data in headers.items():
        with (directory / name).open("xb") as file:
            file.write(data)
    print("verified_desktop_headers=3")


# Hardware model for the one qualified pair and session mode. The source
# IDs, local registers and group geometry are GA102-specific. The existing
# assembler expands them over the actual units and splits driver requests.
full = 0xffffffff
smExecution = 0x1d
dramRead = 0x16
dramWrite = 0x17


def metricUnit(selectors, tag):
    """One SM event or two independent DRAM events, read before write."""
    if selectors not in ((smExecution,), (dramRead, dramWrite)):
        raise ValueError("Unexpected GA102 event selection")
    # Four selector banks in hardware order. Each source occupies a byte
    # of bank zero. No additional routing nibbles are needed for this pair.
    banks = (0x50, 0x40, 0x48, 0x58)
    rows = [(offset, int.from_bytes(bytes(selectors), "little") if i == 0 else 0, full)
            for i, offset in enumerate(banks)]
    rows.extend((offset, 0, full) for offset in (0xcc, 0xd0))

    # Each active input uses one control pair and one event slot. Clear
    # unused lanes too, including the last two controls without selectors.
    controls = [bank + 4 for bank in banks] + [0x60, 0x64]
    for i, offset in enumerate(controls):
        enabled = i < len(selectors)
        rows.append((offset, 0xff00 if enabled else 0, full))
        rows.append((4 * i, (2 + i) << 24 if enabled else 0, full))
    for i in range(4):
        event = packEvent(i, 1, 1) if i < len(selectors) else 0
        rows.append((0x20 + 4 * i, event, full))

    # The per-unit packet tag gains the physical slot during expansion.
    for i in range(2):
        rows.append((0x30 + 4 * i, packEvent(4 + i, 0, 0), full))
    rows.extend(((0x6c, 2, full), (0x108, 1 << 26, full), (0x128, tag, full), (0x9c, (1 << 18) | 5, full)))
    return rows


def globalPhases():
    """Global control, two stream channels and the fixed 100 ms trigger."""
    control = 0x24a620
    trigger = control + 0x74
    channels = [0x419980 + i * 0x40 for i in range(2)]
    mode = 1 << 25
    masked = (control, mode, mode)
    setup = [masked, (trigger, 0, 1), (control, mode | 6, full), (control + 0x0c, 1 << 20, full)]
    for channel in channels:
        setup.extend(((channel, 0, full), (channel + 0x24, 2, full)))

    # Each bank consists of three low/high pairs. Write all low halves
    # first, then all high halves. Clear the last three single words separately.
    def bank(offset, value):
        for half in (0, 4):
            setup.extend((control + offset + half + 8 * i, value, full) for i in range(3))

    bank(0xe0, 0)
    setup.extend((control + 0xf8 + 4 * i, 0, full) for i in range(3))
    bank(0x3c, full)
    bank(0x54, full)
    bank(0x80, 0)
    bank(0x98, full)
    setup.extend((control + 0x104 + 4 * i, 0, full) for i in range(3))

    ticks = triggerTicks(108_000_000, 1_000_000_000)
    setup.extend(((control + 0x1c, 7 << 8, full), (trigger, 0x46, full),
                  (trigger + 4, ticks, full), (trigger + 8, 0, full), (control + 0x0c, 0, full)))
    beforeUnits = [(control + 0x20, 0x40, full), (control, mode | 0xe, full)]
    # The SM route is emitted once. The DRAM route is mirrored four bytes later.
    routes = [(0x419b04, 0x80809c, 0x8080ff)]
    routes.extend((0x9a01e0 + 4 * i, 0xe1, 0xff1) for i in range(2))
    startStop = [(control, 1, full), (trigger, 1, 1), (trigger, 0, 1), (control, 0, 1)]
    cleanup = [(0x481a08 + 4 * i, 0, 0xf << 28) for i in range(2)]
    cleanup.extend((channel, 0xa204, full) for channel in channels)
    cleanup.extend((channel + 4, 0, full) for channel in channels)
    cleanup.append((0x481a48, 0x10, full))
    return dict(setup=setup, beforeUnits=beforeUnits, beforeCredits=[masked], beforeMetrics=routes,
                startStop=startStop, cleanup=cleanup)


def counterSeed():
    # Physical unit bases in 512-byte blocks. System lanes follow the
    # domain traversal, independent of the enabled graphics/memory masks.
    fixed = [0x260000 // blockBytes + lane for lane in (0, 1, 2, 13, 14, 17, 18, 20, 19, 15, 16)]
    groupBases = [base // blockBytes for base in (0x248000, 0x246000, 0x244000)]
    enable = 1 << 8
    group = [(0, 0, enable), (0, 4, 4), (0, 0, enable), (0, enable, enable)]
    common = [(offset, 0, full) for offset in (0x108, 0x110, 0x100, 0x124)]
    common.extend(((0xc8, enable, full), (0x9c, 0, full)))
    return dict(identity="", fixed=fixed, groupBases=groupBases, group=group, common=common,
                smBase=0x180000 // blockBytes, sm=metricUnit((smExecution,), 0x500),
                dramBase=0x200000 // blockBytes, dram=metricUnit((dramRead, dramWrite), 0x600),
                constants=globalPhases())


def buildReference():
    evidence = Path(__file__).resolve().parents[1] / "docs/performance"
    layout = readLayout(evidence / "windows-nvidia-layout-0.18.10.json")
    units = compareLayout(layout, verify())
    seed = counterSeed()
    checkSweep(seed, *units)
    program = generate(seed, *units)
    checkProgram(program)
    return seed, program, layout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--desktop-inputs", type=Path, help="write verified private headers to a new directory")
    args = parser.parse_args()
    try:
        seed, program, layout = buildReference()
        print(f"verified_settings={len(program[1])} verified_batches={len(program[2])}")
        if args.desktop_inputs:
            desktopInputs(args.desktop_inputs, seed, program, layout)
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
