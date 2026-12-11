# Open400i kernel record formats

Updated: 2026-12-06

These are the records the kernel keeps as objects in the object store (see
[object storage v1](object-storage-v1.md) for the log, banks, and selectors
underneath). All are Open400i's own formats, not IBM i formats. Integers are
big-endian. "FNV" means 32-bit FNV-1a (offset 2166136261, prime 16777619)
over every preceding byte of the record, stored as the last 4 bytes.

Everything below lives in the `SYSTEM` library, which only the kernel can
use: MI calls with a user ID get -13 and listings omit it. Per-profile records
are attributed to their profile (object owner = profile user ID) so that
`DLTUSRPRF` finds and discards them.

## Upgrade rules

The kernel reads every older version listed here and writes only the newest.
An upgrade therefore happens the first time a record is saved (the profile
table at the first boot), and **an older kernel cannot read the disk
afterwards**. `make check-format-migration` builds the kernel from commit
`1be8cc9` and verifies the upgrade from its formats.

| Record | Object name | Current | Also reads |
| --- | --- | --- | --- |
| Profile table | `SYSTEM/PROFILES` | v4 `O4PROF04` | v1 `O4PROF01`, v2 `O4PROF02`, v3 `O4PROF03` |
| Job queue | `SYSTEM/QUEUE<uid>` | v3 `O4QUE003` | v1 `O4QUE001`, v2 `O4QUE002` |
| Job log (ring) | `SYSTEM/LOG<uid>_<slot>` | `O4JOB001` + flag bits | legacy `SYSTEM/JOB<uid>` |
| Job status index | `SYSTEM/JOBIDX<uid>` | v2 `O4JIDX02` | v1 `O4JIDX01` |
| Message queue | `SYSTEM/MSGQ<uid>` | `O4MSGQ01` | (none) |
| Library marker | `<LIB>/_LIB` | `O4LIB001` | (none) |
| System settings | `SYSTEM/SETTINGS` | `O4SET001` | (none) |

## Object backup file (host side)

Written by `tools/object_backup.py save` (2026-12-06): JSON with
`"format": "open400i-object-backup-1"` and an `objects` list of
`{name, owner, group, flags, value}` (value in base64). `restore` writes
them as version 4 records with sequences from 1 into bank 0 and a format 3
selector (format 2 before the 16 KiB change) with generation 1, after zeroing both selectors and both banks.

## Stream files (disk area, not objects)

Since 2026-12-06 (`kernel/stream_file.c`). The area starts at LBA 24576,
right after the object banks, and ends at the end of the disk: LBA 524288
on a 256 MiB disk (since 2026-12-07), LBA 131072 on a 64 MiB one; the kernel
reads the last sector of a 256 MiB disk to tell them apart. A 12 MiB disk has
none. Files hold up to 32 MiB (4 MiB before 2026-12-07). All numbers are
big-endian.

| LBA | Contents |
|---|---|
| 24576 | Directory copy A, 32 sectors |
| 24608 | Directory copy B, 32 sectors |
| 24640 to the end | File data: one contiguous, sector-aligned extent per file |

A directory copy is 16 KiB: a 128-byte header (`O4SF0001`, sequence (8),
entry count (4), FNV-1a checksum of the whole copy with this field read as 0
(4), zeros) and then 128 bytes per file, up to 120: the name (NUL-padded to
64 bytes), size (4), first LBA (4, 0 for an empty file), owner user ID (4,
0 = system), the directory sequence of its last write (8), zeros.

Writing a file puts its data in a free extent first (the old data stays in
place), then writes the whole changed directory to the copy that is not
current: odd sequences to A, even ones to B. Mounting takes the valid copy
(magic, checksum, names, extents in range and not overlapping) with the
higher sequence. So a crash leaves the old or the new file, never a mix,
and a directory that never was written (zeros) reads as an empty area.
`tools/seed_qemu_disk.py --file NAME=PATH` writes copy A with sequence 1;
`tools/stream_files.py` lists or copies out files.

## Object store selectors

See object-storage-v1.md. Selector format 2 (2026-12-06) replaces format 1
at mount; older kernels refuse format 2, which keeps them from replaying a
log that holds group-change records. Format 3 (2026-12-06, later the same
day) allows values up to 16384 bytes instead of 4096; it replaces formats 1
and 2 at mount the same way, and a format-2 kernel refuses it rather than
treating a large record as a torn tail and writing over it. The record
layout itself did not change: the data length field was always 32 bits.

