"""Check stable work-item identities and references in the ProcGlass roadmap."""

import re
import sys
from pathlib import Path


def checkRoadmap(text: str) -> list[str]:
    items = {}
    references = []
    errors = []
    section = ""
    for number, line in enumerate(text.splitlines(), start=1):
        if line.startswith("## "):
            section = line[3:].strip()
        if line.startswith("### R-"):
            heading = re.fullmatch(r"### (R-[0-9]{3,}) · (.+)", line)
            if not heading:
                errors.append(f"line {number}: expected a stable ID and title")
                continue
            itemId = heading.group(1)
            if itemId in items:
                errors.append(f"line {number}: {itemId} also appears on line {items[itemId]}")
            items[itemId] = number
            if section not in {"Pending", "In progress", "Blocked", "Exploration", "Done"}:
                errors.append(f"line {number}: status section missing for {itemId}")
        else:
            references.extend((number, itemId) for itemId in re.findall(r"\bR-[0-9]+\b", line))
    for number, itemId in references:
        if itemId not in items:
            errors.append(f"line {number}: unresolved reference {itemId}")
    if not items:
        errors.append("roadmap contains no work items")
    return errors


if __name__ == "__main__":
    roadmap = Path(__file__).resolve().parents[1] / "docs" / "ROADMAP.md"
    errors = checkRoadmap(roadmap.read_text(encoding="utf-8"))
    if errors:
        print("\n".join(errors), file=sys.stderr)
        sys.exit(1)
    print("Roadmap IDs and references verified.")
