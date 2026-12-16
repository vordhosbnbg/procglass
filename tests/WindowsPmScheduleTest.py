"""Offline GA102 generation and synthetic LOPC checks. No SDK or GPU required."""

import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import windowsPmAda as ada
import windowsPmGa102 as ga102
from windowsPmGa102 import checkProgram, checkSweep, triggerTicks
from windowsPmMetrics import families, metricFields, metricWords, packEvent, sourceTag, verifyCatalog
from windowsPmSchedule import Image, catalog, packSelectors, reconstruct
from windowsPmTarget import Target, metricOffsets


def sample(chip="GA102", identifier=7, marker=1):
    # A root with a marker, omitted field, numeric ID and name.
    return struct.pack("<I4s6Hi4I5s3x", 20, b"LOPC", 12, 16, 4, 0, 8, 12, 12,
                       marker, identifier, 4, 5, chip.encode("ascii"))


class WindowsPmScheduleTest(unittest.TestCase):
    def testOnlyIdentityIsMasked(self):
        image = Image(sample(), "GA102")
        self.assertEqual(image.normalized(), Image(sample("AB123", 15), "AB123").normalized())
        self.assertNotEqual(image.normalized(), Image(sample(marker=9), "GA102").normalized())
        with self.assertRaisesRegex(ValueError, "Chip name"):
            Image(sample(), "AB123")

    def testMalformedImages(self):
        for end in range(46):
            with self.subTest(length=end), self.assertRaises(ValueError):
                Image(sample()[:end], "GA102")
        for pos in (0, 4, 8, 16, 20, 32, 36):
            data = bytearray(sample())
            struct.pack_into("<I", data, pos, 0x7fffffff)
            with self.subTest(position=pos), self.assertRaises(ValueError):
                Image(data, "GA102")

    def testCatalogRequiresControls(self):
        line = b"image GA102 pair " + sample().hex().encode() + b"\n"
        with self.assertRaisesRegex(ValueError, "Incomplete SDK"):
            catalog(line)
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            catalog(line * 2)
        with self.assertRaisesRegex(ValueError, "Incomplete controls"):
            catalog(line + b"chips=1 single_pass=1 distinct=1\n")

    def testEventFieldsDoNotOverlap(self):
        self.assertEqual(packEvent(1, 2, 3), 0x02100003)
        self.assertEqual(packEvent(15, 63, 4095, 7), 0xfff80fff)
        for args in ((16, 0, 0), (0, 64, 0), (0, 0, 4096), (0, 0, 0, 8), (-1, 0, 0)):
            with self.assertRaises(ValueError):
                packEvent(*args)

    def testSelectorPacking(self):
        self.assertEqual(packSelectors([1, 0x04030201, 0x07060504, 0x03020100]), (0x76544321, 0x32100001))
        with self.assertRaises(ValueError):
            packSelectors([1, 2, 3, 0x08000000])

    def testSeparateRecordsAreBounded(self):
        image = Image(sample(), "GA102")
        offset = len(image.data)
        row = struct.pack("<IIQQ", 0x102, 3, 7, 9)
        header = struct.pack("<I", 2)
        with patch.object(image, "pointer", return_value=offset):
            image.data = sample() + header + row * 2
            self.assertEqual(image.recordVector(0, 3, (2,)), ((3, 7, 9), (3, 7, 9)))
            for vector in (struct.pack("<I", 3) + row * 3, header + row + row[:-1],
                           header + row + struct.pack("<IIQQ", 0x102, 3, 1 << 32, 9),
                           header + row + struct.pack("<IIQQ", 0, 3, 7, 9)):
                image.data = sample() + vector
                with self.assertRaises(ValueError):
                    image.recordVector(0, 3, (2,))

    def testMetricCatalogMatchesIndependentReference(self):
        catalog = verifyCatalog()
        self.assertEqual((len(catalog), len(families)), (27, 10))
        self.assertEqual(len({fields for _, fields in catalog.values()}), 7)
        self.assertEqual(sum(len(fields.domains) for _, fields in catalog.values()), 71)
        self.assertEqual(sum(len(fields.routes) for _, fields in catalog.values()), 49)
        with self.assertRaisesRegex(ValueError, "Unknown"):
            metricFields("AD105")
        catalog["AD102"] = catalog["GA102"]
        with self.assertRaisesRegex(ValueError, "AD102"):
            verifyCatalog(catalog)

    def testDifferentMemoryAndExecutionLayouts(self):
        turing = metricFields("TU117")
        self.assertEqual([domain for domain, _ in turing.domains], [4, 5, 25])
        self.assertEqual(turing.domains[0][1], turing.domains[2][1])
        self.assertEqual(turing.domains[1][1][:2], (0x18191c1d, 0x16171a1b))
        split = metricFields("GB205")
        self.assertEqual([domain for domain, _ in split.domains], [30])
        self.assertEqual(tuple(map(len, split.separate)), (4, 2))
        self.assertEqual(metricFields("GH100").domains, metricFields("GA102").domains)
        self.assertNotEqual(metricFields("GH100").routes, metricFields("GA102").routes)

    def testEqualSchedulesNeedDifferentSourceEncodings(self):
        self.assertEqual(metricFields("GA102"), metricFields("AD102"))
        for domain in (4, 25):
            self.assertNotEqual(sourceTag("ga102", domain, 0, 2), sourceTag("ad102", domain, 0, 2))
            # Aliasing if a consumer identifies a chip from the tag alone.
            self.assertEqual(sourceTag("ga102", domain, 0, 2), sourceTag("ad102", domain, 8, 2))
        self.assertEqual(sourceTag("ga102", 30, 5, 3), sourceTag("ad102", 30, 5, 3))
        for args in (("ga102", 4, 8, 2), ("ad102", 25, 16, 2), ("ad102", 30, 0, 32),
                     ("gh100", 4, 0, 2), ("ga102", 5, 0, 1)):
            with self.assertRaises(ValueError):
                sourceTag(*args)

    def testAdaProgramBoundariesAndIsolation(self):
        same = ada.candidate("AD102", [0x3e, 0x3e] + [0x3f] * 5, [3] * 6)
        self.assertEqual((len(same[1]), len(same[2])), (4090, 60))
        full = ada.candidate("AD102", [0x3f] * 12, [3] * 6)
        self.assertEqual((len(full[1]), len(full[2])), (6598, 81))
        self.assertEqual([i for i, batch in enumerate(full[2]) if batch == (0, 0)], [1, 30, 33])
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp) / "inputs"
            with self.assertRaisesRegex(ValueError, "dimensions"):
                ga102.desktopInputs(directory, ga102.counterSeed("AD102"), full, {})
            self.assertFalse(directory.exists())

    def testAdaDomainOrderAndSparseHighTags(self):
        seed = ga102.counterSeed("AD102")
        lanes = [block - 0x260000 // 512 for block in seed["fixed"]]
        self.assertEqual(lanes, [0, 1, 2, 3, 14, 15, 18, 19, 21, 20, 16, 17])
        # Domain 28 follows memory auxiliary blocks, domains 31/32 follow
        # the measured memory source. The two SM sweeps straddle group 8.
        blocks, _, _ = ada.unitOrder(seed, [2, 8, 258, 264], [2])
        second = blocks.index(seed["smBase"] + 8)
        self.assertEqual(blocks[second - 9:second], seed["fixed"][:-3])
        self.assertEqual(blocks[-5:], [seed["fixed"][-3], seed["dramBase"] + 1,
                                       seed["dramBase"] + 2, *seed["fixed"][-2:]])
        for chip in families["ad102"]:
            _, rows, _ = ada.candidate(chip, [1] + [0] * 7 + [1], [1])
            tags = [v for a, v, _ in rows if 0x180000 <= a < 0x240000 and a % 512 == 0x128]
            self.assertEqual(tags, [0x402, 0x502, 0x408, 0x508, 0x602])

    def testAdaMasksAndFamilyBounds(self):
        for chip, graphics, memory in (("AD105", [1], [1]), ("GA102", [1], [1]), ("AD102", [1] * 13, [1]),
                                       ("AD102", [0], [1]), ("AD102", [64], [1]), ("AD102", [True], [1]),
                                       ("AD102", [1], [1] * 7), ("AD102", [1], [0]), ("AD102", [1], [4])):
            with self.assertRaises(ValueError):
                ada.candidate(chip, graphics, memory)

    def testAdaLayoutInput(self):
        # Sparse graphics and memory groups. The route table is in logical,
        # not physical, order and the last group uses two nonadjacent TPCs.
        layout = dict(chip="AD102", gpc=0x801, tpc=[1] + [0] * 10 + [0x24],
                      fbp=0x21, fbpa=[1, 0, 0, 0, 0, 1], subp=[2, 0, 0, 0, 0, 3],
                      sm=[[11, 1], [11, 1], [0, 0], [0, 0], [11, 0], [11, 0]])
        data = json.dumps(layout).encode()
        inputs = ada.readInputs(io.BytesIO(data))
        self.assertEqual(inputs, ("AD102", layout["tpc"], layout["subp"]))
        self.assertEqual(ada.candidate(*inputs)[0], "")
        for change in (dict(chip="GA102"), dict(chip="AD105"), dict(gpc=1), dict(fbp=1), dict(fbpa=[1] * 6),
                       dict(tpc=[1] * 13), dict(sm=layout["sm"][:-2]), dict(sm=[[11, 0]] * 6),
                       dict(sm=[[11, 2]] * 2 + layout["sm"][2:]), dict(sm=[[11, 1], [11, True]] + layout["sm"][2:])):
            with self.subTest(change=change), self.assertRaises(ValueError):
                ada.layoutInputs(layout | change)
        for invalid in (b"", data[:-1], data.ljust(4097)):
            with self.assertRaises(ValueError):
                ada.readInputs(io.BytesIO(invalid))

    def testMetricOffsets(self):
        table = [4 * i for i in range(22)]
        tail = [4 * i for i in range(22, 28)]
        indices = [0, 1, 2, 3, 10, 11, 4, 12, 5, 13, 6, 14, 7, 15, 8, 16, 9, 17, *range(18, 28)]
        self.assertEqual(metricOffsets(table, tail), [4 * i for i in indices])
        for bad in (0, 111, 512):
            with self.assertRaises(ValueError):
                metricOffsets(table, tail[:-1] + [bad])

    def testReferenceTrigger(self):
        self.assertEqual(triggerTicks(108_000_000, 1_000_000_000), 10_800_000)
        for hz, scale in ((0, 1_000_000_000), (123, 1_000_000_000), (108_000_000, 1_000)):
            with self.assertRaises(ValueError):
                triggerTicks(hz, scale)

    def testFullProgramCoversSetupResetAndBatchOrder(self):
        settings = [(i, 1, 2) for i in range(4084)]
        batches = [(i, 3) for i in range(60)]
        packed = b"".join(struct.pack("<III", *s) for s in settings)
        packed += b"".join(struct.pack("<II", *b) for b in batches)
        with patch("windowsPmGa102.programDigest", hashlib.sha256(packed).hexdigest()):
            checkProgram(("", settings, batches))
            for i in (0, 1262, 3842, 4083):
                changed = settings.copy()
                changed[i] = (i, 1, 3)
                with self.assertRaisesRegex(ValueError, "differs"):
                    checkProgram(("", changed, batches))
            with self.assertRaisesRegex(ValueError, "differs"):
                checkProgram(("", settings, batches[::-1]))
            with self.assertRaisesRegex(ValueError, "dimensions"):
                checkProgram(("", settings, batches[:-1]))

    def testStandaloneBuildFromRepositoryInputs(self):
        # Give isolated Python only the generator, its replay helpers and
        # two public fixtures. No SDK analyzer, private build tree or probe.
        source = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            tools = root / "tools"
            evidence = root / "docs/performance"
            tools.mkdir()
            evidence.mkdir(parents=True)
            for part in ("PmGa102", "PmMetrics", "PmProgram", "PmTopology", "PmPackets", "PmCalibration",
                         "PmWorkers", "Gpu"):
                shutil.copyfile(source / "tools" / f"windows{part}.py", tools / f"windows{part}.py")
            for name in ("windows-nvidia-layout-0.18.10.json", "windows-nvidia-topology-0.18.8.zip"):
                shutil.copyfile(source / "docs/performance" / name, evidence / name)
            output = root / "inputs"
            process = subprocess.run([sys.executable, "-I", "-B", str(tools / "windowsPmGa102.py"),
                                      "--desktop-inputs", str(output)], cwd=root, env=dict(os.environ, PATH=""),
                                     capture_output=True, text=True, timeout=30)
            self.assertEqual(process.returncode, 0, process.stderr)
            self.assertIn("verified_settings=4084 verified_batches=60", process.stdout)
            self.assertEqual({p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in output.iterdir()},
                             ga102.headerDigests)

    def testBuiltinSelectorsAndNegativeControl(self):
        with self.assertRaises(ValueError):
            metricWords((0x17, 0x16))
        seed, program, layout = ga102.buildReference()
        self.assertEqual(program[0], "")
        # Drop the write input without changing the program dimensions.
        address, value, mask = seed["dram"][0]
        seed["dram"][0] = address, value & 255, mask
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "inputs"
            with self.assertRaisesRegex(ValueError, "Unrecognized GA102 output WindowsCounterSeed"):
                ga102.desktopInputs(output, seed, program, layout)
            self.assertFalse(output.exists())

    def testDesktopExportChecksAllHeadersBeforeWriting(self):
        program = ("private board identity", [(4, 5, 6)], [(0, 1)])
        profile = ga102.encode(('constexpr char expectedGpu[] = "";\n', *program[1:]))
        headers = {"WindowsCounterProfile.inc": profile, "WindowsCounterSeed.inc": b"seed",
                   "WindowsCounterLayout.inc": b"layout"}
        pins = {name: hashlib.sha256(data).hexdigest() for name, data in headers.items()}
        with (tempfile.TemporaryDirectory() as tmp, patch.object(ga102, "checkProgram"),
              patch.object(ga102, "seedHeader", return_value=b"seed"),
              patch.object(ga102, "layoutHeader", return_value=b"layout"),
              patch.object(ga102, "headerDigests", pins)):
            directory = Path(tmp) / "inputs"
            for name in headers:
                with self.subTest(header=name), patch.dict(pins, {name: "invalid"}):
                    with self.assertRaisesRegex(ValueError, "Unrecognized GA102 output"):
                        ga102.desktopInputs(directory, {}, program, {})
                    self.assertFalse(directory.exists())
            ga102.desktopInputs(directory, {}, program, {})
            self.assertEqual({p.name: p.read_bytes() for p in directory.iterdir()}, headers)
            with self.assertRaises(FileExistsError):
                ga102.desktopInputs(directory, {}, program, {})

    def testNativeInputsMatchModel(self):
        root = Path(__file__).resolve().parents[1]
        inputs = root / "src/collect/windows/ampere"
        layout = ga102.readLayout(root / "docs/performance/windows-nvidia-layout-0.18.10.json")
        self.assertEqual((inputs / "WindowsCounterLayout.inc").read_bytes(), ga102.layoutHeader(layout))
        self.assertEqual((inputs / "WindowsCounterSeed.inc").read_bytes(), ga102.seedHeader(ga102.counterSeed()))

    def testDesktopPinsMatchBuild(self):
        cmake = (Path(__file__).resolve().parents[1] / "cmake/WindowsNvidia.cmake").read_text(encoding="utf-8")
        for digest in ga102.headerDigests.values():
            self.assertIn(digest, cmake)

    def testUnknownTargetRejectedBeforeDecoding(self):
        with self.assertRaisesRegex(ValueError, "pinned"):
            Target(Path(__file__))

    def testCorrectSizeAloneCannotVerifySweep(self):
        seed = dict(constants=dict(beforeMetrics=[(1, 2, 3)] * 3), smBase=256, dramBase=512,
                    sm=[(0, 0, 0)] * 28, dram=[(0, 0, 0)] * 28)
        with self.assertRaisesRegex(ValueError, "differs"):
            checkSweep(seed, range(80), range(12))

    def testTemplateCannotSupplyTranslatedValues(self):
        template = [(4 * i, None, 100 + i) for i in range(28)]
        seed = dict(constants=dict(beforeMetrics=[None, None, (1, 2, 3)]), sm=template.copy(), dram=template.copy())
        records = [(8, 1, 2), (12, 3, 4)]
        sm = {i: i + 1 for i in range(22)}
        dram = {i: i + 31 for i in sm}
        reconstruct(seed, records, sm, dram)
        self.assertEqual(seed["constants"]["beforeMetrics"], [*records, (1, 2, 3)])
        for name, values in (("sm", sm), ("dram", dram)):
            self.assertEqual(seed[name], [(4 * i, values.get(i), 100 + i) for i in range(28)])
        del sm[0]
        with self.assertRaises(ValueError):
            reconstruct(seed, records, sm, dram)


if __name__ == "__main__":
    unittest.main()
