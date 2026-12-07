#!/usr/bin/env python3
"""List or copy out the stream files on an Open400i disk image.

    stream_files.py IMAGE list
    stream_files.py IMAGE get NAME OUTPUT

Reads the current directory copy (the valid one with the higher sequence;
see kernel/stream_file.c) and never writes to the image.
"""

from pathlib import Path
import sys

SECTOR = 512
FIRST_LBA = 24576
DIR_SECTORS = 32
DIR_BYTES = DIR_SECTORS * SECTOR


def fnv1a(data: bytes) -> int:
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def directory(image: bytes):
    best = None
    for copy in range(2):
        start = (FIRST_LBA + copy * DIR_SECTORS) * SECTOR
        raw = image[start:start + DIR_BYTES]
        if len(raw) < DIR_BYTES or raw[:8] != b"O4SF0001":
            continue
        cleared = raw[:20] + b"\0\0\0\0" + raw[24:]
        if int.from_bytes(raw[20:24], "big") != fnv1a(cleared):
            continue
        sequence = int.from_bytes(raw[8:16], "big")
        if best is None or sequence > best[0]:
            best = (sequence, raw)
    if best is None:
        return []
    raw = best[1]
    files = []
    for i in range(int.from_bytes(raw[16:20], "big")):
        e = raw[128 + i * 128:256 + i * 128]
        name = e[:64].split(b"\0")[0].decode("ascii")
        files.append((name, int.from_bytes(e[64:68], "big"),
                      int.from_bytes(e[68:72], "big"), int.from_bytes(e[72:76], "big")))
    return files


def main() -> None:
    if len(sys.argv) < 3 or sys.argv[2] not in ("list", "get"):
        raise SystemExit(__doc__)
    image = Path(sys.argv[1]).read_bytes()
    files = directory(image)
    if sys.argv[2] == "list":
        for name, size, _, owner in files:
            print(f"{name}\t{size}\towner {owner}")
        return
    if len(sys.argv) != 5:
        raise SystemExit(__doc__)
    for name, size, lba, _ in files:
        if name == sys.argv[3]:
            Path(sys.argv[4]).write_bytes(image[lba * SECTOR:lba * SECTOR + size])
            return
    raise SystemExit(f"no stream file {sys.argv[3]}")


main()
