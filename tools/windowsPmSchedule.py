"""Compare host-only CUPTI 13.4.58 schedules and audit the pinned Windows GA102 profile in memory."""

import argparse
from collections import defaultdict
from copy import deepcopy
from pathlib import Path
import re
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsPmGa102 import checkProgram, checkSweep, counterSeed, desktopInputs
from windowsPmMetrics import Fields, families, packEvent, verifyCatalog
from windowsPmProgram import blockBytes, compare, extract, generate, readProfile
from windowsPmTarget import Target
from windowsPmTopology import compareLayout, readLayout, verify


def require(condition, message="Unexpected LOPC structure"):
    if not condition:
        raise ValueError(message)


class Image:
    """Read just the observed FlatBuffers fields. Offsets in shared vtables can be negative."""

    def __init__(self, data, chip):
        require(8 <= len(data) <= 4096 and data[4:8] == b"LOPC")
        self.data = data
        self.root = self.target(0)
        self.chipId = self.field(self.root, 2, 4)
        self.name = self.pointer(self.root, 3)
        require(self.integer(self.name) == len(chip) == 5)
        require(data[self.name + 4:self.name + 10] == chip.encode("ascii") + b"\0", "Chip name mismatch")

    def integer(self, pos, size=4, signed=False):
        require(0 <= pos <= len(self.data) - size)
        return int.from_bytes(self.data[pos:pos + size], "little", signed=signed)

    def target(self, pos):
        dest = pos + self.integer(pos)
        require(pos + 4 <= dest <= len(self.data) - 4 and dest % 4 == 0)
        return dest

    def field(self, table, index, width, optional=False):
        vtable = table - self.integer(table, signed=True)
        length = self.integer(vtable, 2)
        size = self.integer(vtable + 2, 2)
        require(4 <= length <= 64 and length % 2 == 0 and vtable + length <= len(self.data))
        require(4 <= size <= len(self.data) - table)
        slot = 4 + 2 * index
        offset = self.integer(vtable + slot, 2) if slot < length else 0
        if not offset and optional:
            return None
        require(4 <= offset <= size - width)
        return table + offset

    def scalar(self, table, index, width=1):
        pos = self.field(table, index, width, optional=True)
        return self.integer(pos, width) if pos is not None else 0

    def pointer(self, table, index):
        return self.target(self.field(table, index, 4))

    def children(self, table, index, count):
        vector = self.pointer(table, index)
        require(self.integer(vector) == count)
        return [self.target(vector + 4 + 4 * i) for i in range(count)]

    def normalized(self):
        image = bytearray(self.data)
        image[self.chipId:self.chipId + 4] = bytes(4)
        image[self.name + 4:self.name + 9] = bytes(5)
        return bytes(image)

    def sections(self):
        group, = self.children(self.root, 1, 1)
        count = self.integer(self.pointer(group, 1))
        require(count in (1, 2))
        headers = self.children(group, 1, count)
        return [(self.scalar(h, 0), self.scalar(h, 1), self.pointer(h, 2)) for h in headers]

    def word(self, table, index):
        vector = self.pointer(table, index)
        require(self.integer(vector) == 4)
        return self.integer(vector + 4)

    def unit(self, domain):
        def slots(index, count):
            rows = self.children(domain, index, count)
            require([self.scalar(row, 0) for row in rows] == list(range(count)))
            return rows

        selectors = slots(1, 4)
        values = [self.word(row, 1) for row in selectors]
        values.extend(packSelectors([self.word(row, 2) for row in selectors]))
        for row in slots(2, 6):
            controls = self.word(row, 1)
            require(controls & 0xc0c0c0c0 == 0)
            values.extend((self.scalar(row, 2, 4), controls))
        for row in slots(3, 4):
            values.append(packEvent(self.scalar(row, 1), self.scalar(row, 2), self.scalar(row, 3, 4),
                                    self.scalar(row, 4)))
        return tuple(values)

    def recordVector(self, table, index, allowed):
        start = self.pointer(table, index)
        count = self.integer(start)
        require(count in allowed)
        rows = []
        for i in range(count):
            pos = start + 4 + i * 24
            require(pos + 24 <= len(self.data))
            op, address, value, mask = struct.unpack_from("<IIQQ", self.data, pos)
            require(op == 0x102 and max(value, mask) < 1 << 32)
            rows.append((address, value, mask))
        return tuple(rows)

    def fields(self):
        routes, domains, separate = (), (), ()
        for kind, tag, body in self.sections():
            if (kind, tag) == (7, 7):
                require(not separate)
                entry, = self.children(body, 0, 1)
                # Compare the two observed vectors only. The nested
                # descriptor in field 1 is outside the model.
                separate = (self.recordVector(entry, 2, (4,)), self.recordVector(entry, 3, (2,)))
                continue
            require((kind, tag) == (1, 2) and not routes)
            records = self.pointer(body, 1)
            require(self.integer(self.pointer(records, 1)) == 0)
            routes = self.recordVector(records, 0, (1, 2))
            count = self.integer(self.pointer(body, 3))
            require(1 <= count <= 3)
            units = self.children(body, 3, count)
            domains = tuple((self.scalar(unit, 0, 4), self.unit(unit)) for unit in units)
        return Fields(routes, domains, separate)

    def metricFields(self, expectedDomains, expectedRecords):
        fields = self.fields()
        require(not fields.separate and len(fields.routes) == expectedRecords)
        require([domain for domain, _ in fields.domains] == expectedDomains)
        return list(fields.routes), [dict(enumerate(words)) for _, words in fields.domains]


