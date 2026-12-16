"""Independent replay of the archived CUDA workload and Windows PM counters."""

from contextlib import redirect_stdout
from io import StringIO
import json
from pathlib import Path
import sys
import unittest
from zipfile import ZipFile

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tools"))

from windowsPmCalibration import compare, instructionCounts, peaks


class WindowsPmCalibrationTest(unittest.TestCase):
    def setUp(self):
        self.logs = ZipFile(root / "docs/performance/windows-nvidia-calibration-0.17.2.zip")
        self.addCleanup(self.logs.close)

    def testIndependentReference(self):
        for run in ("release", "debug"):
            with self.subTest(run=run):
                worker = json.loads(self.logs.read(run + ".json"))
                self.assertEqual(instructionCounts(worker["sass"]), {"arithmetic": 267, "stream": 11})
                self.assertEqual(peaks(worker["hardware"]), (21_504_000_000_000, 912_096_000_000))
                with redirect_stdout(StringIO()):
                    errors = compare(self.logs.read(run + ".log").decode(), worker)
                # Reproduce measured median deviations, without setting a
                # performance threshold for a live desktop.
                if run == "release":
                    expected = ((-0.030, 2.161), (-0.126, 0.212), (-0.026, 0.200))
                else:
                    expected = ((-0.018, 2.229), (-0.319, 0.221), (-0.019, 0.210))
                for pair, reference in zip(errors.values(), expected, strict=True):
                    self.assertEqual(tuple(round(measure[1], 3) for measure in pair), reference)

    def testRejectDifferentDeviceOrClock(self):
        pm = self.logs.read("release.log").decode()
        for field in ("luid", "mask", "origin", "width", "cores", "smMHz", "cudaMemoryKHz"):
            worker = json.loads(self.logs.read("release.json"))
            (worker if field in worker else worker["hardware"])[field] += 1
            with self.subTest(field=field), redirect_stdout(StringIO()), self.assertRaises(ValueError):
                compare(pm, worker)
        worker = json.loads(self.logs.read("release.json"))
        worker["rows"][3][2] += 100_000_000
        with redirect_stdout(StringIO()), self.assertRaisesRegex(ValueError, "scheduled sample"):
            compare(pm, worker)

    def testRejectUnknownInstructionCount(self):
        code = json.loads(self.logs.read("debug.json"))["sass"]
        for before, after in (("FFMA", "BRA"), ("LDG.E.128", "LDG.E.64"), ("/*0020*/", "/*0040*/")):
            with self.subTest(field=before), self.assertRaises(ValueError):
                instructionCounts(code.replace(before, after, 1))


if __name__ == "__main__":
    unittest.main()
