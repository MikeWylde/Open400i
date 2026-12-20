"""Reads `object_backup.py records` output and prints a sector for QEMU's
blkdebug to fail so that the last transaction group's first record commits
and its second record does not (check-transactions, 2026-12-14).

QEMU widens a write to whole 4 KiB blocks (8 sectors) before blkdebug sees
it, so a sector in the block where the first record ends would fail the
first record too. The sector printed is the second record's first sector in
a later block than the first record's last one.
"""
import sys

BLOCK = 8
rows = [line.split() for line in sys.stdin if line.strip()]
end = max(i for i, row in enumerate(rows) if row[3] == "SYSTEM/TXEND")
start = end
while start > 0 and int(rows[start - 1][1]) & 8:
    start -= 1
if end - start < 2:
    sys.exit("transaction group has fewer than two records: %r" % rows[start:end + 1])
second, third = int(rows[start + 1][0]), int(rows[start + 2][0])
first_last = second - 1
for sector in range(second, third):
    if sector // BLOCK > first_last // BLOCK:
        print(sector)
        break
else:
    sys.exit("the second record shares its 4 KiB blocks with the first: %r"
             % rows[start:end + 1])
