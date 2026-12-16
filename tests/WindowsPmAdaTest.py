"""Cross-check the native assembler against the Ada model without device access."""

from fractions import Fraction
from pathlib import Path
import subprocess
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsPmAda import candidate, layoutInputs, programDigest
from WindowsPmAdaTraces import ad102, ad104


def credits(graphics, partitions):
    # Exercise the existing GA102 policy as a hypothesis. This is not a
    # measurement of the Ada driver's credit requirements.
    sms = [2 * m.bit_count() for m in graphics]
    total = sum(sms) + sum(m.bit_count() for m in partitions)
    memory = [256 * m.bit_count() // total for m in partitions]
    budget = 256 - sum(memory)
    shares = [Fraction(budget * n, sum(sms)) for n in sms]
    groups = list(map(int, shares))
    priority = sorted(range(len(groups)), key=lambda g: (groups[g] - shares[g], g))
    for group in priority[:budget - sum(groups)]:
        groups[group] += 1
    return groups + memory


def traceArgs(graphics, partitions, physical):
    values = [*graphics.tpc, *partitions, *physical]
    values.extend(n for pair in graphics.pairs for n in pair)
    return ["--trace", *map(str, values)]


class NativeAdaTest(unittest.TestCase):
    def compare(self, graphics, memory, record=None, physical=()):
        tpcs = list(graphics) + [0] * (12 - len(graphics))
        partitions = memory + [0] * (6 - len(memory))
        if record:
            args = traceArgs(record, partitions, physical)
        else:
            args = [str(n) for n in tpcs + partitions]
        output = subprocess.run([probe, *args], capture_output=True, check=True, text=True, timeout=10)
        summary, *routes = output.stdout.splitlines()
        chip = "AD102"
        if record:
            sm = [list(map(int, row.split())) for row in routes]
            expected = [[physical[g], t] for g, t in record.pairs for _ in range(2)]
            self.assertEqual(sm, expected)
            fbpa = [int(bool(mask)) for mask in partitions]
            layout = dict(chip=record.chip, tpc=tpcs, gpc=record.gpc, sm=sm, subp=partitions,
                          fbpa=fbpa, fbp=sum(bit << g for g, bit in enumerate(fbpa)))
            chip, tpcs, partitions = layoutInputs(layout)
            # Directly indexing physical masks by the recorded logical IDs
            # used to reject both chips before generation.
            with self.assertRaises(ValueError):
                layoutInputs(layout | dict(sm=[list(pair) for pair in record.pairs for _ in range(2)]))
        else:
            self.assertFalse(routes)
        _, settings, requests = candidate(chip, tpcs, partitions)
        install = max(i for i, batch in enumerate(requests) if batch == (0, 0))
        # The metric phase starts immediately after credit installation.
        units = sum(2 * m.bit_count() for m in tpcs) + sum(m.bit_count() for m in partitions)
        start = install + 1
        for remaining in range(3 + 28 * units, 0, -1024):
            start += (min(remaining, 1024) + 123) // 124
        self.assertEqual([n for _, n in requests[start:start + 4]], [1] * 4)
        digest, *numbers = summary.split()
        self.assertEqual(digest, programDigest(settings, requests))
        plan = list(map(int, numbers))
        self.assertEqual(plan[:4], [len(settings), len(requests), install, start])
        self.assertEqual(plan[4:], credits(tpcs, partitions))
        self.assertEqual(sum(plan[4:]), 256)

        return summary

    def testRecordedGraphics(self):
        # Both recordings omit the framebuffer controls. These explicit
        # memory fixtures let the entire candidate and decoder run offline.
        self.compare(ad104.tpc, [3] * 3, ad104, ad104.physical)
        # No AD102 chiplet map was recorded. Swap equally populated GPCs
        # within each class. Physical programming must be invariant even
        # though the normalized SM routes differ.
        first = self.compare(ad102.tpc, [3] * 6, ad102, tuple(range(1, 12)))
        second = self.compare(ad102.tpc, [3] * 6, ad102, (2, 1, *range(11, 2, -1)))
        self.assertEqual(first, second)

    def testRejectsWrongMap(self):
        # The old identity assumption references a fused GPC. Even an
        # exact permutation of enabled groups can have wrong TPC counts.
        for mapping in ((0, 1, 2, 3), (2, 0, 3, 4), (0, 2, 3), (0, 2, 3, 3)):
            args = traceArgs(ad104, [3, 3, 3, 0, 0, 0], mapping)
            result = subprocess.run([probe, *args], capture_output=True, timeout=10)
            self.assertEqual((result.returncode, result.stdout), (2, b""))

    def testGeometry(self):
        for graphics, memory in (
            ([63] * 12, [3] * 6),                     # All 144 SMs and 12 memory sources.
            ([62, 62] + [63] * 5, [3] * 6),           # Same population as the GA102 reference.
            ([1] + [0] * 7 + [1, 0, 0, 36], [2, 0, 0, 0, 0, 1]),
            ([0] * 11 + [32], [0] * 5 + [2]),        # Minimal population at the highest slots.
        ):
            with self.subTest(graphics=graphics, memory=memory):
                self.compare(graphics, memory)

    def testMetricBoundaries(self):
        # Straddle the 124-entry request limit and the first two 1,024-entry pages.
        for units in (4, 5, 36, 37, 73, 74):
            with self.subTest(units=units):
                tpcs = (units - 1) // 2
                groups, tail = divmod(tpcs, 6)
                self.compare([63] * groups + [(1 << tail) - 1], [1 if units % 2 else 3])

    def testRejectsInvalidMasks(self):
        for graphics, memory in ((0, 1), (64, 1), (1, 0), (1, 4)):
            args = [str(graphics)] + ["0"] * 11 + [str(memory)] + ["0"] * 5
            result = subprocess.run([probe, *args], capture_output=True, timeout=10)
            self.assertEqual((result.returncode, result.stdout), (2, b""))


if __name__ == "__main__":
    probe = Path(sys.argv.pop(1)).resolve(strict=True)
    unittest.main()
