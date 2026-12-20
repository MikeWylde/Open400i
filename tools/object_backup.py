#!/usr/bin/env python3
"""Back up and restore the Open400i object store of a raw QEMU disk image.

  object_backup.py save IMAGE BACKUP      write every live object to BACKUP
  object_backup.py list BACKUP            print what a backup holds
  object_backup.py restore IMAGE BACKUP   replace the image's object store
  object_backup.py tail IMAGE             print the LBA of the log's end (tests)
  object_backup.py records IMAGE          print each committed record (tests)

The backup is JSON: a format tag, then one entry per live object with its
name, owner and group IDs, authority flags, and value (base64). Restore
rebuilds the store from scratch as one fresh bank of version 4 records with a
format 4 selector, so it also brings back profiles, passwords, settings, job
logs and the audit log (everything under SYSTEM/). The program catalog and
everything below the object store are left alone. Run it only while QEMU is
not using the image.

This reads the on-disk format described in docs/object-storage-v1.md; it is
an Open400i tool, not an IBM i SAVLIB/RSTLIB equivalent.
"""

import base64
import json
from pathlib import Path
import struct
import sys

SECTOR = 512
RECORD_LOG: list = []  # (header LBA, flags, operation, name) of each record read
SELECTOR_FIRST = 16380
BANK_FIRST = (16384, 20480)
BANK_SECTORS = 4096
MAX_RECORDS = 1024
MAX_VALUE = 16384
NAME_BYTES = 32
OBJECT_MAGIC = b"O4OBJ001"
COMMIT_MAGIC = b"O4COM001"
SELECTOR_MAGIC = b"O4BANK01"
SELECTOR_FORMATS = (1, 2, 3, 4)
V4_FLAG_MASK = 1 | 2 | 4
GROUP_NEXT = 8  # selector format 4: more records of this group follow
BACKUP_FORMAT = "open400i-object-backup-1"


def fail(message: str) -> None:
    raise SystemExit(message)


def fnv(data: bytes, value: int = 2166136261) -> int:
    for byte in data:
        value ^= byte
        value = (value * 16777619) & 0xFFFFFFFF
    return value


class Disk:
    def __init__(self, path: Path):
        self.path = path
        self.data = bytearray(path.read_bytes())
        if len(self.data) < (BANK_FIRST[1] + BANK_SECTORS) * SECTOR:
            fail(f"{path}: too small to hold an object store")

    def read(self, lba: int) -> bytes:
        return bytes(self.data[lba * SECTOR:(lba + 1) * SECTOR])

    def write(self, lba: int, sector: bytes) -> None:
        assert len(sector) == SECTOR
        self.data[lba * SECTOR:(lba + 1) * SECTOR] = sector

    def save(self) -> None:
        self.path.write_bytes(self.data)


def read_selector(disk: Disk, slot: int):
    sector = disk.read(SELECTOR_FIRST + slot)
    if not any(sector):
        return None
    cleared = bytearray(sector)
    cleared[20:24] = b"\0\0\0\0"
    if (sector[:8] != SELECTOR_MAGIC or sector[16] > 1 or sector[17] & ~1
            or sector[18] != 0 or sector[19] not in SELECTOR_FORMATS
            or fnv(bytes(cleared)) != struct.unpack(">I", sector[20:24])[0]):
        return None
    return struct.unpack(">Q", sector[8:16])[0], sector[16]


def canonical(name: str) -> bool:
    return name == name.upper() and 0 < len(name) < NAME_BYTES


def replay(disk: Disk) -> dict:
    """Returns {name: (owner, group, flags, value)} as the kernel would mount it."""
    return replay_with_tail(disk)[0]


