"""Check the 100 ms audit independently of native counter availability."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from windowsHistory import canStartPulse, desktopCompletion
from windowsHistoryReport import controlWindows, gpuCoverage, report


class WindowsHistoryReportTest(unittest.TestCase):
    @staticmethod
    def pulse(due, begin, end):
        return dict(hardware_due=due, qpc=due, action="write", cpu_start=begin, cpu_end=end,
                    net_start=begin, net_finish=end, gpu_start=begin, gpu_finish=end)

    def testDesktopCompletionIncludesIdleCleanup(self):
        active = [101, 133, 1, 103, 105, 131072, 102, 110, 0, 0, 1]
        idle = [100, 103, 0, 0, 0, 0, 101, 205, 0, 0, 1]
        self.assertEqual(desktopCompletion(100, active, idle), 205)
        idle[7] = 110
        self.assertEqual(desktopCompletion(100, active, idle), 133)
        for row, index in ((idle, 0), (idle, 7), (active, 1), (active, 3), (active, 6)):
            previous = row[index]
            row[index] = 99
            with self.assertRaises(RuntimeError):
                desktopCompletion(100, active, idle)
            row[index] = previous

    def testControllerOverrun(self):
        rows = {0: dict(qpc=1), 100: self.pulse(100, 2, 34), 200: self.pulse(200, 101, 133),
                300: self.pulse(300, 234, 266), 400: self.pulse(400, 310, 342)}
        rows[200]["gpu_finish"] = 233
        # The next event itself fits but shares its window with late work.
        self.assertEqual(controlWindows(rows, 0, 400), ({100, 400}, 4, 3, 0))
        rows[300] = dict(qpc=300, action="skipped")
        self.assertEqual(controlWindows(rows, 0, 400), ({100, 400}, 3, 2, 1))
        del rows[300]
        self.assertEqual(controlWindows(rows, 0, 400), ({100}, 3, 1, 0))

    def testLateWorkerRecording(self):
        path = Path(__file__).resolve().parents[1] / "docs/performance/windows-mixed-100ms-0.16.70.csv.gz"
        text = StringIO()
        with redirect_stdout(text):
            report(path, 100, 300)
        output = text.getvalue()
        self.assertIn("bursts=3000 bracketed_by_publications=2986 scheduled=3000 skipped=0 isolated=2985", output)
        self.assertIn("controlled process intervals=2985/3000 excluded=15", output)
        self.assertIn("controlled_job_and_worker_hover_point_range=2985/2985", output)
        self.assertIn("busy 100ms grid scheduled=3000 windows=1501", output)

    def testSkipStalePublication(self):
        self.assertTrue(canStartPulse(1000, 0, 100, 109, 58))
        self.assertFalse(canStartPulse(1000, 0, 100, 109, 59))
        self.assertFalse(canStartPulse(10000000, 50, 100, 101, 8440050))
        self.assertTrue(canStartPulse(10000000, 50, 100, 101, 51))

    def testClippingAndRepeatedWindows(self):
        rows = [dict(busy_begin=80, busy_end=280, ready=295),
                dict(busy_begin=80, busy_end=280, ready=405),
                dict(busy_begin=280, busy_end=480, ready=498)]
        result = gpuCoverage(rows, "busy", 100, 400)
        self.assertEqual(result, dict(scheduled=3, windows=2, timely=2, late=1, partial=0, empty=0,
                                      covered_ms=300, wider_than_100ms=3, omissions=0, end_ahead_of_reader=0,
                                      delivery_ms="98.000/198.000/198.000"))

    def testAllWindowsInBatchShareDeliveryTime(self):
        rows = [dict(busy_begin=-1, busy_end=-1, ready=100, busy_batch=[]),
                dict(busy_begin=300, busy_end=500, ready=510,
                     busy_batch=[[100, 300, 0], [300, 500, 100]]),
                dict(busy_begin=300, busy_end=500, ready=620, busy_batch=[])]
        result = gpuCoverage(rows, "busy", 100, 500)
        self.assertEqual(result, dict(scheduled=4, windows=2, timely=1, late=3, partial=0, empty=0,
                                      covered_ms=400, wider_than_100ms=4, omissions=0, end_ahead_of_reader=0,
                                      delivery_ms="110.000/310.000/310.000"))

    def testMissingOrInvalidBatchEntries(self):
        for batch in ([], [[100, 300, 20]], [[300, 500, 110]], [[100, 310, 0], [300, 500, 10]]):
            row = dict(busy_begin=300, busy_end=500, ready=510, busy_batch=batch)
            with self.subTest(batch=batch), self.assertRaises(ValueError):
                gpuCoverage([row], "busy", 100, 500)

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
