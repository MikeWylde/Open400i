#!/usr/bin/env python3
"""Test helper: flip one byte of one object's value in an object backup.

  damage_backup_object.py BACKUP NAME [OFFSET]

Used by the checks to hand the kernel a damaged kernel record (for example
SYSTEM/AUDIT) through tools/object_backup.py restore. OFFSET defaults to 8,
just past the 8-byte magic of the kernel's own records.
"""

import base64
import json
from pathlib import Path
import sys

if len(sys.argv) not in (3, 4):
    raise SystemExit(__doc__)
path = Path(sys.argv[1])
name = sys.argv[2].upper()
offset = int(sys.argv[3]) if len(sys.argv) == 4 else 8
data = json.loads(path.read_text())
for entry in data["objects"]:
    if entry["name"] == name:
        value = bytearray(base64.b64decode(entry["value"]))
        if offset >= len(value):
            raise SystemExit(f"{name} has only {len(value)} bytes")
        value[offset] ^= 0x01
        entry["value"] = base64.b64encode(bytes(value)).decode("ascii")
        path.write_text(json.dumps(data, indent=1) + "\n")
        print(f"Damaged byte {offset} of {name}")
        break
else:
    raise SystemExit(f"{name} is not in {path}")
