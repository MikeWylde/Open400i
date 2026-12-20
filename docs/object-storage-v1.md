# Open400i object storage, version 1

This document defines the first guest-visible object store. The format and
system calls are Open400i interfaces; they are not IBM i object formats or MI.

## Scope and limits

- Two checksummed selector sectors occupy LBAs 16380–16381. Object log bank 0
  occupies LBAs 16384–20479 and bank 1 occupies LBAs 20480–24575 on the current
  first 12 MiB of the disk (64 MiB since 2026-12-06, 256 MiB since 2026-12-07; stream files use the
  rest). Program payloads seeded by the host must end by LBA 16380.
- A name is either `NAME` or `LIBRARY/NAME`. Each component has 1–15 ASCII
  letters, digits, `_`, `-`, or `.`. Names are case-insensitive and stored in
  uppercase.
- The store holds at most 128 live objects (32 before 2026-12-06;
  `OPEN400I_OBJECT_MAX_COUNT`). The disk format is unchanged. Each value is at most 16384
  bytes (4096 before selector format 3, 2026-12-06). Each append-only bank supports up to 1024 committed operations.
- Kernel callers may store values of up to 131072 bytes under one name
  (selector format 4; 65536 from 2026-12-06, 131072 since 2026-12-10): the
  object holds the first 16384 bytes and hidden parts `NAME#2` to `NAME#8`
  (`NAME#4` before 2026-12-10) the rest (see "Record groups" below). Each
  hidden part takes one of the 128 places in the store. Kernels before
  2026-12-10 do not accept parts `#5` to `#8`, so a disk with a value over
  65536 bytes needs this kernel or a later one. MI programs still see the
  16384-byte limit.
  Delete records consume log space; the kernel compacts live objects into the
  inactive bank when the active bank fills.
- The kernel rebuilds an in-memory index by scanning the log at every boot.
  The first blank sector ends the log. A malformed or incomplete tail is
  ignored; new writes replace that tail. Read or device errors fail mounting.
- After a read or write error the failing call returns -5, and the next call
  mounts the store again (2026-12-06; before that the store refused every
  call until reboot). The remount replays the log like a boot, so the same
  torn-tail rules apply. Compaction never remounts part-way: a failure there
  leaves the previous bank selected, and the remount uses it.

## Record layout

## Record groups and values in parts (selector format 4)

Bit 3 of header byte 10 on a version 4 record means "more records of this
group follow". Replay holds such records back and applies the whole group
only when the group's last record (bit clear) has committed; a group cut
off by a crash or a storage error is dropped as a whole, and the next
append starts at the group's first header. A group must fit in the active
bank: the kernel compacts first when it does not, so a group never spans a
compaction. A value in parts forms a group of at most 16 records.

### Transactions (2026-12-14)

A command that writes several objects (CRTPF and CRTLF, the record
commands, SQL statements, SAVLIB/RSTLIB, message files, authorities,
authorization lists, profile commands, DLTOBJ and DLTLIB) runs as one
transaction: every record it writes carries the group bit, and the kernel
closes the group with a terminator, a delete of `SYSTEM/TXEND` (a name no
object has), so replay applies the command's writes together or not at
all. A group holds at most 96 records. A longer transaction, or one that
must compact the bank, closes its group there and goes on in a new one;
each piece is still whole. If a write fails, the store does not mount
again until the command ends, and the next mount drops the unfinished
group. A kernel from before 2026-12-14 holds groups of at most 16 records
and would drop a longer one as a torn tail, so a store written by this
kernel must not go back to an older one.

