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

from windowsPmWorkers import compare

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


if __name__ == "__main__":
    unittest.main()