def replay_with_tail(disk: Disk):
    """Like replay(), plus the LBA where the next record's header would go."""
    selectors = [read_selector(disk, 0), read_selector(disk, 1)]
    valid = [s for s in selectors if s is not None]
    if not valid:
        if any(any(disk.read(SELECTOR_FIRST + slot)) for slot in (0, 1)):
            fail("no valid bank selector; refusing to guess")
        bank = 0
    else:
        bank = max(valid)[1]
    first = BANK_FIRST[bank]
    end = first + BANK_SECTORS
    objects: dict = {}
    cursor = first
    latest = 0
    records = 0
    pending: list = []  # records of a group whose last record is not yet seen
    group_start = None
    while cursor + 1 < end and records < MAX_RECORDS:
        header = disk.read(cursor)
        if not any(header):
            break
        version = header[11]
        flags = header[10]
        if (struct.unpack(">I", header[28:32])[0] != 64 or not 1 <= version <= 4
                or (version < 3 and flags != 0) or (version == 3 and flags & ~1)
                or (version == 4 and flags & ~(V4_FLAG_MASK | GROUP_NEXT))
                or header[:8] != OBJECT_MAGIC):
            break
        operation = header[8]
        name_length = header[9]
        length = struct.unpack(">I", header[12:16])[0]
        if version >= 2:
            sequence = struct.unpack(">I", header[16:20])[0]
        else:
            sequence = struct.unpack(">Q", header[16:24])[0]
        if version == 4:
            owner, group = struct.unpack(">HH", header[20:24])
        elif version >= 2:
            owner, group = struct.unpack(">I", header[20:24])[0], 0
        else:
            owner, group = 0, 0
        sectors = (length + SECTOR - 1) // SECTOR
        if (operation not in (1, 2) or name_length == 0 or name_length >= NAME_BYTES
                or length > MAX_VALUE or (operation == 2 and length != 0)
                or sequence != latest + 1 or cursor + sectors + 2 > end):
            break
        name = header[32:32 + name_length].decode("ascii", "replace")
        if not canonical(name):
            break
        cleared = bytearray(header)
        cleared[24:28] = b"\0\0\0\0"
        value_hash = fnv(bytes(cleared))
        value = bytearray()
        for block in range(sectors):
            sector = disk.read(cursor + 1 + block)
            value_hash = fnv(sector, value_hash)
            value += sector
        commit = disk.read(cursor + 1 + sectors)
        expected = struct.unpack(">I", header[24:28])[0]
        if (commit[:8] != COMMIT_MAGIC or struct.unpack(">Q", commit[8:16])[0] != sequence
                or struct.unpack(">I", commit[16:20])[0] != expected or value_hash != expected):
            break
        RECORD_LOG.append((cursor, flags, operation, name))
        record = (operation, name, (owner, group, (flags & V4_FLAG_MASK) if version >= 3 else 0,
                                    bytes(value[:length])))
        if version == 4 and flags & GROUP_NEXT:
            if not pending:
                group_start = (cursor, latest, records)
            pending.append(record)
        else:
            for operation_, name_, entry in pending + [record]:
                if operation_ == 2:
                    objects.pop(name_, None)
                else:
                    objects[name_] = entry
            pending = []
        latest = sequence
        records += 1
        cursor += sectors + 2
    if pending:
        # A group cut off before its last record: the kernel drops it too.
        cursor, latest, records = group_start
    return objects, cursor


def save(image: Path, backup: Path) -> None:
    objects = replay(Disk(image))
    entries = [{"name": name, "owner": owner, "group": group, "flags": flags,
                "value": base64.b64encode(value).decode("ascii")}
               for name, (owner, group, flags, value) in sorted(objects.items())]
    backup.write_text(json.dumps({"format": BACKUP_FORMAT, "objects": entries},
                                 indent=1) + "\n")
    print(f"Saved {len(entries)} objects from {image} to {backup}")