A value larger than 16384 bytes is written as one group: parts
`NAME#2` to `NAME#8` (16384 bytes each, the last shorter), deletes
of parts a shorter value no longer needs, and the object `NAME` itself, last,
with the first 16384 bytes and the object's owner, group and authority.
Parts belong to owner 0 and carry no authority; `#` is not a name
character for callers, so a part cannot be read, written, deleted or
listed on its own. Reading `NAME` returns its value followed by its parts'
values; deleting it deletes its parts in the same group; listings show the
object once with its whole size. A name needs room for the two extra
characters, so an object with a value in parts has a name of at most 29
characters (-7 otherwise). Format 3 kernels would apply half a group, so
they must refuse a format 4 store; format 1 to 3 selectors are rewritten
as 4 at mount.

All integer fields are big-endian. Every record consists of one header sector,
zero or more data sectors, and one commit sector. Values are padded with zeroes
to a sector boundary. Records are appended in sequence order.

Each selector sector contains `O4BANK01`, a 64-bit generation at bytes 8–15,
active bank number at byte 16, flags at byte 17, format version at bytes
18–19, and an FNV-1a checksum at bytes 20–23. Format 1 was written until
2026-12-06; this kernel writes format 2 and, at mount, rewrites any valid
format 1 selector as format 2 with the same generation, bank and flags (the
older slot first). Kernels from before then accept only format 1, so they
refuse to mount the store rather than replay records they do not
understand. Flag bit 0 means the selected
bank was reused and may have stale sectors after its current log end. In that
case appends write the next blank end marker before committing each record so
replay cannot interpret an older bank tail as current data. Recovery chooses
the valid selector with the highest generation.

The header sector contains `O4OBJ001` at bytes 0–7, operation at byte 8 (1 for
put, 2 for delete), name length at byte 9, reserved byte 10, record version at
byte 11, and value length at bytes 12–15. Version 1 stores its 64-bit sequence
at bytes 16–23 and has no owner field; these legacy records mount as
administrator-owned. Version 2 stores a 32-bit sequence at bytes 16–19 and
owner user ID at bytes 20–23. Version 3 uses the same sequence and owner fields
as version 2 and uses bit 0 of byte 10 for public-read authority. Version 4
stores a 32-bit sequence at bytes 16–19, 16-bit owner ID at bytes 20–21, and
16-bit group ID at bytes 22–23. In version 4, bit 0 of byte 10 grants public
read, bit 1 grants read to the object's group, and bit 2 (2026-12-06) lets
the group replace the value. A kernel from before bit 2 would stop replay at
such a record and append over the rest of the log; the format 2 selector
(above) makes those kernels refuse the store instead. All versions store the
FNV-1a checksum at bytes 24–27, header length 64 at bytes 28–31, and canonical
name at bytes 32–63.
All remaining bytes are zero. The checksum is calculated over the full header
with the checksum field zeroed, followed by every full padded data sector.

The commit sector contains `O4COM001`, sequence number, and checksum at bytes
0–19. It is written last. Recovery applies a record only when the header,
sequence, payload checksum, and commit sector all validate. This makes an
interrupted final append invisible while preserving earlier records. This
prototype assumes a successful 512-byte block write is atomic enough for its
commit-sector check; stronger device guarantees and explicit flush ordering
remain future storage work.

Since 2026-12-06 value data moves in transfers of up to 32 sectors (reads,
replay hashing, compaction copies, and the data part of an append), sent as
up to four 8-sector commands that are in flight together. The
device may write the sectors of one transfer in any order, which is safe
because none of them is visible until the commit sector names their hash.
The header, the end marker, the commit, and the selectors are single-sector
commands, each issued only after the previous command returned. The
on-disk format did not change.

Leftovers of a crash (2026-12-06). An append cut off by a power loss can
leave its data sectors (and even its header) past the tail that the next
mount finds; because data is written before the header, the tail sector
itself may be blank while sectors after it are not. Until the log has
grown past them, those leftovers could be read as a torn tail at every
boot, and since they hold user data, a value crafted to look like a record
could even be replayed as one. So after every mount, appends that end
within one maximum record (35 sectors) of the mounted tail also write the
blank end marker before their commit, as appends into a reused bank always
do. The model test enumerates every crash point of a workload that
compacts (each write lands whole or torn, then power is lost) and checks
that every object shows the last completed state or the one in flight, that
new writes work, and that the next mount finds a clean tail. It found this
case.

