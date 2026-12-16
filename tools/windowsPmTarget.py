"""Read the pinned NVPerf x64 target tables as data for windowsPmSchedule. Never load the DLL."""

from collections import defaultdict
import hashlib
import re
import struct

from windowsPmProgram import blockBytes


# All RVAs, instruction operands and layout assumptions below belong to this exact build.
hostDigest = "afea6b6775b74078cc7f2d2ce862ba294987725c9fa21677d4f997f7532eacba"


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


def metricOffsets(table, tail):
    """The two six-element tables are traversed together, with one operation from each."""
    pairs = [table[i] for j in range(6) for i in (4 + j, 12 + j)]
    offsets = [*table[:4], *table[10:12], *pairs, *table[18:22], *tail]
    if len(set(offsets)) != 28 or len(offsets) != 28 or any(x % 4 or not 0 <= x < blockBytes for x in offsets):
        raise ValueError("Unexpected local metric offsets")
    return offsets


class Target:
    def __init__(self, path):
        with path.open("rb") as file:
            self.data = file.read(32 * 1024 * 1024 + 1)
        if hashlib.sha256(self.data).hexdigest() != hostDigest:
            raise ValueError("Expected the pinned Windows x64 CUPTI 13.4.58 nvperf_host.dll")

    def read(self, rva, fmt="I"):
        # Section RVA minus raw offset in this PE. No general PE parsing or disassembly.
        for first, last, delta in ((0x1000, 0x385000, 0xc00), (0x385000, 0x1dab000, 0x1200),
                                   (0x1dab000, 0x1ddca00, 0x1800)):
            if first <= rva and rva + struct.calcsize("<" + fmt) <= last:
                return struct.unpack_from("<" + fmt, self.data, rva - delta)[0]
        raise ValueError("Target reference outside inspected sections")

    def relative(self, displacement):
        return displacement + 4 + self.read(displacement, "i")

    def pointer(self, rva):
        return self.read(rva, "Q") - 0x180000000

    def dispatch(self, code):
        # Follow the chip switch, target-constructor switch, then the MSVC
        # complete object locator. Names are read from RTTI, not guessed from the SKU.
        if not 0x140 <= code <= 0x1c0:
            raise ValueError("Unknown chip code")
        case = self.read(0x33b038 + code - 0x140, "B")
        entry = self.read(0x33aff8 + 4 * case)
        if self.read(entry, "B") != 0xb8:
            raise ValueError("Unmapped chip code")
        family = self.read(entry + 1)
        if not 1 <= family <= 16 or family == 8:
            raise ValueError("Unsupported target family")
        branch = self.read(0x1db9a8 + 4 * (family - 1))
        constructor = self.relative(branch + 13)
        instance = self.relative(constructor + 0xcc)
        methods = self.pointer(instance)
        locator = self.pointer(methods - 8)
        descriptor = self.read(locator + 12)
        name = self.read(descriptor + 16, "48s")
        match = re.match(rb"\.\?AUTargetMicroPassHwpmHal_([a-z0-9]+)@", name)
        if not match:
            raise ValueError("Unexpected target class")
        return match[1].decode("ascii"), tuple(self.pointer(methods + 8 * i) for i in range(21))

    def report(self, chips):
        groups = defaultdict(list)
        methods = {}
        for chip, images in chips.items():
            pair = images["pair"]
            name, slots = self.dispatch(pair.integer(pair.chipId))
            groups[name].append(chip)
            methods[chip] = slots
        print(f"hwpm_targets={len(groups)}")
        for name, members in groups.items():
            print(f"target={name} chips={','.join(members)}")
        if "AD102" in methods:
            different = sum(a != b for a, b in zip(methods["GA102"], methods["AD102"], strict=True))
            sameOffsets = self.read(0x1d103a8, "88s") == self.read(0x1d10bc8, "88s")
            sameSmTag = self.read(0x1dca69, "B") == self.read(0x1f2476, "B")
            print(f"ga102_ad102_method_entries_changed={different} "
                  f"same_offset_table={int(sameOffsets)} same_sm_tag_prefix={int(sameSmTag)}")

    def ga102(self, pair, rows, sm, dram):
        """Reconstruct only the metric sweep for the recorded single-pass session."""
        name, methods = self.dispatch(pair.integer(pair.chipId))
        if name != "ga102" or len(rows) != 2 or rows[1][0] != self.read(0x1e6015):
            raise ValueError("Expected the GA102 execution and DRAM records")
        # Slot 14 appends the DRAM operation twice, replacing only the address.
        records = [*rows, (self.read(0x1e6239), *rows[1][1:])]
        # Slots 10 and 11 consume a local-offset table and six LEA displacements.
        table = [self.read(0x1d103a8 + 4 * i) for i in range(22)]
        tail = [self.read(p + 4, "B") for p in (0x1eb807, 0x1eb81e, 0x1eb83f)]
        tail.extend(self.read(p + 3) for p in (0x1e504d, 0x1e5066, 0x1e50eb))
        offsets = metricOffsets(table, tail)
        mask = self.read(0x1ddd33)
        layout = self.relative(methods[6] + 3)

        def unit(words, index, tag):
            base = self.read(layout + 4 * index)
            stride = self.read(layout + 4 * (index + 5))
            group = self.read(layout + 4 * (index + 9))
            if base % blockBytes or stride != blockBytes or group != 32 * stride:
                raise ValueError("Incompatible GA102 unit addressing")
            # Slot 8 supplies the tag prefix. generate() fills in the active slot.
            # The final word assumes the reference session's zero mode flag.
            tagPrefix = self.read(tag + 3, "B") << 5
            modeBits = self.read(0x1e50f5, "B") << self.read(0x1e50fd, "B")
            values = [words[i] for i in range(22)]
            values.extend((self.read(0x1eb80e), self.read(0x1eb825), self.read(methods[5] + 1, "B"),
                           self.read(0x1e5046), tagPrefix, modeBits | self.read(0x1e5104, "B")))
            return base // blockBytes, [(a, v, mask) for a, v in zip(offsets, values, strict=True)]

        return records, unit(sm, 1, 0x1dca66), unit(dram, 2, 0x1dca7d)

    def unitPhases(self):
        """Setup/reset for all enabled units, including the fixed system domains."""
        read = self.read
        system = read(0x1dc85e8) // blockBytes
        # The GA102 domain switch at 0x1e9630 emits a zero, a one, then
        # immediate lane indices for these single-instance system domains.
        domains = (11, 12, 13, 14, 15, 16, 28, 31, 32)
        lanes = [0, 1, *(read(read(0x1e98c4 + 4 * (d - 1)) + 11, "B") for d in domains)]
        fixed = [system + lane for lane in lanes]
        # Five address displacements in the setup loop and one in the reset loop.
        offsets = (0x1e3262, 0x1e327b, 0x1e3293, 0x1e32a8, 0x1e32c0, 0x20974e)
        common = [(read(pos), read(0x1e32c6) if i == 4 else 0, read(0x1ddd33))
                  for i, pos in enumerate(offsets)]
        # System, memory groups, then graphics groups. Each sweep writes
        # the same local word, with two distinct control masks.
        bases = [read(pos) // blockBytes for pos in (0x1e92ee, 0x1e930d, 0x1e93aa)]
        enable = read(0x1e92e5)
        group = [(0, 0, enable), (0, read(0x1e774a), read(0x1e7751)),
                 (0, 0, enable), (0, enable, enable)]
        return dict(fixed=fixed, common=common, groupBases=bases, group=group)

    def globalPhases(self):
        """Follow the reference PM session branches, omitting the two rejected optional requests."""
        read = self.read
        full = read(0x1ddd33)
        control = read(0x1e756e)
        trigger = read(0x1e6c8b)
        bit = read(0x1e6c93)
        masked = (control, read(0x1e7576), read(0x1e757e))
        setup = [masked, (trigger, 0, bit), (read(0x1e6d7a), read(0x1e6d74), full),
                 (read(0x1e6e29), read(0x1e6e23), full)]

        # Two channels. Cleanup reuses the same stride.
        stride = read(0x20f8f3, "B")
        for i in range(2):
            setup.extend(((read(0x210be7) + i * stride, 0, full),
                          (read(0x20f7fb) + i * stride, read(0x20f89c), full)))

        # The reference takes the two-channel branch of the unrolled
        # clear/set sequence at 0x1eac30. Steps are instruction lengths.
        def fill(first, step, count, value):
            setup.extend((read(first + i * step), value, full) for i in range(count))

        fill(0x1eac55, 23, 2, 0)
        fill(0x1eac87, 24, 7, 0)
        fill(0x1ead32, 27, 12, full)
        fill(0x1eae7d, 24, 6, 0)
        fill(0x1eaf10, 27, 5, full)
        setup.append((read(0x1eb0c0), full, full))
        fill(0x1ea9db, 24, 3, 0)

        # 0x1c3f80 selects the GA102 reference frequency. Use the
        # observed trigger selection for this session. Keep the 100 ms interval exact.
        ticks = triggerTicks(read(0x1c3f9c), read(0x38d7f8, "d"))
        setup.extend(((read(0x1eaa3c), read(0x1eaa36), full),
                      (trigger, 1 + read(0x1eaaa5, "B"), full),
                      (read(0x1eaae6), ticks, full), (read(0x1eaafe), 0, full),
                      (read(0x1e7711), 0, full)))
        beforeUnits = [(read(0x1eab46), read(0x1eab35), full), (control, read(0x1eab5b), full)]
        startStop = [(control, read(0x1e7006), full), (trigger, bit, bit),
                     (trigger, 0, bit), (control, 0, bit)]
        # Reset both channels with the flag enabled in the reference session.
        restore = read(0x210bd5) | read(0x210bcb, "B")
        cleanup = [(read(pos), 0, read(0x20d930)) for pos in (0x20d93f, 0x20d9b6)]
        cleanup.extend((read(0x210be7) + i * stride, restore, full) for i in range(2))
        cleanup.extend((read(0x210c91) + i * stride, 0, full) for i in range(2))
        cleanup.append((read(0x20fb1b), read(0x20fb0f), full))
        return dict(setup=setup, beforeUnits=beforeUnits, beforeCredits=[masked], startStop=startStop, cleanup=cleanup)
