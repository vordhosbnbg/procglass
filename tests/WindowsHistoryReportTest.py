"""Check the 100 ms audit independently of native counter availability."""
from contextlib import redirect_stdout
import csv
from io import StringIO
from pathlib import Path
import sys
import unittest
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from windowsHistory import canStartPulse, desktopCompletion, trayIntervals
from windowsHistoryReport import controlWindows, gpuCoverage, report


class WindowsHistoryReportTest(unittest.TestCase):
    @staticmethod
    def pulse(due, begin, end):
        return dict(hardware_due=due, qpc=due, action="write", cpu_start=begin, cpu_end=end,
                    net_start=begin, net_finish=end, gpu_start=begin, gpu_finish=end)

    def testHiddenTrayCommands(self):
        for period in (100, 500):
            windows = [(due + 3, due + 6, due + 10, due, due + 10, int(due >= 9000))
                       for due in range(2000, 10001, period)]
            completed = [(w[2], w[2] + 32) for w in windows[:-1]]
            self.assertEqual(trayIntervals(windows, completed, period, True, 1000), 1000 // period)
            # Even the last command needs an observation after both jobs finish.
            with self.assertRaises(RuntimeError):
                trayIntervals(windows[:-1], completed, period, True, 1000)
            completed[-1] = (completed[-1][0], windows[-1][0])
            with self.assertRaises(RuntimeError):
                trayIntervals(windows, completed, period, True, 1000)

    def testTrayRequiresAnUnbrokenScheduleAndHiddenWindow(self):
        windows = [[t, t + 2, t + 5, t, t + 5, int(t >= 9000)] for t in range(2000, 10001, 500)]
        completed = [(w[2], w[2] + 32) for w in windows[:-1]]
        for index, field, value in ((1, 3, 3000), (3, 1, 3420), (5, 4, 4501), (-2, 5, 0), (1, 2, 2506)):
            bad = [row.copy() for row in windows]
            bad[index][field] = value
            with self.subTest(field=field), self.assertRaises(RuntimeError):
                trayIntervals(bad, completed, 500, True, 1000)
        for row in windows:
            row[5] = 0
        with self.assertRaises(RuntimeError):
            trayIntervals(windows, completed, 500, True, 1000)

    def testReopenedTrayBursts(self):
        archive = Path(__file__).resolve().parents[1] / "docs/performance/windows-tray-bursts-0.16.79.zip"
        with ZipFile(archive) as evidence:
            for period in (100, 500):
                with self.subTest(period=period):
                    commands = evidence.read(f"{period}.csv").decode("utf-8")
                    lines = evidence.read(f"{period}.log").decode("utf-8").splitlines()
                    self.checkTrayLog(list(csv.DictReader(StringIO(commands))), lines, period)

    def checkTrayLog(self, commands, lines, period):
        def fields(row, names):
            return tuple(int(row[n]) for n in names.split())

        def results(prefix):
            return [dict(item.split("=") for item in line.split()) for line in lines if line.startswith(prefix)]

        windows = []
        completed = []
        for i, row in enumerate(commands):
            self.assertEqual(fields(row, "trigger job"), (i, i % 2))
            self.assertEqual(row["action"], "write" if i % 4 < 2 else "read")
            windows.append(fields(row, "scan network qpc due ready hidden"))
            start = int(row["qpc"])
            idle = [*fields(row, "idle_cpu_start idle_cpu_end"), 0, 0, 0, 0,
                    *fields(row, "idle_gpu_start idle_gpu_finish"), 0, 0, 0]
            finish = desktopCompletion(start, fields(row, "cpu_start cpu_end cpu_ticks net_start net_finish payload "
                                                         "gpu_start gpu_finish gpu_a gpu_b gpu_hz"), idle)
            completed.append((start, finish))
        end, = [tuple(map(int, line.split()[1:])) for line in lines if line.startswith("terminal ")]
        self.assertEqual(end[0], len(commands))
        windows.append(end[1:])
        hidden = trayIntervals(windows, completed, period, False, int(commands[0]["qpc_hz"]))
        summary, = results("reopened=")
        oldest = int(summary["oldest_ms"])
        comparable = [i for i in range(1, len(commands)) if min(windows[i][:2]) >= oldest]
        checked = results("retained=")
        self.assertEqual([int(r["retained"]) for r in checked], comparable)
        self.assertEqual(sum(windows[i][-1] for i in comparable), hidden)
        for i, row in zip(comparable, checked, strict=True):
            self.assertTrue(max(windows[i][:2]) <= int(row["at_ms"]) < min(windows[i + 1][:2]))
            self.assertEqual(int(row["vram_trigger"]), i - 1)
            self.assertGreater(int(row["vram_lead"]), 0)
            self.assertEqual(fields(row, "aligned cycles ram disk tcp identified"), (1,) * 6)
        pins = results("pin=")
        self.assertEqual(len(pins), 18)
        self.assertEqual(len({(p["pin"], p["stream"]) for p in pins}), 18)
        self.assertEqual({p["stream"] for p in pins}, {"CPU", "cycles", "TCP", "disk", "RAM", "VRAM"})
        self.assertEqual(len({p["pin"] for p in pins}), 3)
        for pin in pins:
            command = commands[int(pin["trigger"])]
            role = {"TCP": "hub", "VRAM": "gpu"}.get(pin["stream"], "pulse")
            self.assertEqual(pin["worker"], command[role])
            if role == "gpu":
                self.assertEqual(int(pin["delta"]), 64 * 1024 * 1024)
            else:
                self.assertEqual(pin["job"], command["root"])
                self.assertEqual(pin["point_hover_range"], "1")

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
