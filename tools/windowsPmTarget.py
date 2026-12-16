"""Read the pinned NVPerf x64 target tables as data for windowsPmSchedule. Never load the DLL."""

from collections import defaultdict
import hashlib
import re
import struct

from windowsPmGa102 import triggerTicks
from windowsPmMetrics import sourceTag
from windowsPmProgram import blockBytes


# All RVAs, instruction operands and layout assumptions below belong to this exact build.
hostDigest = "afea6b6775b74078cc7f2d2ce862ba294987725c9fa21677d4f997f7532eacba"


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

    def family(self, code):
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
        return family

    def dispatch(self, code):
        family = self.family(code)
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

    def checkTags(self, family, method):
        # The two slot-8 branches encode group and lane using masks,
        # a group prefix and a shift. Compare every representable ID.
        checked = 0
        starts = {"ga102": (0x2e, 0x45), "ad102": (0x2b, 0x42)}
        for domain, offset in zip((4, 30), starts[family], strict=True):
            groupMask, laneMask, prefix, shift = (self.read(method + offset + i, "B") for i in (3, 7, 11, 15))
            if groupMask not in (7, 15) or laneMask != 31 or shift != 5:
                raise ValueError("Unexpected source geometry")
            for group in range(groupMask + 1):
                for lane in range(laneMask + 1):
                    expected = ((prefix | group) << shift) | lane
                    if sourceTag(family, domain, group, lane) != expected:
                        raise ValueError("Unexpected source tag")
                    checked += 1
        return checked

    def report(self, chips):
        groups = defaultdict(list)
        methods = {}
        names = {}
        for chip, images in chips.items():
            pair = images["pair"]
            name, slots = self.dispatch(pair.integer(pair.chipId))
            names[chip] = name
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

        checked = 0
        for family in ("ga102", "ad102"):
            encoders = {methods[chip][8] for chip in groups[family]}
            if len(encoders) != 1:
                raise ValueError("Expected one source encoder per target")
            checked += self.checkTags(family, encoders.pop())
        print(f"source_tag_encodings_checked={checked}")
        return names

    def ga102(self, pair, rows, sm, dram):
        """Reconstruct only the metric sweep for the recorded single-pass session."""
        name, methods = self.dispatch(pair.integer(pair.chipId))
        if name != "ga102" or len(rows) != 2 or rows[1][0] != self.read(0x1e6015):
            raise ValueError("Expected the GA102 execution and DRAM records")
        # Slot 14 appends the DRAM operation twice, replacing only the address.
        records = [*rows, (self.read(0x1e6239), *rows[1][1:])]
        return records, *self.metricUnits(methods, sm, dram, 0x36, 0x4d)

    def metricUnits(self, methods, sm, dram, graphicsTag, memoryTag):
        # The two slot-10 emitters have identical instruction lengths and
        # different local-offset tables. Both targets share slot 11.
        emitter = self.relative(methods[10] + 0x2a)
        base = self.relative(emitter + 0x3a)
        table = [self.read(base + 4 * i) for i in range(22)]
        tail = [self.read(emitter + p + 4, "B") for p in (0x627, 0x63e, 0x65f)]
        tail.extend(self.read(p + 3) for p in (0x1e504d, 0x1e5066, 0x1e50eb))
        offsets = metricOffsets(table, tail)
        mask = self.read(0x1ddd33)
        layout = self.relative(methods[6] + 3)

        def unit(words, index, tag):
            base = self.read(layout + 4 * index)
            stride = self.read(layout + 4 * (index + 5))
            group = self.read(layout + 4 * (index + 9))
            if base % blockBytes or stride != blockBytes or group != 32 * stride:
                raise ValueError("Incompatible unit addressing")
            # Slot 8 supplies the tag prefix. generate() fills in the active slot.
            # The final word assumes the reference session's zero mode flag.
            tagPrefix = self.read(tag + 3, "B") << 5
            modeBits = self.read(0x1e50f5, "B") << self.read(0x1e50fd, "B")
            values = [words[i] for i in range(22)]
            values.extend((self.read(emitter + 0x62e), self.read(emitter + 0x645), self.read(methods[5] + 1, "B"),
                           self.read(0x1e5046), tagPrefix, modeBits | self.read(0x1e5104, "B")))
            return base // blockBytes, [(a, v, mask) for a, v in zip(offsets, values, strict=True)]

        return unit(sm, 1, methods[8] + graphicsTag), unit(dram, 2, methods[8] + memoryTag)

    def adaPhases(self, code, methods):
        """Check the periodic constructor before sharing any GA102 phase logic."""
        read = self.read
        family = self.family(code)
        # Second dispatcher at 0x1db9f0 selects a different constructor from
        # the generic target switch. Each installs 33 callback addresses.
        if (family != read(0x1dbad7, "B") or family in (read(0x1c3f90, "B"), read(0x1c3f95, "B"))):
            raise ValueError("Unexpected Ada target or reference clock")
        ampere = self.relative(0x1dba96)
        ada = self.relative(0x1dbae7)
        if self.pointer(self.relative(ada + 0xcc)) != self.pointer(self.relative(0x1f2da0 + 0xcc)):
            raise ValueError("Periodic and metric targets differ")

        def callbacks(constructor):
            return {i: self.relative(constructor + i + 3) for i in (0x15d, *range(0x176, 0x329, 14))}

        old, new = callbacks(ampere), callbacks(ada)
        changed = {i for i in old if old[i] != new[i]}
        # Two tag helpers and the group-disable wrapper. The latter makes
        # the same group call and additionally clears the local cursor.
        if (changed != {0x248, 0x2d4, 0x2e2} or new[0x192] != 0x1ea970 or new[0x210] != 0x209860
                or self.relative(new[0x248] + 0x1f) != self.relative(old[0x248] + 0x15)):
            raise ValueError("Unexpected Ada session callbacks")

        # Slot 1, cases 8 and 10 followed by the single-lane domains.
        # Case 10 passes DL (3) as the count in BL. Case 11 is absent.
        jump = read(methods[1] + 0x4a)

        def case(domain):
            return read(jump + 4 * (domain - 1))

        if (case(11) != case(3) or read(case(8) + 9, "3s") != b"\x45\x32\xc0"
                or read(case(10) + 9, "3s") != b"\x0f\xb6\xda"):
            raise ValueError("Unexpected Ada system domain switch")
        start = read(case(10) + 2, "B")
        count = read(case(10) + 4, "B")
        lanes = [0, *range(start, start + count)]
        lanes.extend(read(case(d) + 11, "B") for d in (12, 13, 14, 15, 16, 28, 31, 32))
        if (read(case(25) + 4, "B"), read(case(26) + 4, "B"), read(case(30) + 4, "B")) != (8, 14, 2):
            raise ValueError("Unexpected Ada SM or memory lanes")
        return self.commonPhases(read(self.relative(methods[6] + 3)) // blockBytes, lanes)

    def adaSeed(self, pair, rows, sm, dram):
        code = pair.integer(pair.chipId)
        name, methods = self.dispatch(code)
        if (name != "ad102" or len(rows) != 2 or rows[1][0] != self.read(methods[14] + 14)
                or methods[11] != 0x1e5010):
            raise ValueError("Expected the Ada execution and DRAM target")
        phases = self.adaPhases(code, methods)
        constants = self.globalPhases()
        constants["beforeMetrics"] = [*rows, (self.read(methods[14] + 0x54), *rows[1][1:])]
        (smBase, smRows), (dramBase, dramRows) = self.metricUnits(methods, sm, dram, 0x33, 0x4a)
        return dict(identity="", constants=constants, **phases, smBase=smBase, dramBase=dramBase,
                    sm=smRows, dram=dramRows)


    def unitPhases(self):
        """Setup/reset for all enabled units, including the fixed system domains."""
        read = self.read
        system = read(0x1dc85e8) // blockBytes
        # The GA102 domain switch at 0x1e9630 emits a zero, a one, then
        # immediate lane indices for these single-instance system domains.
        domains = (11, 12, 13, 14, 15, 16, 28, 31, 32)
        lanes = [0, 1, *(read(read(0x1e98c4 + 4 * (d - 1)) + 11, "B") for d in domains)]
        return self.commonPhases(system, lanes)

    def commonPhases(self, system, lanes):
        read = self.read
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
