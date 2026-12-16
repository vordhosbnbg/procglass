"""Model the device-wide execution and DRAM schedule fields, without producing a driver program."""

import hashlib
import json
from typing import NamedTuple


# Exact chip names in the host catalog, grouped by the inspected HWPM
# implementation. This is a comparison set, never a live device allowlist.
families = {
    "tu102": ("TU102", "TU104", "TU106"),
    "tu117": ("TU116", "TU117"),
    "ga100": ("GA100",),
    "ga102": ("GA102", "GA103", "GA104", "GA106", "GA107"),
    "gh100": ("GH100",),
    "ad102": ("AD102", "AD103", "AD104", "AD106", "AD107"),
    "gb100": ("GB100", "GB102"),
    "gb110": ("GB110", "GB112"),
    "gb202": ("GB202", "GB203", "GB205", "GB206", "GB207"),
    "gr100": ("GR100",),
}
targets = {chip: family for family, chips in families.items() for chip in chips}
Record = tuple[int, int, int]


class Fields(NamedTuple):
    routes: tuple[Record, ...]
    domains: tuple[tuple[int, tuple[int, ...]], ...]
    # Two record vectors in the separate 7/7 section. No interpretation
    # of the opaque execution descriptor or assumptions about driver order.
    separate: tuple[tuple[Record, ...], ...] = ()


def packEvent(source, mode, count, high=0):
    # The target packs four fields. Bits 12 through 18 remain clear.
    if not (0 <= source < 16 and 0 <= mode < 64 and 0 <= count < 4096 and 0 <= high < 8):
        raise ValueError("Invalid event fields")
    return (high << 29) | (source << 25) | (mode << 19) | count


def metricWords(selectors):
    # Four selector banks and two zero routing controls, six control pairs,
    # then four events. The observed execution sources each occupy one byte.
    if selectors not in ((0x1d,), (0x1e,), (0x2d,), (0x21,), (0x16, 0x17)):
        raise ValueError("Unexpected counter selectors")
    words = [int.from_bytes(bytes(selectors), "little"), 0, 0, 0, 0, 0]
    for i in range(6):
        words.extend((0xff00, (2 + i) << 24) if i < len(selectors) else (0, 0))
    words.extend(packEvent(i, 1, 1) if i < len(selectors) else 0 for i in range(4))
    return tuple(words)


def turingMemory():
    # Domain 5 interleaves four descending pairs across two banks.
    banks = [sum((start - delta) << (8 * i) for i, delta in enumerate((0, 1, 4, 5)))
             for start in (0x1d, 0x1b)]
    return (*banks, *(0 for _ in range(16)), *(packEvent(6, 2 * i, 3, 1) for i in range(1, 5)))


def metricFields(chip):
    family = targets.get(chip)
    if family is None:
        raise ValueError("Unknown metric target")
    memory = metricWords((0x16, 0x17))
    if family == "gb202":
        # Separate execution section. Never synthesize SM domains 4/25.
        vectors = tuple(tuple((base + 4 * i, int(base == 0xf6010 and i == 0), 0xffffffff)
                              for i in range(count)) for base, count in ((0xf6010, 4), (0xf6020, 2)))
        return Fields(((0x9a01e0, 0x6c1, 0x1ff1),), ((30, memory),), vectors)

    execution = (0x419b04, 0x80809c, 0x8080ff)
    dram = (0x9a01e0, 0xe1, 0xff1)
    if family in ("tu102", "tu117"):
        sm = metricWords((0x1e,))
        return Fields((execution, (0x9a0100, 0x7a1, 0xff1)), ((4, sm), (5, turingMemory()), (25, sm)))
    if family in ("ga102", "ad102", "ga100"):
        selector = 0x2d if family == "ga100" else 0x1d
    elif family == "gh100":
        selector = 0x1d
        execution = (0x424304, 0x8080809c, 0x808080ff)
        dram = (0x9a01e0, 0x5a1, 0xff1)
    elif family in ("gb100", "gb110", "gr100"):
        selector = 0x21
        execution = (0x424304, 0x808080b0, 0x808080ff)
        dram = (0x9a01e0, 0x6a1 if family == "gr100" else 0x561, 0x1ff1)
    else:
        raise ValueError("Missing metric model")
    sm = metricWords((selector,))
    return Fields((execution, dram), ((4, sm), (25, sm), (30, memory)))


def sourceTag(family, domain, group, lane):
    """Programmed source ID only. This does not predict the entire packet header."""
    if family not in ("ga102", "ad102") or domain not in (4, 25, 30):
        raise ValueError("Unreviewed source encoding")
    if domain == 30:
        prefix, groups = 0x600, 16
    elif family == "ga102":
        prefix, groups = 0x500, 8
    else:
        prefix, groups = 0x400, 16
    if not 0 <= group < groups or not 0 <= lane < 32:
        raise ValueError("Source would alias another group or lane")
    return prefix | (group << 5) | lane


def catalogDigest(catalog):
    # Use sorted chip names and integer fields only, independent of FlatBuffer
    # offsets, padding and table sharing.
    return hashlib.sha256(json.dumps(catalog, sort_keys=True, separators=(",", ":")).encode("ascii")).hexdigest()


# Independent reference from the pinned SDK comparison. Covers the target
# mapping and the fields above. It says nothing about a live driver program.
referenceDigest = "af60f2e8601381fde71126e07153d7c6ca5f87c33862b363a748b675a00161a9"


def verifyCatalog(observed=None):
    predicted = {chip: (family, metricFields(chip)) for chip, family in targets.items()}
    if observed is not None:
        if observed.keys() != predicted.keys():
            raise ValueError("Unexpected SDK chip catalog")
        for chip, expected in predicted.items():
            if observed[chip] != expected:
                raise ValueError(f"Metric fields or HWPM target differ on {chip}")
    if catalogDigest(predicted) != referenceDigest:
        raise ValueError("Metric model differs from the reference catalog")
    return predicted


if __name__ == "__main__":
    catalog = verifyCatalog()
    for family, chips in families.items():
        fields = catalog[chips[0]][1]
        print(f"target={family} chips={','.join(chips)} domains={','.join(str(d) for d, _ in fields.domains)} "
              f"separate_records={sum(map(len, fields.separate))}")
    print(f"verified_chips={len(catalog)} hwpm_targets={len(families)}")
