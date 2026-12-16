"""Synthetic GA102 scheduling checks. No private templates or driver required."""

import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import windowsPmProgram as program
from windowsPmTopology import audit, dramTags, smTags


def fixture():
    # Artificial disjoint block ranges. Use a distinct row for every fixed
    # operation so that changes to boundaries, order and masks are visible.
    def rows(count, value):
        return [(i * 4, value + (i << 8), i + 1) for i in range(count)]

    fixed = iter([(4096 * 512 + i * 4, i, 1) for i in range(66)])

    def take(n):
        return [next(fixed) for _ in range(n)]

    constants = dict(setup=take(49), beforeUnits=take(2), beforeCredits=take(1),
                     beforeMetrics=take(3), startStop=take(4), cleanup=take(7))
    return dict(identity="synthetic\n", smBase=256, dramBase=512, sm=rows(28, 0), dram=rows(28, 65536),
                common=rows(6, 9), fixed=list(range(768, 779)), group=rows(4, 17),
                groupBases=[800, 900, 1000], constants=constants)


class WindowsPmProgramTest(unittest.TestCase):
    def setUp(self):
        self.seed = fixture()
        self.sms = sorted(tag & 255 for tag in smTags)
        self.dram = sorted(tag & 255 for tag in dramTags)
        self.original = program.generate(self.seed, self.sms, self.dram)

    def testDesktopLayout(self):
        # The private build embeds the complete route table, even though
        # swapping two pairs leaves the set of occupied packet slots intact.
        root = Path(__file__).resolve().parents[1]
        layout = program.readLayout(root / "docs/performance/windows-nvidia-layout-0.18.10.json")
        header = program.layoutHeader(layout)
        cmake = (root / "cmake/WindowsNvidia.cmake").read_text(encoding="utf-8")
        self.assertIn(hashlib.sha256(header).hexdigest(), cmake)
        self.assertIn(program.profileDigest, cmake)
        routes = layout["sm"]
        routes[:4] = routes[2:4] + routes[:2]
        self.assertNotEqual(header, program.layoutHeader(layout))

    def testRoundTrip(self):
        identity, settings, batches = self.original
        self.assertEqual(audit(settings, self.sms), (3128, 834))
        self.assertEqual(program.extract(identity, settings), self.seed)
        serialized = json.dumps(self.seed)
        regenerated = program.generate(json.loads(serialized), self.sms, self.dram)
        program.compare(regenerated, self.original)
        self.assertEqual(program.encode(regenerated), program.encode(self.original))
        self.assertEqual(len(batches), 60)
        self.assertEqual([i for i, batch in enumerate(batches) if batch == (0, 0)], [1, 26, 29])
        self.assertEqual(batches[22:25], [(1071, 32), (1103, 124), (1227, 7)])
        self.assertEqual(batches[38], (2255, 32))
        self.assertEqual(batches[47], (3279, 32))
        self.assertEqual(batches[53:], [(3842 + i, 1) for i in range(4)] + [(3846, 124), (3970, 107), (4077, 7)])
        self.assertTrue(all(0 <= count <= 124 for _, count in batches))
        self.assertEqual([i for start, n in batches for i in range(start, start + n)], list(range(4084)))

    def testMovedTpcChangesOnlyItsThreeBlocks(self):
        # Move the first active TPC into the hole, preserving all counts.
        moved = sorted(set(self.sms) - {3, 9} | {2, 8})
        _, settings, batches = program.generate(self.seed, moved, self.dram)
        self.assertEqual(batches, self.original[2])
        changes = [(a, b) for a, b in zip(self.original[1], settings, strict=True) if a != b]
        self.assertEqual(len(changes), 34 * 2 + 6)
        self.assertEqual({a[0] // 512 - 256 for a, _ in changes}, {3, 9, 15})
        self.assertTrue(all(a[0] == b[0] + 512 and a[2] == b[2] for a, b in changes))
        self.assertEqual([(a[1] & 255, b[1] & 255) for a, b in changes if a[1] != b[1]], [(3, 2), (9, 8)])
        with self.assertRaisesRegex(ValueError, "Unpaired"):
            program.generate(self.seed, self.sms[1:], self.dram)

    def testFieldAndBoundaryMismatches(self):
        identity, settings, batches = self.original
        for field in range(3):
            wrong = settings.copy()
            row = list(wrong[2100])
            row[field] ^= 1
            wrong[2100] = tuple(row)
            with self.assertRaisesRegex(ValueError, "setting at index 2100"):
                program.compare((identity, wrong, batches), self.original)
        swapped = settings.copy()
        swapped[1], swapped[2] = swapped[2], swapped[1]
        with self.assertRaisesRegex(ValueError, "setting at index 1"):
            program.compare((identity, swapped, batches), self.original)
        bad = batches.copy()
        bad[22:24] = [(1071, 33), (1104, 123)]
        with self.assertRaisesRegex(ValueError, "batch at index 22"):
            program.compare((identity, settings, bad), self.original)
        with self.assertRaisesRegex(ValueError, "identity"):
            program.compare(("other", settings, batches), self.original)

    def testPrivateInputsAndOutputArePinned(self):
        with tempfile.TemporaryDirectory() as tmp:
            template = Path(tmp) / "template.json"
            data = json.dumps(self.seed).encode()
            template.write_bytes(data)
            with self.assertRaisesRegex(ValueError, "pinned"):
                program.rebuild(template, template)
            header = Path(tmp) / "layout.inc"
            with (patch.object(program, "seedDigest", hashlib.sha256(data).hexdigest()),
                  patch.object(program, "verify"), patch.object(program, "compareLayout",
                                                               return_value=(self.sms, self.dram))):
                with self.assertRaisesRegex(ValueError, "approved header"):
                    program.rebuild(template, template, layoutHeaderPath=header)
                self.assertFalse(header.exists())


if __name__ == "__main__":
    unittest.main()
