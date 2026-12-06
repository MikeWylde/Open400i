#!/usr/bin/env python3
"""Simulate a power loss that leaves a partial object record header."""

from pathlib import Path
import sys

SECTOR = 512
LOG_FIRST = 16384
LOG_END = 24576


def be32(value: bytes) -> int:
    return int.from_bytes(value, "big")


def be64(value: bytes) -> int:
    return int.from_bytes(value, "big")


def fnv1a(state: int, data: bytes) -> int:
    for byte in data:
        state = ((state ^ byte) * 16777619) & 0xFFFFFFFF
    return state


def fail(message: str) -> None:
    raise SystemExit(message)


if len(sys.argv) != 2:
    fail("usage: inject_torn_object_tail.py DISK_IMAGE")

disk_path = Path(sys.argv[1])
with disk_path.open("r+b") as disk:
    cursor = LOG_FIRST
    expected_sequence = 1
    while cursor + 1 < LOG_END:
        disk.seek(cursor * SECTOR)
        header = disk.read(SECTOR)
        if len(header) != SECTOR:
            fail("disk image is truncated in the object log")
        if header == bytes(SECTOR):
            break
        if header[:8] != b"O4OBJ001":
            fail(f"invalid object record at LBA {cursor}")
        data_length = be32(header[12:16])
        version = header[11]
        if version not in (1, 2, 3, 4):
            fail(f"unsupported object record version at LBA {cursor}")
        sequence = be32(header[16:20]) if version >= 2 else be64(header[16:24])
        expected_hash = be32(header[24:28])
        if sequence != expected_sequence or data_length > 16384:
            fail(f"invalid object sequence/length at LBA {cursor}")
        data_sectors = (data_length + SECTOR - 1) // SECTOR
        hash_header = bytearray(header)
        hash_header[24:28] = bytes(4)
        actual_hash = fnv1a(2166136261, hash_header)
        data_lba = cursor + 1
        disk.seek(data_lba * SECTOR)
        data = disk.read(data_sectors * SECTOR)
        if len(data) != data_sectors * SECTOR:
            fail("disk image is truncated in an object payload")
        actual_hash = fnv1a(actual_hash, data)
        commit_lba = data_lba + data_sectors
        disk.seek(commit_lba * SECTOR)
        commit = disk.read(SECTOR)
        if (len(commit) != SECTOR or commit[:8] != b"O4COM001" or
                be64(commit[8:16]) != sequence or be32(commit[16:20]) != expected_hash or
                actual_hash != expected_hash):
            fail(f"object record at LBA {cursor} is not committed")
        cursor = commit_lba + 1
        expected_sequence += 1

    if cursor + 1 >= LOG_END:
        fail("object log has no room for torn-tail recovery check")
    disk.seek(cursor * SECTOR)
    disk.write(b"O4OBJ001" + bytes(SECTOR - 8))
    disk.flush()
print(f"Injected incomplete object header at LBA {cursor}")