def load_backup(backup: Path) -> list:
    data = json.loads(backup.read_text())
    if data.get("format") != BACKUP_FORMAT:
        fail(f"{backup}: not an Open400i object backup")
    entries = data["objects"]
    names = set()
    for entry in entries:
        name = entry["name"]
        value = base64.b64decode(entry["value"], validate=True)
        if (not canonical(name) or name in names or len(value) > MAX_VALUE
                or not 0 <= entry["owner"] <= 0xFFFF or not 0 <= entry["group"] <= 0xFFFF
                or entry["flags"] & ~V4_FLAG_MASK):
            fail(f"{backup}: bad entry {name!r}")
        names.add(name)
        entry["bytes"] = value
    return entries


def restore(image: Path, backup: Path) -> None:
    entries = load_backup(backup)
    disk = Disk(image)
    for lba in range(SELECTOR_FIRST, BANK_FIRST[1] + BANK_SECTORS):
        disk.write(lba, bytes(SECTOR))
    needed = sum((len(e["bytes"]) + SECTOR - 1) // SECTOR + 2 for e in entries)
    if len(entries) > 128 or needed >= BANK_SECTORS:
        fail(f"{backup}: too large for one object-store bank")
    cursor = BANK_FIRST[0]
    for sequence, entry in enumerate(entries, start=1):
        value = entry["bytes"]
        name = entry["name"].encode("ascii")
        header = bytearray(SECTOR)
        header[:8] = OBJECT_MAGIC
        header[8] = 1
        header[9] = len(name)
        header[10] = entry["flags"]
        header[11] = 4
        header[12:16] = struct.pack(">I", len(value))
        header[16:20] = struct.pack(">I", sequence)
        header[20:24] = struct.pack(">HH", entry["owner"], entry["group"])
        header[28:32] = struct.pack(">I", 64)
        header[32:32 + len(name)] = name
        value_hash = fnv(bytes(header))
        sectors = (len(value) + SECTOR - 1) // SECTOR
        padded = value + bytes(sectors * SECTOR - len(value))
        for block in range(sectors):
            sector = padded[block * SECTOR:(block + 1) * SECTOR]
            value_hash = fnv(sector, value_hash)
            disk.write(cursor + 1 + block, sector)
        header[24:28] = struct.pack(">I", value_hash)
        disk.write(cursor, bytes(header))
        commit = bytearray(SECTOR)
        commit[:8] = COMMIT_MAGIC
        commit[8:16] = struct.pack(">Q", sequence)
        commit[16:20] = struct.pack(">I", value_hash)
        disk.write(cursor + 1 + sectors, bytes(commit))
        cursor += sectors + 2
    selector = bytearray(SECTOR)
    selector[:8] = SELECTOR_MAGIC
    selector[8:16] = struct.pack(">Q", 1)
    selector[19] = 4
    selector[20:24] = struct.pack(">I", fnv(bytes(selector)))
    disk.write(SELECTOR_FIRST, bytes(selector))
    disk.save()
    print(f"Restored {len(entries)} objects from {backup} into {image}")


def main() -> None:
    args = sys.argv[1:]
    if len(args) == 3 and args[0] == "save":
        save(Path(args[1]), Path(args[2]))
    elif len(args) == 3 and args[0] == "restore":
        restore(Path(args[1]), Path(args[2]))
    elif len(args) == 2 and args[0] == "tail":
        # For tests (2026-12-06): where the next append writes its header.
        print(replay_with_tail(Disk(Path(args[1])))[1])
    elif len(args) == 2 and args[0] == "records":
        # For tests (2026-12-14): "LBA FLAGS put|delete NAME" per record, in
        # log order, including groups that never completed.
        replay_with_tail(Disk(Path(args[1])))
        for lba, flags, operation, name in RECORD_LOG:
            print(f"{lba} {flags} {'put' if operation == 1 else 'delete'} {name}")
    elif len(args) == 2 and args[0] == "list":
        for entry in load_backup(Path(args[1])):
            print(f"{entry['name']:<32} owner={entry['owner']:<5} group={entry['group']:<5} "
                  f"flags={entry['flags']} bytes={len(entry['bytes'])}")
    else:
        fail(__doc__)


if __name__ == "__main__":
    main()
