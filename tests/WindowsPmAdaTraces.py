"""Graphics facts from Kayfabe 921c39444faede8c36e69eef50f8aa5103328378.

The offline tests retain only physical masks and logical SM pairs. Neither
recording measures the framebuffer layout or contains a counter program.
Run this file with the two original local traces to verify the transcription.
"""

import argparse
from hashlib import sha256
from pathlib import Path
import struct
from typing import NamedTuple


class Graphics(NamedTuple):
    chip: str
    gpc: int
    tpc: tuple[int, ...]
    # One (logical GPC, local TPC ordinal) per pair, in recorded SM order.
    pairs: tuple[tuple[int, int], ...]
    physical: tuple[int, ...] | None


# traces/ad102_boot1.bin, driver 575.51.03. No CHIPLET_GPC_MAP reply.
ad102 = Graphics("AD102", 0xffe, (0, 62, 62) + (63,) * 9, (
    (2, 0), (3, 0), (4, 0), (5, 0), (6, 0), (7, 0), (8, 0), (9, 0), (10, 0),
    (0, 1), (1, 1), (2, 2), (3, 2), (4, 2), (5, 2), (6, 2), (7, 2), (8, 2), (9, 2), (10, 2),
    (0, 3), (1, 3), (2, 4), (3, 4), (4, 4), (5, 4), (6, 4), (7, 4), (8, 4), (9, 4), (10, 4),
    (0, 0), (1, 0), (2, 1), (3, 1), (4, 1), (5, 1), (6, 1), (7, 1), (8, 1), (9, 1), (10, 1),
    (0, 2), (1, 2), (2, 3), (3, 3), (4, 3), (5, 3), (6, 3), (7, 3), (8, 3), (9, 3), (10, 3),
    (0, 4), (1, 4), (2, 5), (3, 5), (4, 5), (5, 5), (6, 5), (7, 5), (8, 5), (9, 5), (10, 5),
), None)

# traces/real_ad104/grfs_probe_real_ad104_4070.txt, driver 580.159.04.
ad104 = Graphics("AD104", 0x1d, (62, 0, 63, 63, 63) + (0,) * 7, (
    (1, 0), (2, 0), (3, 0), (0, 1), (1, 2), (2, 2), (3, 2), (0, 3), (1, 4), (2, 4), (3, 4),
    (0, 0), (1, 1), (2, 1), (3, 1), (0, 2), (1, 3), (2, 3), (3, 3), (0, 4), (1, 5), (2, 5), (3, 5),
), (0, 2, 3, 4))


def checked(path, size, digest):
    with path.open("rb") as stream:
        data = stream.read(size + 1)
    if len(data) != size or sha256(data).hexdigest() != digest:
        raise ValueError(f"{path} differs from the pinned trace")
    return data


def order(data, stride, capacity):
    sms, tpcs = struct.unpack_from("<HH", data, capacity * stride)
    if sms != tpcs * 2 or not 0 < sms <= capacity:
        raise ValueError("Invalid recorded SM population")
    rows = [struct.unpack_from("<HHH", data, i * stride) for i in range(sms)]
    for a, b in zip(rows[::2], rows[1::2], strict=True):
        if a[2] != 0 or b != (*a[:2], 1):
            raise ValueError("Invalid recorded SM pair")
    return tuple(row[:2] for row in rows[::2])


def readBoot(path):
    data = checked(path, 1140256, "85f0544b89b05ad2f285fd0dc996a786758d51641f847500dcaab2e3f94ac0b6")
    # Engine zero of the 575 static floorsweeping (0x20800a26) and SM order
    # (0x20800a22) replies. These offsets are specific to the pinned file.
    mask, *tpcs = struct.unpack_from("<13I", data, 157312)
    return Graphics("AD102", mask, tuple(tpcs), order(data[186928:], 14, 240), None)


def readProbe(path):
    data = checked(path, 95440, "69d162e6205d6de039912f6333685d1dd602a33d4d5ef42fab03e0c8f40cd4cc")
    lines = data.decode("utf-8").splitlines()

    def replies(command):
        for line in lines:
            if line.startswith(f"CTRL cmd={command:#x} status=0x00000000 "):
                yield bytes.fromhex(line.split(" out=")[1])

    mask, = struct.unpack_from("<I", next(replies(0x2080122a)), 16)
    masks = dict(struct.unpack_from("<II", row, 16) for row in replies(0x2080122b))
    groupMap = next(replies(0x20803801))
    if struct.unpack_from("<II", groupMap) != (mask.bit_count(), 0):
        raise ValueError("Missing GPC map")
    physical = []
    for i in range(mask.bit_count()):
        kind, status, logical, group = struct.unpack_from("<4I", groupMap, 8 + 20 * i)
        if (kind, status, logical) != (2, 0, i):
            raise ValueError("Invalid GPC mapping")
        physical.append(group)
    return Graphics("AD104", mask, tuple(masks[i] for i in range(12)),
                    order(next(replies(0x2080121b)), 18, 512), tuple(physical))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("boot", type=Path)
    parser.add_argument("probe", type=Path)
    args = parser.parse_args()
    for expected, observed in ((ad102, readBoot(args.boot)), (ad104, readProbe(args.probe))):
        if expected != observed:
            raise ValueError(f"{expected.chip} graphics data mismatch")
        print(f"{expected.chip} masks=verified sms={2 * len(expected.pairs)} "
              f"chiplet_map={'verified' if expected.physical else 'unrecorded'}")