## Profile table, `SYSTEM/PROFILES`

v4 header (24 bytes, 2026-12-06): magic `O4PROF04` (8), version 4 (4),
count (4), next user ID (4), reserved (4). Up to 8 entries of 224 bytes:

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 4 | user ID (1-65535) |
| 4 | 4 | group ID (1-65535) |
| 8 | 8 | name, A-Z 0-9 `_`, NUL-padded |
| 16 | 16 | password salt (all zero = no password yet) |
| 32 | 32 | password verifier |
| 64 | 4 | flags: 1 security administrator, 2 disabled, 4 password expired |
| 68 | 4 | consecutive failed sign-ons |
| 72 | 4 | UTC date the password was set, YYYYMMDD (0 = not known; since 2026-12-06, earlier tables have 0 here) |
| 76 | 4 | reserved |
| 80 | 3 x 48 | password history, newest first: salt (16) then verifier (32); an all-zero salt is an empty slot |

Then FNV. The next-user-ID counter must exceed every user ID in the table and
never decreases, so deleted IDs are not reused. The verifier is one
PBKDF2-HMAC-SHA256 block with 10,000 iterations over the password and salt;
the salt is derived from the user ID, group, name, and the timebase when the
password is set. This is for a local learning VM, not real accounts.

v3 (`O4PROF03`, version 3): the same header and the first 80 bytes of each
entry, with no history. It is rewritten as v4 at boot with empty histories
(`profile_store_init()` returns 3).

v2 (`O4PROF02`): 16-byte header (magic, version, count), up to 4 entries of
the first 64 bytes above, then FNV. v1 (`O4PROF01`): the same 16-byte header
(version 1, count 2), two 16-byte entries (user ID, group ID, name), FNV, and no
passwords. Both migrate with no flags and
gain a `SECADM` profile (user ID 100, group 1, no password); the next user ID
becomes max(3000, highest ID + 1).

## Job queue, `SYSTEM/QUEUE<uid>`

v3: header (20 bytes) magic `O4QUE003`, next job ID (4), count (4), job-log
ring cursor (4, 0-3). Up to 4 entries of 24 bytes: job ID (4), name (16,
NUL-terminated catalog program or script object name), flags (4: 1 held,
2 command script, bits 16-27 the job's `TIMLMT` in seconds, 1-3600, or 0
for the system limit). Then FNV. Kernels before 2026-12-06 reject an entry
with limit bits set.

v2 (`O4QUE002`): same header, 20-byte entries without flags. v1
(`O4QUE001`): 16-byte header without the ring cursor.

The job-ID counter is shared by queued and direct runs. A job is removed from
the queue only after its log is saved, so a crash in between runs it again
(at-least-once).

## Job log, `SYSTEM/LOG<uid>_<slot>`

Four slots per profile form a ring; the queue record's cursor names the next
slot to overwrite. Header (44 bytes): magic `O4JOB001` (8), job ID (4), exit
status (4), run status (4), flags (4: 1 exit status valid, 2 output
truncated, 4 command script, 8 ended by `ENDJOB` before it ran, 16 finish
time present), name (16), output length (4). Then up to 2048 bytes of
captured output. With flag 16, two more words follow the output: the UTC
date the log was saved as YYYYMMDD (e.g. 20261206) and the time as HHMMSS.
Logs from earlier kernels lack the flag and the words. No checksum: a
damaged log only affects its display.

The legacy single log `SYSTEM/JOB<uid>` (same layout) from older kernels is
still shown by `DSPJOB` when no ring entry matches.

## Job status index, `SYSTEM/JOBIDX<uid>`

Header (12 bytes): magic `O4JIDX02` (8), count (4). Up to 32 entries of 36
bytes, oldest first: job ID (4), exit status (4), job log flags (4, as
above), name (16, NUL-padded), finish date (4, YYYYMMDD, 0 = unknown),
finish time (4, HHMMSS). Then FNV. v1 (`O4JIDX01`) has 28-byte entries
without the two time words; they are read as unknown times and the index
is rewritten as v2 at the next job (`make check-jobidx-upgrade`). Written after each job log save;
when full, the oldest entry is dropped. A missing or damaged index is
rebuilt from the next job on (best effort; the job log is the primary
record). Disks from earlier kernels simply have no index until a job runs.

