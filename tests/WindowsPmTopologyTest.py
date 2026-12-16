"""Check the evidence required before inferring an NVIDIA counter layout."""

from contextlib import ExitStack, redirect_stdout
from io import StringIO
import json
from pathlib import Path
import sys
import unittest
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from windowsPmTopology import archive, audit, auditProfile, compareLayout, dramTags, identify, replay, smTags, verify


def fixture():
    # Synthetic offsets and values. No private profile required.
    settings = []
    for kind, tags in enumerate((smTags, dramTags), 1):
        for tag in sorted(tags):
            unit = tag & 255
            base = (kind * 256 + unit) * 512
            for i in range(34):
                settings.append((base + 4 * i, unit if i == 31 else kind, 0))
    for block in range(139):
        for i in range(6):
            settings.append(((block + 768) * 512 + 4 * i, 0, 0))
    return settings + [(0, 0, 0)] * 122


class NvidiaTopologyTest(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        stack.enter_context(redirect_stdout(StringIO()))

    def testIndependentPulses(self):
        mapping = verify()
        self.assertEqual(len(mapping), 80)
        self.assertEqual(mapping[2 * 32 + 2], 0)
        self.assertEqual(mapping[3], 38)
        self.assertEqual(audit(fixture(), mapping), (3128, 834))

    def testReadOnlyLayout(self):
        path = archive.with_name("windows-nvidia-layout-0.18.10.json")
        layout = json.loads(path.read_text(encoding="utf-8"))
        measured = verify()
        compareLayout(layout, measured)
        # Keep all counts and the complete slot set but swap two SM pairs.
        routes = layout["sm"]
        swapped = routes[2:4] + routes[:2] + routes[4:]
        with self.assertRaisesRegex(ValueError, "pulse"):
            compareLayout({**layout, "sm": swapped}, measured)
        for key, value in (("tpc", [61] + layout["tpc"][1:]), ("tpc", [63] * 7),
                           ("subp", [3] * 5 + [1]), ("fbpa", [1] * 5), ("fbp", 62),
                           ("sm", [[0, -1]] + routes[1:]), ("sm", [[0, 5]] + routes[1:]),
                           ("sm", [[0, 1]] + routes[1:]), ("sm", routes[:-1])):
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                compareLayout({**layout, key: value}, measured)

    def testSameCountDifferentLayout(self):
        ids = {tag & 255 for tag in smTags}
        with self.assertRaisesRegex(ValueError, "layout"):
            audit(fixture(), ids - {3} | {2})
        for row in (0, 31, 3128):
            with self.subTest(row=row), self.assertRaises(ValueError):
                data = fixture()
                address, value, mask = data[row]
                data[row] = (address, value + 1, mask)
                audit(data, ids)
        with self.assertRaisesRegex(ValueError, "pinned"):
            auditProfile(Path(__file__), ids)

    def testUnreliablePulses(self):
        phases = []
        for bit in range(14):
            for side in range(2):
                counts = {}
                for sm, tag in enumerate(sorted(smTags)):
                    code = sm | (((37 * sm + 17) % 128) << 7)
                    counts[tag] = 100 if (code >> bit) & 1 == side else 1
                phases.append(counts)
        self.assertEqual(len(identify(phases, False)[0]), 80)
        a, b = sorted(smTags)[:2]
        with self.assertRaisesRegex(ValueError, "Ambiguous"):
            identify([{**phases[1]}, *phases[1:]], False)
        with self.assertRaisesRegex(ValueError, "disagree"):
            identify([*phases[:14], phases[15], phases[14], *phases[16:]], False)
        for phase in phases:
            phase[b] = phase[a]
        with self.assertRaisesRegex(ValueError, "one-to-one"):
            identify(phases, False)

    def testMissingLaunch(self):
        with ZipFile(archive) as logs:
            worker = json.loads(logs.read("a.json"))
            worker["pulses"][0][1].pop(30)
            with self.assertRaisesRegex(ValueError, "schedule"):
                replay(logs.read("a.bin"), logs.read("a.log").decode(), logs.read("a-d3d.log").decode(),
                       worker, False)


if __name__ == "__main__":
    unittest.main()
