"""Replay both Windows process node selectors against recorded D3D11 submissions."""

from copy import deepcopy
import gzip
import json
from pathlib import Path
import sys
import unittest

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tools"))

from windowsGpuNodes import matches, measurements, replay, winner


archive = root / "docs/performance/windows-gpu-nodes-0.16.78.jsonl.gz"


class WindowsGpuNodesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with gzip.open(archive, "rt", encoding="utf-8") as file:
            cls.fast, cls.normal = map(json.loads, file)

    def testWorkerLogs(self):
        for trial, count, outside, timed in ((self.fast, 80, 2, 49), (self.normal, 40, 0, 25)):
            for source in (0, 1):
                with self.subTest(period=trial["period"], source=source):
                    rows = list(replay(trial, source))
                    single = [r for r in rows if r["kind"] in ("render", "compute", "copy", "saturate")]
                    self.assertEqual(len(single), count)
                    self.assertEqual(sum(not r["inside"] for r in rows), outside)
                    self.assertEqual(sum(r["winners"][0] for r in single), timed)
                    for r in single:
                        self.assertEqual(r["exact"][1:], [r["inside"], r["inside"], False, False])
                    for r in (r for r in rows if r["kind"] == "competing"):
                        self.assertTrue(r["inside"])
                        self.assertEqual(r["amounts"][1:3], [(1, 1), (1, 1)])
                        self.assertFalse(any(r["winners"][1:]))
                        self.assertGreater(max(r["gpu"]), 10000)
                        self.assertLess(min(r["gpu"]), 2)

    def testSameRawValuesForBothNodeSelectors(self):
        for trial in (self.fast, self.normal):
            for left, right in [trial["baseline"], *(r["samples"] for r in trial["rows"])]:
                for a, b in zip(left[2], right[2], strict=True):
                    self.assertEqual([n[1:] for n in a], [n[1:] for n in b])

    def testLateWorkerDoesNotEarnCreditWhenReadIsDelayed(self):
        trial = deepcopy(self.fast)
        row = trial["rows"][0]
        row["stamps"][0][1] = row["samples"][0][0]
        first = next(replay(trial, 0))
        self.assertFalse(first["inside"])
        self.assertFalse(any(first["exact"] + first["winners"]))

    def testMissingSample(self):
        trial = deepcopy(self.fast)
        trial["rows"].pop()
        with self.assertRaises(ValueError):
            list(replay(trial, 1))

    def testPerNodeDiscontinuities(self):
        before = self.fast["baseline"][0]
        for field in (0, 1, 2, 3):
            after = deepcopy(self.fast["rows"][0]["samples"][0])
            after[2][0][0][field] = before[2][0][0][field] - 1
            after[2][0][1][field] += 2
            with self.assertRaises(ValueError):
                measurements(before, after, self.fast["hz"], self.fast["nodes"])

    def testSaturationAndImpossibleReadings(self):
        before = [10, 12, [[[11, 0, 0, 0, 0, 0]], [[11, 0, 0, 0, 0, 0]]]]
        after = [20, 22, [[[21, 10, 2, 1, 1, 0]], [[21, 0, 0, 0, 0, 0]]]]
        self.assertEqual(measurements(before, after, 10_000_000, 1)[0], (1, 0))
        after[2][0][0][1] += 1
        values = measurements(before, after, 10_000_000, 1)
        self.assertEqual(values[0], (None, 0))
        self.assertEqual(values[1], (2, 0))
        self.assertFalse(winner(("render", "idle"), values[0]))

    def testDelayedChargesAndTies(self):
        self.assertFalse(matches(("compute", "idle"), (2, 1)))
        self.assertTrue(winner(("compute", "idle"), (2, 1)))
        self.assertFalse(winner(("idle", "compute"), (2, 1)))
        self.assertFalse(winner(("marker", "render"), (1, 1)))
        self.assertFalse(matches(("idle", "idle"), (0, 1)))
        self.assertTrue(matches(("render", "compute"), (2, 1)))


if __name__ == "__main__":
    unittest.main()