def observedFields(images):
    pair = images["pair"].fields()
    sm = images["sm"].fields()
    dram = images["dram"].fields()
    require(tuple(domain for domain, _ in sm.domains) == (() if sm.separate else (4, 25))
            and len(sm.routes) == (0 if sm.separate else 1), "Unexpected execution control")
    require(len(dram.routes) == len(dram.domains) == 1 and dram.domains[0][0] in (5, 30),
            "Unexpected memory control")
    # The TU memory domain sorts between the two execution domains.
    require(pair.routes == sm.routes + dram.routes and not dram.separate and sm.separate == pair.separate,
            "Metric record controls disagree")
    require(pair.domains == tuple(sorted(sm.domains + dram.domains)), "Metric domain controls disagree")
    return pair


def packSelectors(words):
    # The GA102 emitter at 0x1eb320 pairs selector groups 1/2 and 0/3.
    require(len(words) == 4 and all(0 <= word <= 0xffffffff and not word & 0xf8f8f8f8 for word in words))

    def pack(a, b):
        lanes = words[a].to_bytes(4, "little") + words[b].to_bytes(4, "little")
        return sum(lane << (4 * i) for i, lane in enumerate(lanes))

    return pack(1, 2), pack(0, 3)


def decodePair(images):
    rows, (sm, other, dram) = images["pair"].metricFields([4, 25, 30], 2)
    require(sm == other, "Execution domains disagree")
    require(images["sm"].metricFields([4, 25], 1) == (rows[:1], [sm, other]), "Execution control differs")
    require(images["dram"].metricFields([30], 1) == (rows[1:], [dram]), "DRAM control differs")
    return rows, sm, dram


def auditAda(chips, target):
    # Compare the CPU-only model with the selected host target. Both
    # reconstructions use the GA102 session choices, pending a driver trace.
    for chip in families["ad102"]:
        images = chips[chip]
        inspected = target.adaSeed(images["pair"], *decodePair(images))
        require(inspected == counterSeed(chip), f"Ada counter fields differ for {chip}")
    print(f"ada_targets={len(families['ad102'])} matching_seeds=1 live_verified=0")


def compareFields(chips):
    # Compare data fields only. A matching shape says nothing about a
    # chip's local register layout, driver requests or record decoder.
    reference = chips["GA102"]
    rows, sm, dram = decodePair(reference)
    differences = defaultdict(list)
    for name, images in chips.items():
        if len(images["pair"].data) != len(reference["pair"].data):
            continue
        records, execution, memory = decodePair(images)
        counts = (sum(x != y for x, y in zip(rows, records, strict=True)),
                  sum(execution[i] != sm[i] for i in sm), sum(memory[i] != dram[i] for i in dram))
        differences[counts].append(name)
    for (records, execution, memory), names in differences.items():
        print(f"vs_ga102_records_changed={records} sm_words_changed={execution} "
              f"dram_words_changed={memory} chips={','.join(names)}")

    read, (r,) = reference["read"].metricFields([30], 1)
    write, (w,) = reference["write"].metricFields([30], 1)
    require(read == write == rows[1:] and 0 < r[0] < 256 and 0 < w[0] < 256 and r[0] != w[0])
    require(dram[0] == r[0] | (w[0] << 8), "Read/write selectors do not explain the combined DRAM selector")
    return rows, sm, dram


def reconstruct(seed, rows, sm, dram, target=None, pair=None):
    """Overlay schedule fields on a template, or construct the metric sweep from an inspected target."""
    if target:
        records, (smBase, smRows), (dramBase, dramRows) = target.ga102(pair, rows, sm, dram)
        seed["constants"]["beforeMetrics"] = records
        seed.update(smBase=smBase, sm=smRows, dramBase=dramBase, dram=dramRows)
        return
    require(len(rows) == 2)
    seed["constants"]["beforeMetrics"][:2] = rows
    for name, values in (("sm", sm), ("dram", dram)):
        require(set(values) == set(range(22)))
        for index, value in values.items():
            local, _, mask = seed[name][index]
            seed[name][index] = local, value, mask


