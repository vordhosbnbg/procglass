"""Synthetic LOPC checks. No SDK, board or profiling data required."""

from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from windowsPmSchedule import Image, catalog, packEvent, reconstruct


def sample(chip="GA102", identifier=7, marker=1):
    # A root with a marker, omitted field, numeric ID and name.
    return struct.pack("<I4s6Hi4I5s3x", 20, b"LOPC", 12, 16, 4, 0, 8, 12, 12,
                       marker, identifier, 4, 5, chip.encode("ascii"))


class WindowsPmScheduleTest(unittest.TestCase):
    def testOnlyIdentityIsMasked(self):
        image = Image(sample(), "GA102")
        self.assertEqual(image.normalized(), Image(sample("AB123", 15), "AB123").normalized())
        self.assertNotEqual(image.normalized(), Image(sample(marker=9), "GA102").normalized())
        with self.assertRaisesRegex(ValueError, "Chip name"):
            Image(sample(), "AB123")

    def testMalformedImages(self):
        for end in range(46):
            with self.subTest(length=end), self.assertRaises(ValueError):
                Image(sample()[:end], "GA102")
        for pos in (0, 4, 8, 16, 20, 32, 36):
            data = bytearray(sample())
            struct.pack_into("<I", data, pos, 0x7fffffff)
            with self.subTest(position=pos), self.assertRaises(ValueError):
                Image(data, "GA102")

    def testCatalogRequiresControls(self):
        line = b"image GA102 pair " + sample().hex().encode() + b"\n"
        with self.assertRaisesRegex(ValueError, "Incomplete SDK"):
            catalog(line)
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            catalog(line * 2)
        with self.assertRaisesRegex(ValueError, "Incomplete controls"):
            catalog(line + b"chips=1 single_pass=1 distinct=1\n")

    def testEventFieldsDoNotOverlap(self):
        self.assertEqual(packEvent(1, 2, 3), 0x02100003)
        self.assertEqual(packEvent(127, 63, 524287), 0xffffffff)
        for args in ((128, 0, 0), (0, 64, 0), (0, 0, 524288), (-1, 0, 0)):
            with self.assertRaises(ValueError):
                packEvent(*args)

    def testTemplateCannotSupplyTranslatedValues(self):
        template = [(4 * i, None, 100 + i) for i in range(28)]
        seed = dict(constants=dict(beforeMetrics=[None, None, (1, 2, 3)]), sm=template.copy(), dram=template.copy())
        records = [(8, 1, 2), (12, 3, 4)]
        sm = {i: i + 1 for i in [0, *range(6, 22)]}
        dram = {i: i + 31 for i in sm}
        reconstruct(seed, records, sm, dram)
        self.assertEqual(seed["constants"]["beforeMetrics"], [*records, (1, 2, 3)])
        for name, values in (("sm", sm), ("dram", dram)):
            self.assertEqual(seed[name], [(4 * i, values.get(i), 100 + i) for i in range(28)])
        del sm[0]
        with self.assertRaises(ValueError):
            reconstruct(seed, records, sm, dram)


if __name__ == "__main__":
    unittest.main()
