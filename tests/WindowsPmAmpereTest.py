"""Compare every native GA10x setting, request boundary and credit against the offline model."""

from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from WindowsPmAdaTest import credits
from windowsPmAda import programDigest
from windowsPmGa102 import counterSeed
from windowsPmProgram import generate


def expected(chip, graphics, memory):
    first = [32 * g + 2 + lane for g, mask in enumerate(graphics) for lane in range(6) if mask & (1 << lane)]
    sms = sorted(first + [slot + 6 for slot in first])
    dram = [32 * g + 2 + bit for g, mask in enumerate(memory) for bit in (0, 1) if mask & (1 << bit)]
    _, settings, requests = generate(counterSeed(chip), sms, dram)
    install = max(i for i, batch in enumerate(requests) if batch == (0, 0))
    start = next(i for i in range(install + 1, len(requests))
                 if [count for _, count in requests[i:i + 4]] == [1] * 4)
    return [programDigest(settings, requests), len(settings), len(requests), install, start,
            *credits(graphics + [0] * (7 - len(graphics)), memory + [0] * (6 - len(memory)))]


if __name__ == "__main__":
    cases = [("GA104", [15] * 6, [3] * 4), ("GA104", [15, 7, 0, 15, 13, 15], [3, 0, 3, 2]),
             ("GA106", [31] * 3, [3] * 3), ("GA106", [31, 27, 31], [3, 3]),
             ("GA107", [31, 31], [3, 3]), ("GA107", [30, 29], [1, 3])]
    report = subprocess.run([Path(sys.argv[1]).resolve(strict=True), "--ampere"], capture_output=True, check=True, text=True, timeout=15)
    for case, line in zip(cases, report.stdout.splitlines(), strict=True):
        values = expected(*case)
        if line.split() != list(map(str, values)):
            raise ValueError(f"{case} program mismatch: {line} vs {values}")
        print(case[0], values[1], "settings", values[2], "requests")
