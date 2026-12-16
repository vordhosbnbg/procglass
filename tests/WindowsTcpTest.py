"""Verify the transport evidence from a Windows capture without requiring a live socket."""
import csv
from itertools import groupby
from pathlib import Path
import sys
import unittest

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tools"))

from windowsTcp import verify


def captured():
    with (root / "docs/performance/windows-tcp-0.16.72.csv").open(newline="", encoding="utf-8") as file:
        for row in csv.DictReader(file):
            yield {k: v if k in ("preset", "interfaces") else int(v) for k, v in row.items()}


def stalled():
    return [r for r in captured() if r["preset"] == "windows-clang-headless-release"
            and r["period_ms"] == 100 and r["version"] == 4 and r["pause_ms"]]


class WindowsTcpTest(unittest.TestCase):
    def testAllRecordings(self):
        def key(row):
            return row["preset"], row["period_ms"], row["version"], row["pause_ms"]

        cases = set()
        for case, group in groupby(captured(), key=key):
            with self.subTest(case=case):
                self.assertEqual(verify(list(group)) > 0, bool(case[-1]))
                cases.add(case)
        self.assertEqual(len(cases), 24)

    def testShiftedChargeWithSameTotal(self):
        data = stalled()
        data[1]["sender_tx"] -= 1
        data[2]["sender_tx"] += 1
        with self.assertRaisesRegex(ValueError, "sender_tx disagreement"):
            verify(data)

    def testMissingEvidence(self):
        for field in ("sender_tcp_tx", "receiver_ref_rx", "receiver_tx", "before_qpc", "sent", "end_ms"):
            data = stalled()
            data[1][field] += -1 if field == "sent" else 1
            if field == "before_qpc":
                data[1][field] = data[1]["send_begin"]
            with self.subTest(field=field), self.assertRaises(ValueError):
                verify(data)

    def testRetransmissionNeedsSocketEvidence(self):
        for field, value in (("sender_retransmitted", 0), ("sender_send_window", 4096)):
            data = stalled()
            for row in data:
                row[field] = value
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, "No verified"):
                verify(data)

    def testPhysicalCountersStayIndependent(self):
        data = stalled()
        for row in data:
            row["interfaces"] = "[[0,123,456],[1,789,10]]"
        self.assertGreater(verify(data), 0)
        data[-1]["interfaces"] = "[[1,789,10]]"
        with self.assertRaisesRegex(ValueError, "physical interface"):
            verify(data)


if __name__ == "__main__":
    unittest.main()