## Message queue, `SYSTEM/MSGQ<uid>`

Header (12 bytes): magic `O4MSGQ01` (8), count (4). Up to 8 entries of 96
bytes: flags (4: 1 read), sender user ID (4; 0 is the kernel, named
`*SYSTEM`), sender name (8, NUL-padded), text (80, NUL-terminated). Then FNV. When full, the oldest read message is
dropped; if all are unread, a `*SYSTEM` notice replaces the oldest unread
`*SYSTEM` notice, and other sends are refused (the record format is
unchanged).

## System settings, `SYSTEM/SETTINGS`

Kernel-owned (owner 0), one per system. 20 bytes: magic `O4SET001` (8),
program time limit in seconds (4, 1-3600), minimum password length (1,
4-32; 0 means the default 4), password flags (1; bit 0 = a digit is
required), password expiry in days (2, 0-366; 0 = never), FNV. Records written before 2026-12-06 have
zeros in bytes 12-15, which read as the default rules, so no conversion is
needed; an older kernel ignores the new bytes. A missing record means the
defaults (2 s, length 4, no digit). A damaged one is reported at boot
("System settings damaged; defaults used.") and replaced at the next
`CHGTIMLMT` or `CHGPWDRULE`, which write all fields; if the write fails,
nothing changes.

## System reply list, `SYSTEM/RPYLIST`

