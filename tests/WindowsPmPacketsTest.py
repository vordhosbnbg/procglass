"""Replay the two Windows GA102 captures and reject broken counter or clock evidence."""

from contextlib import ExitStack, redirect_stdout
from io import StringIO
import json
from pathlib import Path
import statistics
import struct
import sys
import unittest
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from windowsPmCalibration import compare
from windowsPmPackets import archive, decode, dramTags, packet, smTags, timeTag, triggerBytes, verify


class WindowsPmPacketsTest(unittest.TestCase):
    def setUp(self):
        logs = ZipFile(archive)
        self.addCleanup(logs.close)
        self.logs = logs
        self.raw = logs.read("f.bin")
        self.pm = logs.read("f-pm.txt").decode()
        self.clocks = logs.read("f-d3d.log").decode()
        stack = ExitStack()
        self.addCleanup(stack.close)
        stack.enter_context(redirect_stdout(StringIO()))

    def testReproduceBothCaptures(self):
        for run, expected in (("f", (134412, 826, 34323)), ("g", (135756, 805, 40287))):
            with self.subTest(run=run):
                pm = self.logs.read(run + "-pm.txt").decode()
                drift, errors = verify(self.logs.read(run + ".bin"), self.logs.read(run + "-d3d.log").decode(), pm)
                self.assertEqual(len(errors), 60)
                self.assertEqual((drift, statistics.median(errors), max(errors)), expected)
                compare(pm, json.loads(self.logs.read(run + "-worker.json")))

    def testPacketOrderAndBaseline(self):
        packets = list(packet.iter_unpack(self.raw[:triggerBytes]))
        baseline = b"".join(packet.pack(*p) for p in reversed(packets))
        self.assertEqual(decode(baseline + self.raw[triggerBytes:]), decode(self.raw))
        # The first trigger has no valid beginning. Its totals cannot enter the first interval.
        changed = self.changeWord(smTags, 2, 1, index=0)
        verify(changed, self.clocks, self.pm)

    def changeWord(self, tags, word, delta, index=1):
        changed = bytearray(self.raw)
        for offset in range(index * triggerBytes, (index + 1) * triggerBytes, packet.size):
            row = packet.unpack_from(changed, offset)
            if row[1] >> 8 in tags:
                struct.pack_into("<I", changed, offset + 4 * word, (row[word] + delta) % 2**32)
                return changed
        self.fail("Missing fixture packet")

    def testRejectBrokenTriggers(self):
        with self.assertRaises(ValueError):
            decode(self.raw[:-packet.size])
        with self.assertRaises(ValueError):
            decode(self.raw[:packet.size] + self.raw[:-packet.size])
        with self.assertRaises(ValueError):
            decode(self.raw[:triggerBytes] + self.raw[:triggerBytes] + self.raw[2 * triggerBytes:])
        for tags, word in (({timeTag}, 6), ({timeTag}, 4), (smTags, 6), (dramTags, 7), (smTags, 3), (dramTags, 5)):
            with self.subTest(tags=min(tags), word=word), self.assertRaises(ValueError):
                decode(self.changeWord(tags, word, 1))

    def testRejectWrongTotals(self):
        for tags, word in ((smTags, 2), (dramTags, 2), (dramTags, 3)):
            with self.subTest(tags=min(tags), word=word), self.assertRaisesRegex(ValueError, "totals differ"):
                verify(self.changeWord(tags, word, 1), self.clocks, self.pm)

    def testRejectUnpairedClocks(self):
        lines = self.clocks.splitlines()
        for bad in (self.clocks.replace("luid=", "luid=1", 1), self.clocks.replace("gpu_hz=1", "gpu_hz=2", 1),
                    self.clocks.replace("begin=", "begin=9", 1), "\n".join(lines[:110] + lines[130:]),
                    "\n".join(lines[:5]), self.logs.read("g-d3d.log").decode()):
            with self.assertRaises(ValueError):
                verify(self.raw, bad, self.pm)

        # A plausible monotone clock with a 10 ms offset still belongs to the wrong timeline.
        shifted = [lines[0]]
        for row in lines[1:]:
            first, rest = row.split(" ", 1)
            shifted.append(f"gpu={int(first[4:]) + 10_000_000} {rest}")
        with self.assertRaisesRegex(ValueError, "boundaries differ"):
            verify(self.raw, "\n".join(shifted), self.pm)


if __name__ == "__main__":
    unittest.main()
