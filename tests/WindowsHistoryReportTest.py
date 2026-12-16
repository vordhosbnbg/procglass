"""Check the 100 ms audit independently of native counter availability."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from windowsHistoryReport import gpuCoverage


class WindowsHistoryReportTest(unittest.TestCase):
    def testClippingAndRepeatedWindows(self):
        rows = [dict(busy_begin=80, busy_end=280, ready=295),
                dict(busy_begin=80, busy_end=280, ready=405),
                dict(busy_begin=280, busy_end=480, ready=498)]
        result = gpuCoverage(rows, "busy", 100, 400)
        self.assertEqual(result, dict(scheduled=3, windows=2, timely=2, late=1, partial=0, empty=0,
                                      covered_ms=300, wider_than_100ms=3, omissions=0, end_ahead_of_reader=0,
                                      delivery_ms="98.000/198.000/198.000"))

    def testGapAndUnavailableClients(self):
        rows = [dict(engine_begin=-1, engine_end=-1, ready=110),
                dict(engine_begin=100, engine_end=160, ready=170, engine_omitted=3),
                dict(engine_begin=160, engine_end=300, ready=314, engine_ok=0),
                dict(engine_begin=300, engine_end=400, ready=500, engine_omitted=1),
                dict(engine_begin=400, engine_end=500, ready=502)]
        result = gpuCoverage(rows, "engine", 100, 400)
        self.assertEqual(result, dict(scheduled=3, windows=2, timely=0, late=1, partial=1, empty=1,
                                      covered_ms=160, wider_than_100ms=0, omissions=2, end_ahead_of_reader=0,
                                      delivery_ms="100.000/100.000/100.000"))

    def testClockSkewAndOverlap(self):
        rows = [dict(busy_begin=100, busy_end=200, ready=199)]
        self.assertEqual(gpuCoverage(rows, "busy", 100, 200)["end_ahead_of_reader"], 1)
        rows.append(dict(busy_begin=195, busy_end=400, ready=500))
        with self.assertRaises(ValueError):
            gpuCoverage(rows, "busy", 100, 400)

    def testFiveMinuteGrid(self):
        rows = [dict(engine_begin=t, engine_end=t + 1000, ready=t + 1100, engine_omitted=2)
                for t in range(10000, 310000, 1000)]
        result = gpuCoverage(rows, "engine", 10000, 310000)
        self.assertEqual(result["windows"], 300)
        self.assertEqual(result["covered_ms"], 300000)
        for key in ("late", "wider_than_100ms", "omissions"):
            self.assertEqual(result[key], 3000)
        self.assertEqual(result["timely"] + result["partial"] + result["empty"], 0)


if __name__ == "__main__":
    unittest.main()