Compaction first writes the older selector so both valid selectors identify
the current bank. It then copies live values to the other bank and writes a
newer selector for that bank. If the copy or final selector write fails,
recovery still chooses the old bank. The old bank remains available until the
next compaction. This does not reclaim bad sectors or provide a general
filesystem.

## Current system calls

The syscall numbers extend Open400i MI ABI v1:

| Call | Inputs | Result |
| --- | --- | --- |
| `OBJECT_PUT` | name pointer/length, value pointer/length | 0 or negative errno |
| `OBJECT_GET` | name pointer/length, output pointer/capacity | byte count or negative errno |
| `OBJECT_DELETE` | name pointer/length | 0 or negative errno |
| `OBJECT_LIST` | output pointer/capacity in bytes | entry count or negative errno |
| `GETUID` | none | current job user ID |
| `OBJECT_PUBLIC_READ` | name pointer/length, enabled (0 or 1) | 0 or negative errno |
| `OBJECT_GROUP_READ` | name pointer/length, enabled (0 or 1) | 0 or negative errno |

The list buffer is a sequence of 40-byte entries: 32 bytes of NUL-padded name,
4-byte big-endian value length, and 4 reserved zero bytes. The kernel checks all
user pointers against the current ELF's mapped readable or writable regions.
The current boot has a profile picker followed by a password check. On first
use, each built-in profile sets its own password; the kernel stores a salted
PBKDF2-HMAC-SHA256 verifier (10,000 rounds) in the kernel-owned
`SYSTEM/PROFILES` object, never the plaintext password. On first boot it creates
that object with the
`STUDENT` (ID 1000, group 10) and `GUEST` (ID 2000, group 10) profiles; later
boots load and checksum-validate that persistent profile table. Choose a
stored profile and enter its password before the job menu; ID 0 is reserved for
administrative kernel access. New objects belong to their creating ID. Only
the owner or administrator can replace, delete, or change authority. By
default, only the owner or administrator can read an object; the owner can
enable public-read authority, which also makes the object visible in other
users' lists. Owners can also grant read/list access to the object's group,
and optionally the right to replace its value (group change); group members
can never delete the object or change its authority or owner. `GETUID` lets programs
inspect their assigned identity; programs cannot choose it. This is a local
learning login only: profiles are built-in and the first person to initialize
each one can enroll its password. The salt derives from the virtual-platform
timebase rather than a cryptographic random source; the KDF parameters and
kernel handling are not suitable for real accounts or an adversarial host.
Group write authorities, profile administration and recovery, concurrent
callers, and locking remain future work.

## Verification

`make check-object-storage` creates the persistent profile object, writes an
object and grants its group read authority as `STUDENT`, stops QEMU, injects an
incomplete next-record header into the raw disk, then starts QEMU as `GUEST`.
The second boot must load the existing profiles, enroll `GUEST`'s password,
ignore the incomplete tail, read and list the object using a lowercase name,
and confirm that `GUEST` cannot delete it or change its authority. A third boot
checks the stored `GUEST` password before running the reader again. This
exercises profile persistence, password verification, recovery, group read, and
owner enforcement on QEMU vSCSI. The host model separately checks public access
and group membership across compaction.

`make check-object-store-model` uses an in-memory sector device to fill the
record limit, simulate a failed selector switch, remount the old bank, corrupt
the newest selector checksum and verify fallback, perform both bank rotations,
and verify the last value after remount. It also injects torn payload and commit
sectors, then verifies that neither incomplete write replaces an earlier
committed object. The model also checks empty and maximum-size values,
malformed names, missing objects, capacity limits, and the 32-live-object
bound.

`make check-profile-store-model` checks first-boot profile creation, reload,
password enrollment and verification, shared group membership, and rejection
of a corrupted profile-table checksum.
