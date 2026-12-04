#!/usr/bin/env python3
"""Seed or verify a raw test disk with a small named ELF catalog.

LBA 1 is the read smoke-test block and LBA 2 is written by the guest. LBA 8
contains the O4CAT001 catalog; payloads are sector-aligned from LBA 16.
"""

from pathlib import Path
import re
import sys

SECTOR = 512
DISK_BYTES = 12 * 1024 * 1024
MAX_IMAGE_BYTES = 2 * 1024 * 1024
MAX_PROGRAMS = 4
CATALOG_LBA = 8
FIRST_DATA_LBA = 16
OBJECT_LOG_FIRST_LBA = 16380


def fail(message: str) -> None:
    raise SystemExit(message)


verify = len(sys.argv) >= 3 and sys.argv[1] == "--verify"
args = sys.argv[2:] if verify else sys.argv[1:]
if not args:
    fail("usage: seed_qemu_disk.py IMAGE [--program NAME=ELF]... | --verify IMAGE [--program NAME=ELF]...")
image = Path(args[0])
program_args: list[str] = []
i = 1
while i < len(args):
    if args[i] != "--program" or i + 1 >= len(args):
        fail("expected repeated --program NAME=ELF arguments")
    program_args.append(args[i + 1])
    i += 2
if not 1 <= len(program_args) <= MAX_PROGRAMS:
    fail(f"provide 1 to {MAX_PROGRAMS} named ELF programs")

programs: list[tuple[str, bytes, int]] = []
next_lba = FIRST_DATA_LBA
names: set[str] = set()
for specification in program_args:
    name, separator, path = specification.partition("=")
    if not separator or not re.fullmatch(r"[A-Za-z0-9_.-]{1,15}", name):
        fail(f"invalid program name/path: {specification}")
    if name in names:
        fail(f"duplicate program name: {name}")
    names.add(name)
    payload = Path(path).read_bytes()
    if not payload or len(payload) > MAX_IMAGE_BYTES:
        fail(f"program {name} must contain 1 byte to 2 MiB")
    programs.append((name, payload, next_lba))
    next_lba += (len(payload) + SECTOR - 1) // SECTOR
if next_lba * SECTOR > DISK_BYTES:
    fail("program catalog exceeds the test disk size")
if next_lba > OBJECT_LOG_FIRST_LBA:
    fail("program payloads overlap the reserved Open400i object-log area")

catalog = bytearray(SECTOR)
catalog[:8] = b"O4CAT001"
catalog[8:12] = len(programs).to_bytes(4, "big")
for index, (name, payload, start_lba) in enumerate(programs):
    descriptor = 16 + index * 32
    name_bytes = name.encode("ascii")
    catalog[descriptor:descriptor + len(name_bytes)] = name_bytes
    catalog[descriptor + 16:descriptor + 24] = start_lba.to_bytes(8, "big")
    catalog[descriptor + 24:descriptor + 32] = len(payload).to_bytes(8, "big")

if verify:
    with image.open("rb") as disk:
        disk.seek(2 * SECTOR)
        actual = disk.read(SECTOR)
        disk.seek(CATALOG_LBA * SECTOR)
        actual_catalog = disk.read(SECTOR)
    expected = bytes((index & 0xFF) ^ 0xA5 for index in range(SECTOR))
    if actual != expected:
        fail("QEMU disk image does not contain the guest-written LBA 2 pattern")
    print("Host disk image confirms LBA 2 write")
    if actual_catalog != catalog:
        fail("disk program catalog does not match the selected ELF list")
    with image.open("rb") as disk:
        for name, payload, start_lba in programs:
            disk.seek(start_lba * SECTOR)
            if disk.read(len(payload)) != payload:
                fail(f"disk ELF payload does not match program {name}")
            print(f"Host disk image confirms ELF: {name}")
else:
    with image.open("wb") as disk:
        disk.truncate(DISK_BYTES)
        disk.seek(SECTOR)
        disk.write(bytes((index & 0xFF) ^ 0x5A for index in range(SECTOR)))
        disk.seek(CATALOG_LBA * SECTOR)
        disk.write(catalog)
        for _, payload, start_lba in programs:
            disk.seek(start_lba * SECTOR)
            disk.write(payload)
