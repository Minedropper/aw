#!/usr/bin/env python3
"""Generate a synthetic WAV library for soak tests and local development.

The soak job needs a library that is large enough to exercise rotation rules but
small enough to create on a fresh CI agent in seconds, so the tracks are
synthesised rather than fetched. Each file gets a distinct pitch, level and
length so loudness analysis, cue detection and separation rules all have real
variation to work with.
"""

from __future__ import annotations

import argparse
import math
import random
import struct
from pathlib import Path

SAMPLE_RATE = 48_000


def write_wav(path: Path, seconds: float, frequency: float, level_db: float) -> None:
    frames = int(SAMPLE_RATE * seconds)
    amplitude = 10.0 ** (level_db / 20.0)
    attack = SAMPLE_RATE * 0.05
    release = SAMPLE_RATE * 0.25

    data = bytearray()
    for i in range(frames):
        envelope = min(1.0, i / attack, (frames - i) / release)
        # A second partial keeps the spectrum from being a pure sine, which
        # makes the loudness and true-peak numbers more representative.
        sample = math.sin(2 * math.pi * frequency * i / SAMPLE_RATE) \
            + 0.3 * math.sin(4 * math.pi * frequency * i / SAMPLE_RATE)
        value = int(max(-1.0, min(1.0, amplitude * envelope * sample / 1.3)) * 32767)
        data += struct.pack("<hh", value, value)

    payload = bytes(data)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as handle:
        handle.write(b"RIFF" + struct.pack("<I", 36 + len(payload)) + b"WAVEfmt ")
        handle.write(struct.pack("<IHHIIHH", 16, 1, 2, SAMPLE_RATE, SAMPLE_RATE * 4, 4, 16))
        handle.write(b"data" + struct.pack("<I", len(payload)) + payload)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True, type=Path, help="output directory")
    parser.add_argument("--count", type=int, default=24, help="number of tracks")
    parser.add_argument("--jingles", type=int, default=6, help="number of jingles")
    parser.add_argument("--seconds", type=float, default=8.0, help="nominal track length")
    parser.add_argument("--seed", type=int, default=1, help="seed, for reproducible runs")
    args = parser.parse_args()

    random.seed(args.seed)

    for index in range(args.count):
        write_wav(
            args.out / f"track_{index:03d}.wav",
            seconds=args.seconds * random.uniform(0.7, 1.3),
            frequency=180.0 * (1.0 + 0.05 * index),
            level_db=-22.0 + random.uniform(-4.0, 4.0),
        )

    for index in range(args.jingles):
        write_wav(
            args.out / "jingles" / f"jingle_{index:02d}.wav",
            seconds=random.uniform(2.0, 4.0),
            frequency=600.0 + 80.0 * index,
            level_db=-14.0,
        )

    print(f"wrote {args.count} tracks and {args.jingles} jingles to {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
