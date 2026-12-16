"""Rebuild the pinned GA102 profile offline. Both intermediate and output files are private."""

import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsPmTopology import compareLayout, profileDigest, readLayout, readProfile, verify

blockBytes = 512


def extract(identity, settings):
    """Keep exemplars and fixed driver operations, without an active unit list or batch table."""
    blocks = defaultdict(list)
    for address, value, mask in settings:
        block, local = divmod(address, blockBytes)
        blocks[block].append((local, value, mask))

    measured = defaultdict(list)
    for block, rows in blocks.items():
        if len(rows) == 34:
            measured[block & ~255].append(block)
    smBase, dramBase = sorted(measured, key=lambda base: len(measured[base]), reverse=True)

    def metric(base):
        rows = blocks[measured[base][0]][5:33]
        local, value, mask = rows[26]
        rows[26] = local, value & ~255, mask
        return rows

    # Preserve the order of the eleven fixed blocks outside both unit families.
    fixed = [b for b, rows in blocks.items() if len(rows) == 6 and (b & ~255) not in measured]
    groups = [b for b, rows in blocks.items() if len(rows) == 4]
    globalsOnly = [row for row in settings if len(blocks[row[0] // blockBytes]) not in (4, 6, 34)]
    if (len(measured[smBase]), len(measured[dramBase]), len(fixed), len(groups), len(globalsOnly)) != (
            80, 12, 11, 14, 66):
        raise ValueError("Unexpected block populations")
    # Fixed operations between sweeps. Retain no start indices or batch lengths.
    constants = dict(setup=globalsOnly[:49], beforeUnits=globalsOnly[49:51], beforeCredits=globalsOnly[51:52],
                     beforeMetrics=globalsOnly[52:55], startStop=globalsOnly[55:59], cleanup=globalsOnly[59:])
    return dict(identity=identity, smBase=smBase, dramBase=dramBase, sm=metric(smBase), dram=metric(dramBase),
                common=blocks[fixed[0]], fixed=fixed, group=blocks[groups[0]],
                groupBases=[groups[0], groups[1], groups[7]], constants=constants)


def unitOrder(seed, sms, dram):
    """Return all setup/reset blocks and the measured subset in driver order."""
    graphics, memory = seed["smBase"], seed["dramBase"]
    fixed = seed["fixed"]
    gpcs = sorted({unit // 32 for unit in sms})
    fbps = sorted({unit // 32 for unit in dram})
    first = [unit for unit in sms if unit % 32 < 8]
    second = [unit for unit in sms if unit % 32 >= 8]
    if second != [unit + 6 for unit in first]:
        raise ValueError("Unpaired SM slots")

    def slots(base, groups, lanes):
        return [base + group * 32 + lane for group in groups for lane in lanes]

    # The two SM halves are separate sweeps. A third sweep visits one
    # auxiliary block per enabled TPC, skipping disabled physical slots.
    blocks = slots(graphics, gpcs, [0]) + slots(graphics, gpcs, [1])
    blocks.extend(graphics + unit for unit in first)
    # The last three system blocks belong to domains 28, 31 and 32.
    # Domain 10 has a different width on Ada, shifting this split.
    blocks += slots(memory, fbps, [0]) + slots(graphics, gpcs, [20, 21]) + fixed[:-3]
    blocks.extend(graphics + unit for unit in second)
    blocks.extend(graphics + unit + 12 for unit in first)
    blocks += slots(memory, fbps, range(4, 12)) + fixed[-3:-2] + slots(memory, fbps, [1])
    blocks.extend(memory + unit for unit in dram)
    blocks += fixed[-2:]
    system, fb, gr = seed["groupBases"]
    groups = [system] + [fb + i for i in fbps] + [gr + i for i in gpcs]
    return blocks, groups, first + second


def generate(seed, sms, dram):
    blocks, groups, orderedSms = unitOrder(seed, sms, dram)
    constants = {name: [tuple(row) for row in rows] for name, rows in seed["constants"].items()}
    settings, batches = [], []

    def emit(rows):
        if not rows:
            batches.append((0, 0))  # Credit marker, no register operations.
            return
        # The observed driver splits each phase into pages of 1,024 operations,
        # then requests of at most 124, including the short end of each page.
        for start in range(0, len(rows), 1024):
            page = rows[start:start + 1024]
            for offset in range(0, len(page), 124):
                chunk = page[offset:offset + 124]
                batches.append((len(settings), len(chunk)))
                settings.extend(chunk)

    def sweep(index):
        local, value, mask = seed["group"][index]
        emit([(block * blockBytes + local, value, mask) for block in groups])

    def common(rows):
        emit([(block * blockBytes + local, value, mask)
              for block in blocks for local, value, mask in rows])

    sweep(0)
    emit([])
    pos = 0
    for length in (1, 1, 1, 1, 4, 33, 3, 1, 1, 3):
        emit(constants["setup"][pos:pos + length])
        pos += length
    sweep(1)
    emit(constants["beforeUnits"])
    common(seed["common"][:5])
    sweep(2)
    emit([])
    emit(constants["beforeCredits"])
    sweep(3)
    emit([])

    program = constants["beforeMetrics"]
    for name, units in (("sm", orderedSms), ("dram", dram)):
        for unit in units:
            base = (seed[name + "Base"] + unit) * blockBytes
            for i, (local, value, mask) in enumerate(seed[name]):
                program.append((base + local, value | unit if i == 26 else value, mask))
    emit(program)
    for row in constants["startStop"]:  # Two start and two stop requests.
        emit([row])
    common(seed["common"][5:])
    emit(constants["cleanup"])
    return seed["identity"], settings, batches


# Canonical encoding pins both the fixed operations and the original identity.
# Only the already approved header may leave the offline generator.
seedDigest = "8ef38bb6c815ae34981ba4a5019b4231ee1e9cf847328bc57438b454d7c0cd94"


def encode(program):
    identity, settings, batches = program
    lines = [identity, "constexpr Setting settings[] = {\n"]
    lines.extend("{0x%x,0x%x,0x%x},\n" % row for row in settings)
    lines.append("};\nconstexpr Batch batches[] = {\n")
    lines.extend("{%u,%u},\n" % batch for batch in batches)
    lines.append("};\n")
    return "".join(lines).encode("ascii")


def compare(program, reference):
    if program[0] != reference[0]:
        raise ValueError("Board identity mismatch")
    for kind, actual, expected in zip(("setting", "batch"), program[1:], reference[1:], strict=True):
        if len(actual) != len(expected):
            raise ValueError(f"Different {kind} count")
        for i, (row, original) in enumerate(zip(actual, expected)):
            if row != original:
                raise ValueError(f"Different {kind} at index {i}")


def checkSeed(data):
    if hashlib.sha256(data).hexdigest() != seedDigest:
        raise ValueError("Expected the pinned GA102 template")


def layoutHeader(layout):
    """Emit the same read-only masks and logical routes used for generation."""
    def array(values):
        return "{" + ",".join(str(value) for value in values) + "}"

    routes = array(array(pair) for pair in layout["sm"])
    fields = [layout["gpc"], layout["fbp"], len(layout["sm"]), array(layout["tpc"]),
              array(layout["fbpa"]), array(layout["subp"]), array([routes])]
    return ("inline constexpr Layout expectedLayout" + array(fields) + ";\n").encode("ascii")


def seedHeader(seed):
    """Expose just the fixed operations and exemplars to the native assembler."""
    lines = []
    for key in ("smBase", "dramBase"):
        lines.append(f"constexpr Word {key} = {seed[key]};")
    for key in ("fixed", "groupBases"):
        lines.append("constexpr Word %s[] = {%s};" % (key, ",".join(map(str, seed[key]))))
    for key in ("common", "group", "sm", "dram", "setup", "beforeUnits", "beforeCredits",
                "beforeMetrics", "startStop", "cleanup"):
        rows = seed[key] if key in seed else seed["constants"][key]
        lines.append("constexpr Setting %s[] = {" % key)
        lines.extend("{%u,%u,%u}," % tuple(row) for row in rows)
        lines.append("};")
    return ("\n".join(lines) + "\n").encode("ascii")


def rebuild(template, layout, reference=None, layoutHeaderPath=None, seedHeaderPath=None):
    with template.open("rb") as file:
        data = file.read(4097)
    checkSeed(data)
    observed = readLayout(layout)
    units = compareLayout(observed, verify())
    seed = json.loads(data)
    program = generate(seed, *units)
    if reference is not None:
        compare(program, readProfile(reference))
    output = encode(program)
    if hashlib.sha256(output).hexdigest() != profileDigest:
        raise ValueError("Generated bytes differ from the approved header")
    if reference is not None:
        _, settings, batches = program
        print(f"settings_matched={len(settings)} batches_matched={len(batches)}")
    if layoutHeaderPath is not None:
        with layoutHeaderPath.open("xb") as file:
            file.write(layoutHeader(observed))
    if seedHeaderPath is not None:
        with seedHeaderPath.open("xb") as file:
            file.write(seedHeader(seed))
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    split = commands.add_parser("extract", help="derive a private template from the approved header")
    split.add_argument("profile", type=Path)
    split.add_argument("output", type=Path)
    build = commands.add_parser("generate", help="rebuild and check the approved header without using a driver")
    build.add_argument("template", type=Path)
    build.add_argument("layout", type=Path)
    build.add_argument("output", type=Path)
    build.add_argument("--compare", type=Path, help="also check every field against the approved header")
    build.add_argument("--layout-header", type=Path, help="emit the corresponding C++ layout for the desktop")
    build.add_argument("--seed-header", type=Path, help="emit the compact native generator inputs")
    args = parser.parse_args()
    try:
        if args.action == "extract":
            identity, settings, _ = readProfile(args.profile)
            seed = extract(identity, settings)
            data = json.dumps(seed, separators=(",", ":"), sort_keys=True).encode("ascii")
            checkSeed(data)
        else:
            data = rebuild(args.template, args.layout, args.compare, args.layout_header, args.seed_header)
        with args.output.open("xb") as file:
            file.write(data)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(f"private_bytes={len(data)} digest_match=1")


if __name__ == "__main__":
    main()
