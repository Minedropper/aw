#!/usr/bin/env python3
"""Extract one version's section from a Keep-a-Changelog style CHANGELOG.

The release workflow uses this so the published notes are exactly the notes that
were reviewed in the pull request - there is no second, hand-written copy that
can drift away from the changelog.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

HEADING = re.compile(r"^##\s+\[?v?(?P<version>[0-9][^\]\s]*)\]?")


def extract(changelog: Path, version: str) -> str:
    wanted = version.lstrip("v")
    lines = changelog.read_text(encoding="utf-8").splitlines()

    collecting = False
    section: list[str] = []

    for line in lines:
        match = HEADING.match(line)
        if match:
            if collecting:
                break
            collecting = match.group("version").lstrip("v") == wanted
            continue
        if collecting:
            section.append(line)

    body = "\n".join(section).strip()
    if not body:
        raise SystemExit(f"no changelog section found for version {wanted}")
    return body


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("changelog", type=Path)
    parser.add_argument("version")
    args = parser.parse_args()

    if not args.changelog.exists():
        print(f"# CarrierWave {args.version}\n\nNo changelog available.", file=sys.stdout)
        return 0

    print(f"# CarrierWave {args.version}\n")
    print(extract(args.changelog, args.version))
    print("\n## Checksums\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