Kernel-owned, one per system (2026-12-06). Magic `O4RPL001` (8), entry
count (4, 0-16), entries in ascending sequence order, FNV over everything
before it. Entry (44 bytes): sequence number (4, 1-9999), message ID (8:
`*ANY` or three letters and four digits, zero-filled), compare text (20,
zero-filled; empty matches every message), reply (12: `*DFT` or up to 10
uppercase characters, zero-filled). A missing record is an empty list; a
damaged one is reported by `WRKRPYLE`, refused for changes ("The reply
list is damaged; nothing changed."), and makes inquiries ask the operator.

## Security audit log, `SYSTEM/AUDIT`

Kernel-owned (owner 0), one per system (2026-12-06). Header (16 bytes):
magic `O4AUD001` (8), sequence number of the next event (4, starts at 1),
entry count (4, at most 64). Entries of 40 bytes, oldest first: sequence
(4), date YYYYMMDD (4, 0 when the clock was unavailable), time HHMMSS (4),
event code (4), actor user ID (4, 0 for none), detail (4), actor name (8,
NUL-padded, copied at write time so it survives profile deletion), subject
profile name (8, NUL-padded or empty). Then FNV over everything before it.
When 64 entries are kept, the oldest is dropped. A missing log starts
empty; a damaged one is reported, replaced, and its first entry is event 13.

Event codes: 1 sign-on, 2 wrong password, 3 profile disabled by failed
sign-ons, 4 sign-on to a disabled profile, 5 password set or changed by its
owner, 6 `CRTUSRPRF` (detail: new user ID), 7 `RESETPWD`, 8 `ENABLE`,
9 `DISABLE`, 10 `DLTUSRPRF` (detail: retired user ID), 11 `CHGTIMLMT`
(detail: seconds), 12 `SIGNOFF`, 13 log replaced, 14 boot recovery of
`SECADM` (detail 1 when it had to be re-created), 15 `CHGPWDRULE`, 16 private
authority granted (subject: profile, detail: 1 `*USE` or 2 `*CHANGE`), 17
private authority revoked, 18 `CRTAUTL`, 19 `DLTAUTL` (subject: the list
name's first 8 characters), 20 `ADDAUTLE` (subject: profile, detail:
level), 21 `RMVAUTLE` (subject: profile), 22 `SECAUTL` (subject: list,
detail 1 secured or 0 released). Codes are stored on disk and must not be
renumbered.

## Private authorities, `SYSTEM/PRVAUT`

Kernel-owned, one per system, present only while there are grants
(2026-12-06). Header (12 bytes): magic `O4PA0001` (8), entry count (4,
1-64). Entries of 40 bytes: canonical object name (32, uppercase,
zero-filled), user ID (4, 1-65535), level (1: 1 `*USE`, 2 `*CHANGE`),
three zero bytes. Then FNV over everything before it. Mounting drops
entries whose object no longer exists and rewrites the table. A table that
fails these checks grants nothing (only owner, group and public rules
apply) and is replaced at the next grant or revoke. An older kernel ignores
the table, so on an older kernel private grants simply do not apply.

Level 3 (2026-12-06) marks an object secured by an authorization list:
the user ID field then holds the list's ID from `SYSTEM/AUTL`. Each object
has at most one such entry. Mounting keeps it only while that list exists
(or while `SYSTEM/AUTL` is damaged, so that a repair cannot silently drop
the link). An older kernel ignores the table entirely.

## Authorization lists, `SYSTEM/AUTL`

Kernel-owned, present only while a list exists (2026-12-06). Header (16
bytes): magic `O4AL0001` (8), next list ID (4), list count (4, 1-8). Then
per list 152 bytes: name (10, uppercase, blank-padded, starting with a
letter), two zero bytes, list ID (4, never reused while the table is
intact), owner user ID (4), entry count (4, 0-16), then 16 entries of user
ID (4) and level (4: 1 `*USE`, 2 `*CHANGE`), unused ones zero. Then FNV
over everything before it. A table that fails these checks grants nothing;
`DSPAUTL` says so. Creating a new list then replaces it, and first drops
every level-3 link in `SYSTEM/PRVAUT`, so a new list cannot reuse an old
ID and inherit objects.

## Record file, `<LIB>/<FILE>` (user-owned)

Written by `CRTPF` (2026-12-06). Header (16 bytes): magic `O4PF0001` (8),
record length (4, 1-128), slot count (4). Then the slots, each a status
byte (1 active, 0 deleted) followed by the record padded with blanks to the
record length. Then FNV over everything before it. At most
(131072 - 20) / (1 + record length) slots (65536 before 2026-12-10, 16384 before 2026-12-06, 4096 before format 3; a file over 16384 bytes is stored in hidden parts, see object-storage-v1.md); the RRN is the slot number from 1.
A file that fails these checks is refused ("Not a record file, or the file
is damaged.") and never rewritten.

Keyed files (`CRTPF ... KEYLEN(k)`, 2026-12-06) use magic `O4PF0002` and a
20-byte header: the same three fields, then the key length (4, 1 to the
record length). The key is the first k bytes of each record and is unique
among live records. Capacity is (131072 - 24) / (1 + record length). A file
keeps the version it was created with.

Files with fields (`CRTPF ... FIELDS()`, 2026-12-06) use magic `O4PF0003`
and a header of 24 + 12 x fields bytes: record length, slot count, key
length, field count (4 each; 1-8 fields), then per field a name (10,
uppercase, blank-padded), a type byte (`A` text, `S` signed number, `L`
date, `T` time and `Z` timestamp since 2026-12-06) and a length byte (1-128 for `A`, 1-9 for `S`, 10
for `L`, 8 for `T`, 19 for `Z`). An `L` field holds `YYYY-MM-DD`, a real day from
0001-01-01 to 9999-12-31; a `T` field (2026-12-06) holds `HH:MM:SS`, from
00:00:00 to 23:59:59; a `Z` field holds `YYYY-MM-DD-HH.MM.SS`, both parts
valid. Older kernels refuse a file with a `Z` field as damaged. The field lengths must add up to
the record length, and the key length must be 0 or end exactly at a field
boundary. An `S` field holds digits, right-aligned with leading zeros, and
may start with `-`. Capacity is (131072 - header - 4) / (1 + record length).
An older kernel reports such a file as damaged and does not change it.

Keyed files with fields (2026-12-07) use magic `O4PF0004`: `CRTPF ...
KEYFLD()` naming other than just the first field, `*DESCEND`, or
`UNIQUE(*NO)`, and any file that a logical file is built over (CRTLF turns
an `O4PF0003` file into this format, records unchanged). Header: record
length, slot count, the file's own key length, field count, key field count
(0-8), flags (bit 0: the key is unique), logical file count (0-8) and 4
zero bytes (4 each, 40 bytes); then 16 bytes per field (name 10, type,
length, decimal places, 3 zero bytes); then 8 key bytes, one
per key field in key order: the field's index, plus 0x80 when the field
sorts descending; then 48 bytes per logical file built over this file (its
name, 32 bytes, uppercase and blank-padded; flags, bit 0 unique; key field
count; 8 key bytes as above; 6 zero bytes). Then the slots and FNV as
before. In this format an `S` key field sorts by value (so -20 comes before
250); equal keys sort by RRN. Every write (through the file or any of its
logical files) checks the file's own key if it is unique and the key of
each unique logical file. Older kernels refuse the file as damaged.

Decimal places (2026-12-10): `CRTPF ... FIELDS(PRICE:S7.2)` makes an
`O4PF0004` file (with the same key it would otherwise have had) and puts 2
in the field's decimal-places byte. Only `S` fields have places, at most
their digit count. The record still holds just the digits (`0001250` for
12.50); the places say where the point goes when the field is typed,
shown or read by SQL and programs. Kernels before 2026-12-10 refuse a file
with places as damaged.

## Logical file, `<LIB>/<NAME>` (user-owned)

Written by `CRTLF` or SQL `CREATE INDEX` (2026-12-07): magic `O4LF0001`,
the physical file's name length (4), its name, then FNV over everything
before it. The key itself is in the physical file's header (above), under
the logical file's name, so a logical file whose entry is missing there is
reported as damaged. Reading or writing through a logical file loads the
physical file and uses the logical file's key; records are always stored in
the physical file. `DLTOBJ` of a logical file takes its entry out of the
physical file first; a physical file with entries cannot be deleted.

## Data queue, `<LIB>/<NAME>` (user-owned)

Written by `CRTDTAQ` (2026-12-06). Header (16 bytes): magic `O4DQ0001` (8),
maximum entry length (4, 1-128), entry count (4). Then the entries, oldest
first, each a length (2, at most the maximum) and maximum-length bytes
(unused bytes zero). Then FNV over everything before it. At most
(16384 - 20) / (2 + maximum length) entries (4096 before format 3). Receiving moves the remaining
entries forward and rewrites the object. A queue that fails these checks is
refused ("Not a data queue, or the queue is damaged.").

Keyed queues (`CRTDTAQ ... KEYLEN(k)`, 2026-12-06) use magic `O4DQ0002`
and put the key length (1-32, at most the maximum) in the upper 16 bits of
the maximum-length word; everything else is the same. A `O4DQ0001` queue
with a non-zero key length is damaged. The key is the first k bytes of
each entry, blank-padded; keys need not be unique.

## Message file, `<LIB>/<NAME>` (user-owned)

Written by `CRTMSGF` (2026-12-11). Text: the line `O4MF0001`, then one
line per message description in the order added: the ID (7 characters),
a blank, the severity as two digits, a blank, and the text (up to 80
bytes, no line feeds). At most 100 descriptions; lines end with LF.

## Save file, `<LIB>/<NAME>` (user-owned)

Written by `SAVLIB` (2026-12-06). Header (28 bytes): magic `O4SF0001` (8),
saved library name (16, uppercase, zero-filled), object count (4). Then per
object: name length (1, 1-15, the part after `LIB/`), authority flags (1: 1
public read, 2 group read, 4 group change), two zero bytes, value length
(4), the name, the value. Then FNV over everything before it. The entries
must end exactly at the checksum. `RSTLIB` and `DSPSAVF` refuse anything
else ("Not a save file, or the save file is damaged.").

When that image does not fit in one object (16384 bytes), `SAVLIB`
(2026-12-06) cuts it into 2-8 parts. Part 1 is the save file object, part
N (2-8) the object `<LIB>/<NAME>.N`. Each part: magic `O4SF0002` (8),
library name (16), part number (2), part count (2), length of the whole
image (4), FNV of the whole image (4), a slice of the image (up to 16344
bytes), FNV over the part. Restoring checks every part and then the whole
image, so a missing, damaged or foreign part is refused. Parts are written
last to first, part 1 last; parts left over from an earlier, larger save
are deleted afterwards.

Several libraries (2026-12-11, `SAVLIB LIB(a b ...)`, 2-8 libraries) use
magic `O4SF0003`: library count (1), three zero bytes, the library names
(16 bytes each, uppercase, zero-filled), object count (4), then the entries
as above except that the entry's third byte is its library's position in
the list (0-7). The FNV and the parts work the same way. A save of one
library is still `O4SF0001`.

## Library marker, `<LIB>/_LIB`

12 bytes: magic `O4LIB001` (8) and the owning user ID (4). The object's owner
field and the embedded ID must match for the library to count as existing;
ownership transfers rewrite both in one object-store record.
