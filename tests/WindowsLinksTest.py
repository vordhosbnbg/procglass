"""Replay actual process and socket evidence. Physical two-link deltas here are synthetic."""

from copy import deepcopy
from pathlib import Path
import sys
import unittest

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tools"))

from windowsLinks import payload, recordings, validate_pair, verify


archive = root / "docs/performance/windows-links-0.16.75.jsonl.gz"


def sample(dual=False):
    header, rows = next(recordings(archive))
    if dual:
        # Keep the original application, socket and process evidence. Simulate
        # two different interfaces with a little independent background traffic.
        header["mode"] = "dual"
        for i, job in enumerate(header["jobs"]):
            job.update(index=i + 2, luid=i + 200)
        for row in rows:
            traffic = 100 if row["step"] else 0
            row["adapters"] = [[i, i + 200, row[name + "_rx"] + traffic, row[name + "_tx"] + traffic]
                               for i, name in enumerate(("a", "b"))]
    return header, rows


class WindowsLinksTest(unittest.TestCase):
    def testArchive(self):
        cases = set()
        for header, rows in recordings(archive):
            case = header["preset"], header["protocol"], header["version"]
            with self.subTest(case=case):
                result = verify(header, rows)
                self.assertEqual(result["mode"], "loopback")
                self.assertEqual(result["bursts"], 36)
                self.assertEqual(result["simultaneous"], 12)
                cases.add(case)
        self.assertEqual(cases, {(preset, protocol, version)
                                 for preset in ("windows-clang-headless-release", "windows-clang-headless-debug",
                                                "windows-msvc-headless-release")
                                 for protocol in ("tcp", "udp") for version in (4, 6)})

    def testDualNeedsTwoPhysicalLinks(self):
        header, rows = sample()
        header["mode"] = "dual"
        with self.assertRaisesRegex(ValueError, "distinct adapters"):
            verify(header, rows)
        header, rows = sample(True)
        self.assertEqual(verify(header, rows)["mode"], "dual")
        header["jobs"][1]["luid"] = 9999
        with self.assertRaisesRegex(ValueError, "physical identities"):
            verify(header, rows)

    def testInterfaceSwapWithUnchangedAggregate(self):
        header, rows = sample(True)
        for row in rows:
            a, b = row["adapters"]
            a[2:], b[2:] = b[2:], a[2:]
        with self.assertRaisesRegex(ValueError, "Insufficient interface octets"):
            verify(header, rows)

    def testIndependentOctetsAndBinding(self):
        header, rows = sample(True)
        # Deliver all interface bytes in a later batch. No process interval moves.
        totals = verify(header, rows)["physical_rx_tx"]
        for row in rows[1:]:
            for adapter in row["adapters"]:
                adapter[2:] = totals[adapter[1]] if row is rows[-1] else [0, 0]
        self.assertEqual(verify(header, rows)["physical_rx_tx"], totals)
        for invalid in ([], [[0, 200, 0, 0]], [[0, 200, 0, 0], [1, 202, 0, 0]],
                        [[0, 200, 0, 0], [1, 200, 0, 0]], [[0, 200, -1, 0], [1, 201, 0, 0]]):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                rows[10]["adapters"] = invalid
                verify(header, rows)

    def testTransferChecks(self):
        header, rows = sample()
        for field in ("a_rx", "a_ref_tx", "b_ref_rx", "b_tx", "begin_ms", "step"):
            broken = deepcopy(rows)
            broken[14][field] += 1
            with self.subTest(field=field), self.assertRaises(ValueError):
                verify(header, broken)
        for field in ("bytes", "peer_bytes", "tcp_tx", "tcp_rx", "retransmitted"):
            broken = deepcopy(rows)
            broken[13]["events"][0][field] += 1
            with self.subTest(field=field), self.assertRaises(ValueError):
                verify(header, broken)
        with self.assertRaisesRegex(ValueError, "Missing publication"):
            verify(header, rows[:-1])

    def testClocksAndOverlap(self):
        header, rows = sample()
        a, b = rows[13]["events"]
        a["begin_qpc"] = rows[12]["ref_qpc"]
        with self.assertRaisesRegex(ValueError, "outside publication"):
            verify(header, rows)
        a["begin_qpc"] += 1
        a["end_qpc"] = b["begin_qpc"]
        with self.assertRaisesRegex(ValueError, "did not overlap"):
            verify(header, rows)
        a["end_qpc"] += 1
        a["peer_end_ns"] = a["peer_begin_ns"]
        with self.assertRaisesRegex(ValueError, "Peer clock"):
            verify(header, rows)

    def testDatagramIdentity(self):
        class Duplicate:
            def recv(self, size):
                return b"\x00\x00\x00\x01\x00\x00\x00\x00" * 128
        with self.assertRaisesRegex(ValueError, "duplicate UDP"):
            payload(Duplicate(), 1, -2, True)

    def testExplicitUnicast(self):
        self.assertEqual(validate_pair("192.0.2.1", "192.0.2.2"), 4)
        self.assertEqual(validate_pair("2001:db8::1", "2001:db8::2"), 6)
        for a, b in (("::", "::1"), ("127.0.0.1", "::1"), ("0.0.0.0", "192.0.2.8"),
                     ("192.0.2.1", "192.0.2.1"), ("::1", "2001:db8::1"), ("192.0.2.1", "239.0.0.1")):
            with self.subTest(a=a, b=b), self.assertRaises(ValueError):
                validate_pair(a, b)


if __name__ == "__main__":
    unittest.main()
