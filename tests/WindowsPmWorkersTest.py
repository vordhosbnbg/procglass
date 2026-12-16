"""Replay the captured PM windows without a GPU, SDK or profiling privileges."""

from contextlib import redirect_stdout
from io import StringIO
import json
from pathlib import Path
import sys
import unittest
from zipfile import ZipFile

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tools"))

from windowsPmWorkers import checkSamples, compare, records

archive = root / "docs/performance/windows-nvidia-pm-0.16.82.zip"


class WindowsPmWorkersTest(unittest.TestCase):
    def setUp(self):
        self.logs = ZipFile(archive)
        self.addCleanup(self.logs.close)

    def workers(self, name="release"):
        return json.loads(self.logs.read(name + ".json"))

    def check(self, name="release", log=None, full=False):
        with redirect_stdout(StringIO()):
            return compare(self.logs.read(name + ".log").decode(), log or self.workers(name), full)

    def testIndependentWorkers(self):
        # Measured counts on this driver. This is a replay check, not a
        # theoretical instruction count inferred from the shader source.
        for name in ("debug", "release"):
            with self.subTest(name=name):
                groups = self.check(name)
                for pair, batch in groups.items():
                    self.assertEqual(len(batch), 8)
                    instructions = 45_046_824_960 if "compute60" in pair else 0
                    self.assertTrue(all(int(row["instructions"]) == instructions for row in batch))
                idle, compute, copy, both, second = [[int(row["bytes"]) for row in batch]
                                                     for batch in groups.values()]
                self.assertLess(max(idle), min(compute + second))
                self.assertLess(max(compute + second), min(copy))
                self.assertLess(max(copy), min(both))

    def testOverruns(self):
        for name in ("overrun-a", "overrun-b"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "straddled"):
                self.check(name, full=True)

    def testOtherDeviceOrTrial(self):
        for key in ("luid", "origin", "hz"):
            log = self.workers()
            log[key] += 1
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "capture or device"):
                self.check(log=log)

    def testMissingOrLateWorker(self):
        log = self.workers()
        log["rows"].pop()
        with self.assertRaises(ValueError):
            self.check(log=log)
        log = self.workers()
        for stamp in log["rows"][3]["times"]:
            stamp[0] += log["hz"] // 10
            stamp[1] += log["hz"] // 10
        with self.assertRaisesRegex(ValueError, "scheduled sample"):
            self.check(log=log)

    def testInterruptedSampling(self):
        text = self.logs.read("release.log").decode()
        for field in ("disable", "overflow"):
            changed = text.replace(field + "=0", field + "=1")
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, field):
                compare(changed, self.workers())
        with self.assertRaisesRegex(ValueError, "discontinuity"):
            compare(text.replace("sample=2 ", "sample=1 "), self.workers())


class WindowsPmStreamTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with ZipFile(root / "docs/performance/windows-nvidia-stream-0.17.1.zip") as logs:
            cls.stream = logs.read("steady.log").decode()

    def replay(self, pm):
        with redirect_stdout(StringIO()):
            return checkSamples(pm)[2]

    def testContinuous(self):
        samples = self.replay(self.stream)
        self.assertEqual(len(samples), 3049)
        self.assertEqual(len(records(self.stream, "reset")), 31)
        self.assertEqual([int(row["sample"]) for row in samples[40:3040]], list(range(41, 3041)))
        self.assertTrue(any(a["end_ns"] != b["begin_ns"] for a, b in zip(samples, samples[1:])))

    def testRejectBrokenStream(self):
        samples = records(self.stream, "sample")
        # A dropped row, a lost trigger, a revised clock outside tolerance,
        # missing buffer rotation and a counter read preceding its own endpoint.
        record = samples[95]
        begin = int(record["begin_ns"])
        for old, new in [
            ("sample=96 ", "sample=95 "),
            ("begin_ns=" + str(begin), "begin_ns=" + str(begin - 100_000_000)),
            ("begin_ns=" + str(begin), "begin_ns=" + str(begin + 50_000)),
            ("reset=2 ", "reset=4 "),
            ("delivered_ns=" + record["delivered_ns"], "delivered_ns=" + str(begin)),
            ("qpc_last=" + record["qpc_last"], "qpc_last=1"),
            ("overflow=0", "overflow=1"),
            ("scope=device", "scope=context"),
            ("passes=1 ", "passes=2 "),
            ("stream_seconds=305", "stream_seconds=306"),
            ("completed=3050", "completed=3049"),
        ]:
            with self.subTest(field=old), self.assertRaises(ValueError):
                self.replay(self.stream.replace(old, new))
        with self.assertRaises(ValueError):
            self.replay("\n".join(line for line in self.stream.splitlines() if not line.startswith("sample=97 ")))


class WindowsPmHistoryTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with ZipFile(root / "docs/performance/windows-nvidia-history-0.17.3.zip") as logs:
            cls.long = logs.read("history.log").decode()
            cls.workers = json.loads(logs.read("history.json"))
            cls.short = logs.read("calibration.log").decode()

    def testMappedWindows(self):
        with redirect_stdout(StringIO()):
            groups = compare(self.long, self.workers)
            self.assertEqual(len(checkSamples(self.short)[2]), 119)
        self.assertEqual(sum(map(len, groups.values())), 40)
        rows = records(self.long, "mapped")
        self.assertEqual(len(rows), 3049)
        self.assertEqual({int(r["end_ms"]) - int(r["start_ms"]) for r in rows}, {99, 100})
        self.assertTrue(all(a["end_ms"] == b["start_ms"] for a, b in zip(rows, rows[1:])))

    def testIncorrectProjection(self):
        first = records(self.short, "mapped")[0]
        for field in ("execution", "bandwidth", "clock_ms", "start_ms", "end_ms"):
            old = field + "=" + first[field]
            with self.subTest(field=field), redirect_stdout(StringIO()), self.assertRaises(ValueError):
                checkSamples(self.short.replace(" " + old, " " + field + "=-1", 1))
        with redirect_stdout(StringIO()), self.assertRaises(ValueError):
            checkSamples(self.short.replace("history_slot=0", "history_slot=16"))


if __name__ == "__main__":
    unittest.main()