def audit(profile, translation, target, pair, directory=None):
    rows, sm, dram = translation
    layout = Path(__file__).resolve().parents[1] / "docs/performance/windows-nvidia-layout-0.18.10.json"
    observed = readLayout(layout)
    units = compareLayout(observed, verify())
    if target:
        # Assemble every numeric field before opening any optional reference.
        seed = dict(identity="", constants=target.globalPhases(), **target.unitPhases())
        reconstruct(seed, rows, sm, dram, target, pair)
        print(f"metric_operations={checkSweep(seed, *units)} digest_match=1")
        program = generate(seed, *units)
        checkProgram(program)
        print(f"verified_settings={len(program[1])} verified_batches={len(program[2])} template_used=0")
        if profile:
            _, settings, batches = readProfile(profile)
            compare(program, ("", settings, batches))
    else:
        reference = readProfile(profile)
        seed = extract(*reference[:2])
        reconstruct(seed, rows, sm, dram)
        program = generate(seed, *units)
        compare(program, reference)

    # Negative control. Changing only the selector to read-only should
    # affect exactly one word per memory source and leave SMs untouched.
    readOnly = dict(dram)
    readOnly[0] &= 255
    controlSeed = deepcopy(seed)
    reconstruct(controlSeed, rows, sm, readOnly, target, pair)
    control = generate(controlSeed, *units)
    changed = [a for a, b in zip(control[1], program[1], strict=True) if a != b]
    expected = [((seed["dramBase"] + unit) * blockBytes + seed["dram"][0][0], readOnly[0], seed["dram"][0][2])
                for unit in units[1]]
    require(changed == expected, "Read-only selector did not isolate the memory sources")
    print(f"read_only_changes={len(changed)}")
    if directory:
        desktopInputs(directory, seed, program, observed)
    if not profile:
        return
    print(f"ga102_image_records={len(rows)} unit_words={len(sm)}/{len(dram)} "
          f"nonzero={sum(map(bool, sm.values()))}/{sum(map(bool, dram.values()))} "
          f"settings_matched={len(program[1])} batches_matched={len(program[2])}")


def catalog(output):
    chips = defaultdict(dict)
    for line in output.splitlines():
        if not line.startswith(b"image "):
            continue
        _, chip, variant, encoded = line.decode("ascii").split()
        require(re.fullmatch("[A-Z0-9]{5}", chip) and len(encoded) <= 8192)
        require(variant in {"pair", "reverse", "sm", "dram", "read", "write"}, "Unknown metric combination")
        require(variant not in chips[chip] and len(chips) <= 128, "Duplicate image or oversized catalog")
        chips[chip][variant] = Image(bytes.fromhex(encoded), chip)
    summary = re.fullmatch(rb"chips=(\d+) single_pass=(\d+) distinct=(\d+)", output.strip().split(b"\n")[-1])
    require(summary and int(summary[2]) == len(chips) and "GA102" in chips, "Incomplete SDK catalog")
    for chip, images in chips.items():
        expected = {"pair", "reverse", "sm", "dram"}
        if chip == "GA102":
            expected.update(("read", "write"))
        require(images.keys() == expected, f"Incomplete controls for {chip}")
        require(images["pair"].data == images["reverse"].data, f"Order matters on {chip}")

        def tags(variant):
            return [(kind, tag) for kind, tag, _ in images[variant].sections()]

        require(tags("dram") == [(1, 2)] and tags("sm") in ([(1, 2)], [(7, 7)]))
        require(tags("pair") == sorted(set(tags("dram") + tags("sm"))), f"Section mismatch on {chip}")
    return chips


def report(chips):
    for variant in ("pair", "sm", "dram"):
        groups = defaultdict(list)
        for chip, images in chips.items():
            groups[images[variant].normalized()].append(chip)
        print(f"variant={variant} chips={len(chips)} groups={len(groups)}")
        if variant == "pair":
            for data, names in groups.items():
                sections = chips[names[0]][variant].sections()
                tags = ",".join(f"{kind}/{tag}" for kind, tag, _ in sections)
                print(f"bytes={len(data)} sections={tags} chips={','.join(names)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path, help="procglass_windows_pm_support.exe with its matching SDK on PATH")
    parser.add_argument("--profile", type=Path, help="compare privately with the approved GA102 capture")
    parser.add_argument("--nvperf-host", type=Path, help="inspect the pinned 13.4.58 nvperf_host.dll as data")
    parser.add_argument("--desktop-inputs", type=Path, help="write verified private headers to a new directory")
    args = parser.parse_args()
    if args.desktop_inputs and not args.nvperf_host:
        parser.error("--desktop-inputs requires --nvperf-host")
    try:
        target = Target(args.nvperf_host) if args.nvperf_host else None
        # The probe caps the catalog at 128 chips and each of the six possible images at 4 KiB.
        result = subprocess.run([args.probe.resolve(), "--catalog-images"], stdout=subprocess.PIPE,
                                check=True, timeout=60)
        chips = catalog(result.stdout)
        report(chips)
        if target:
            names = target.report(chips)
            verifyCatalog({chip: (names[chip], observedFields(images)) for chip, images in chips.items()})
            print(f"metric_model_chips={len(chips)} sdk_match=1")
            auditAda(chips, target)
        translation = compareFields(chips)
        print("ga102_metric_controls=match")
        if args.profile or target:
            audit(args.profile, translation, target, chips["GA102"]["pair"], args.desktop_inputs)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
