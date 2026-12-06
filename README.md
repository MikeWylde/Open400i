# Open400i

Early open-source prototype toward an independent, AS/400-inspired learning
environment with a documented IBM i source-portability profile.

## Documentation
See the [implementation plan](docs/plan.md), [MI ABI](docs/mi-abi-v1.md), and
[RPG/COBOL portability profile](docs/language-compatibility.md).
The first guest object-store format and syscalls are in
[object storage v1](docs/object-storage-v1.md); the kernel's own records
(profiles, job queues and logs, message queues) are in
[storage formats](docs/storage-formats.md).
For continuation in another coding assistant, see the
[Claude handoff](docs/claude-handoff.md).

## Long-term objectives

- Independent machine interface.
- Object-based operating environment.
- Single-level storage architecture.
- Job management.
- Integrated database.
- CL command processor.
- RPG and ILE runtime.
- 5250 terminal support.

## Development Platform

Host:
- Ubuntu Linux
- Intel x86-64

Target:
- PPC64 big-endian (initial target)
- QEMU pseries
- POWER8 CPU model

## Requirements

On Ubuntu or Debian, install GNU Make, the PPC64 big-endian cross compiler and
linker, and QEMU's PowerPC system emulator:

```bash
sudo apt update
sudo apt install build-essential make gcc-powerpc64-linux-gnu \
  binutils-powerpc64-linux-gnu qemu-system-ppc
```

The commands below assume you are in the repository root. Confirm the required
tools are on `PATH` with `make check-toolchain`; QEMU must provide
`qemu-system-ppc64`.

## Build and run

Build the freestanding kernel ELF:

```bash
make check-toolchain
make
```

The output is `build/open400i.elf`. Start it in QEMU's pSeries machine:

```bash
make run
```

QEMU starts in the current terminal with a text console. After firmware and
kernel checks, Open400i asks you to sign on: type a profile name (`STUDENT`,
`GUEST`, or the `SECADM` security administrator on a new disk; case does not
matter) or its number from the list, then press Enter. On first use, set that
profile's password; later boots ask you to sign in. The authenticated
console lists catalog programs and accepts commands such as `HELP`, `SBMJOB`,
`RUNJOB`, and `SIGNOFF`. A number runs that catalog entry immediately; queued
jobs use `SBMJOB` followed by `RUNJOB`. To exit QEMU, press **Ctrl-A**, release
the keys, then press **X**.

To run the automated boot check instead:

```bash
make check-boot
```

The check allows up to 80 seconds for SLOF firmware to boot under TCG, captures
output in `build/qemu-boot.log`, enrolls the default test profile if needed,
answers `1` at the command menu, and verifies the
boot banner, FDT discovery, memory checks, storage, object-store mount, and user
program exit. It attaches a disposable 12 MiB SCSI disk and terminates QEMU
after the guest exits. The current kernel expects this disk size because the
object selectors use LBAs 16380–16381 and the two object banks use LBAs
16384–24575.

Expected kernel lines include:

```text
Open400i 0.1.0 booted on QEMU pseries
FDT found
RAM map found
Timebase: 512000000 Hz
Page allocator OK
Free list OK
Kernel heap OK
Timer interrupt OK
sPAPR block I/O OK
Program catalog loaded
Object store mounted
Open400i program menu
Boot choice: 1
Selected ELF loaded
Launching MI ELF
Hello from an Open400i program
User program exit OK
```

`make check-sequential-jobs` boots QEMU once, runs five direct catalog jobs,
checks that they return status 0, verifies the four-entry log history has
rotated out job 1, retrieves retained logs by ID, then selects `0` to halt. It
also checks that the catalog and payloads are present in the test disk.
`make check-object-storage` boots twice against one disk, injects a torn tail
record between boots, and verifies a named value survives recovery.
`make check-storage` runs the standard boot check and requires the vSCSI block I/O
marker plus host-side checks for the disk write, catalog, and ELF payloads. The
guest registers its CRQ, logs in with SRP, verifies the seeded pattern at LBA 1,
writes and reads back LBA 2, then reads the program catalog. The catalog at LBA
8 begins with `O4CAT001`; its fixed-size descriptors name up to four programs
whose ELF payloads begin at LBA 16. The menu lists those names. Choose `0` to
halt or the displayed number to launch a program. `make run` attaches
`build/open400-data.img` as a raw SCSI disk. To put several statically linked
ELFs on a new image, pass `NAME=PATH` pairs:

```bash
make run USER_PROGRAMS='sample=build/mi-hello.elf demo=/path/to/demo.elf' \
  QEMU_RUN_DISK=/tmp/programs-disk.img
```

The host seeding tool writes the named catalog and ELF files into the image;
the guest validates the catalog and selected ELF segments before running it.
Before the program menu, type a profile name, or its number (`1` for
`STUDENT`, `2` for `GUEST`, `3` for `SECADM` on a new disk).
Each profile asks you to enroll a password on first use and verifies it on
later boots. To run the second catalog program as `STUDENT`, set
`BOOT_CHOICES=1,learnme,learnme,2` (profile, password, confirmation, program).
For multiple jobs in one boot, use `BOOT_CHOICES=1,learnme,learnme,1,2,0`.
These are local learning credentials, not suitable for real accounts. The
storage driver is synchronous: one
command at a time. Since 2026-12-06 a command moves up to eight 512-byte
blocks (one DMA page), so a 16 KiB object is read in four commands and
program images load a page at a time; record headers, commits and bank
selectors are still written one block per command, in order, each after the
previous one finished. `DSPSYSSTS` shows `Disk reads:` and `Disk writes:`
(commands and sectors since boot). Partitions and queued (overlapping) I/O
are not implemented. Storage errors (2026-12-06): when a disk read or write fails,
that one operation fails, and the next object-store call mounts the store
again from disk, exactly as a boot does. A half-written record is ignored and
later overwritten, and nothing kept before the error is lost. Reads keep
working even while the disk refuses writes. `DSPSYSSTS` shows `Storage
recoveries:` since boot. `make check-storage-error` makes QEMU's `blkdebug`
driver fail one write and checks that the system carries on. If another QEMU process holds
the default test image open, select a separate image with
`make check-boot QEMU_TEST_DISK=/tmp/open400-test-disk.img`.

## First MI program artifact

The Open400i syscall register contract and its freestanding example are in
[docs/mi-abi-v1.md](docs/mi-abi-v1.md). Build and inspect the standalone PPC64
ELF with:

```bash
make check-user-abi
```

This verifies the example's ELF format and entry point. The QEMU boot check
reads the ELF from the virtual disk, verifies its syscall output, and checks
its exit status.
The example enters PPC problem state and the boot check verifies the PR bit
saved on syscall entry. The kernel and exception vectors use a protected
segment-zero mapping; ELF pages and the user stack use a separate segment
with permissions derived from ELF flags. The smoke check verifies rejection of
an invalid `SYS_WRITE` pointer. Deliberate user fault recovery is not yet part
of the checked path. This is a fixed-layout first process, not a general
virtual-memory manager.

The kernel uses the RAM range parsed from QEMU's FDT to bound its early page
allocator. The allocator still is not a complete memory manager; the check
verifies two-page allocation/readback, free-list reuse, and aligned heap
allocations up to one page in size.

## Persistent guest objects

The first guest object service stores named values on the vSCSI disk. It
supports `NAME` or `LIBRARY/NAME`, bounded put/get/list/delete operations, and
rebuilds its in-memory index on boot. Two alternating log banks compact live
objects when a bank fills; redundant selectors preserve the previous bank if
the switch is interrupted. The log ignores an incomplete tail after
interruption. A kernel-owned profile object persists up to eight profiles. A
new disk has `STUDENT` (ID 1000) and `GUEST` (ID 2000) in shared training group
10, plus the `SECADM` security administrator (ID 100, group 1). On first use,
each seeded profile enrolls a password; later boots verify it before running
jobs. Whoever reaches the console first chooses those passwords, including
SECADM's, so sign on as SECADM early on a shared machine.
This local training login uses a timebase-derived salt and is not suitable for
real accounts. New objects record their owner and group; owners can grant
public or group read/list access, and their group the right to replace the
value, while keeping deletion and authority to themselves. `GETUID` reports
the current job identity. `CHGPWD` lets an authenticated user change their
own password.

### Object authority

The owner of an object, or a security administrator, controls who else may
use it:

- `GRTOBJAUT library/name *PUBLIC [*USE]` lets every profile read and list it.
- `GRTOBJAUT library/name *GROUP [*USE]` does the same for profiles in the
  object's group (the creator's group when it was created).
- `GRTOBJAUT library/name *GROUP *CHANGE` also lets that group replace the
  value with `CRTOBJ` or extend it with `ADDLINE`, even though the library
  belongs to someone else. They cannot delete it, create new objects in that
  library, or change its authority or owner.
- `GRTOBJAUT library/name profile [*USE|*CHANGE]` (2026-12-06) gives one
  named profile a private authority: read, or read and replace, whatever
  its group.
- `RVKOBJAUT library/name *PUBLIC|*GROUP|profile` takes the grant back (for
  `*GROUP`, both read and change).
- `DSPOBJAUT library/name` shows the owner, group, the `*PUBLIC` and
  `*GROUP` authority (`*EXCLUDE`, `*USE`, or `*CHANGE`), and each private
  authority, to anyone who can read the object.

Private authorities live in one kernel table (`SYSTEM/PRVAUT`, up to 64
grants). Deleting an object removes its grants first, and `DLTUSRPRF`
removes the profile's; both kinds of change are in the audit log
(`GRTPRVAUT`, `RVKPRVAUT`).

Authorization lists (2026-12-06) name a group of profiles once and secure
any number of objects with it:

- `CRTAUTL STAFF` makes a list owned by you; `ADDAUTLE STAFF OTHER *CHANGE`
  adds a profile or changes its level (`*USE` is the default), `RMVAUTLE
  STAFF OTHER` takes it off, `DLTAUTL STAFF` deletes the list once no
  object uses it, and `DSPAUTL [STAFF]` shows lists and their entries.
- `GRTOBJAUT library/name AUTL(STAFF)` secures an object you own with the
  list; `RVKOBJAUT library/name AUTL` releases it. An object has at most
  one list, and `DSPOBJAUT` names it.
- A change to the list applies at once to every object it secures. A
  profile gets the higher of its private authority and its list entry.
- Only the list's owner or a security administrator changes a list.
  `DLTUSRPRF` removes the profile from every list. All changes are audited
  (`CRTAUTL`, `DLTAUTL`, `ADDAUTLE`, `RMVAUTLE`, `SECAUTL`) Because
  `RVKOBJAUT library/name AUTL` names the list, no profile may be called
  `AUTL`.

Up to 8 lists of 16 profiles, kept in `SYSTEM/AUTL`. Unlike IBM i, a list
has no `*PUBLIC` entry and no `*AUTLMGT` or `*EXCLUDE`, it only adds access
(it never takes away what owner, group or public rules give), and lists are
not objects in a library.

The names follow IBM i, but the model is much smaller: there are no
`*ALL` or `*OBJMGT`-style authorities, no private
`*EXCLUDE` (a private authority can only add access, while on IBM i it
can also take it away), and `*PUBLIC *CHANGE` is not offered. `make
check-object-authority` covers it across fourteen boots.

A disk mounted by this kernel cannot go back to a kernel from before
2026-12-06: the object store marks its bank selectors as format 2, which
older kernels refuse to mount ("Object store mount failed"), rather than
letting them misread newer records such as `*GROUP *CHANGE`. The profile
table (format 4) is likewise one-way.

Objects may hold up to 16384 bytes (2026-12-06; 4096 before), so a record
file holds about four times as many records and a data queue four times as
many entries. The selectors move to format 3 at the first mount, and a
kernel from before this change refuses the disk. A whole 2 MiB log bank
still has to hold every live object, so about 120 objects at the full
16 KiB fill it; a write that cannot fit after compaction fails.

### Profile administration

Any signed-on profile can run `WRKUSRPRF` to list profile names, user and group
IDs, class (`SECADM` or `USER`), status, and whether the password is set,
expired, or not yet chosen. A profile with the security-administrator class can
also run:

- `CRTUSRPRF name [GROUP n] [SECADM]` creates a profile (name: a letter, then
  up to seven of A-Z, 0-9, or `_`; default group 10). The administrator enters
  an initial password, which is marked expired.
- `CHGUSRPRF name RESETPWD` sets a temporary, expired password (recovery for a
  forgotten password). `CHGUSRPRF name ENABLE|DISABLE` re-enables a profile
  (also clearing its failed sign-on count) or blocks sign-on.
- `DLTUSRPRF name [DLTOBJ | CHGOWN profile]` removes a profile. Its job queue
  and job logs are always discarded. If it still owns libraries or objects,
  plain `DLTUSRPRF` refuses; `DLTOBJ` deletes them (refused if one of its
  libraries holds another profile's objects) and `CHGOWN` gives them to the
  named profile. All checks run before anything changes, and the profile
  entry is removed last, so after an interruption the same command can be run
  again to finish.

Passwords are 4-64 characters, may not be the profile name in any case
(`GUEST` cannot use `guest`), and a change by the owner (`CHGPWD`, or replacing
an expired password) must pick a different password from the current one.
The same rules apply to `CRTUSRPRF` and `CHGUSRPRF RESETPWD`. An owner's
change also may not reuse any of the last 3 passwords ("New password matches
one of the last 3; choose another."); a password replaced by an
administrator's reset counts as one of them. Administrator resets are not
checked against the history. Unlike IBM i's password-history system value,
the depth is fixed at 3. A version 3 profile table is upgraded at boot
("Profile table upgraded to format 4 (password history)"), with an empty
history; an older kernel cannot read the upgraded table.

A security administrator can tighten the rules for every password set from
then on with `CHGPWDRULE MINLEN(8) DIGIT(*YES)` (minimum length 4-32, and
whether a digit is required); `DSPPWDRULE` shows them to anyone. They are
kept in `SYSTEM/SETTINGS`, apply to owner changes, first sign-on,
`CRTUSRPRF` and `RESETPWD` alike ("Password must be at least 8
characters.", "Password must contain a digit."), and are audited. Existing
passwords are not re-checked. These are simple settings, not IBM i's
password system values.

`CHGPWDRULE EXPDAYS(30)` makes passwords expire after 30 days (0, the
default, means never; at most 366). Each password records the UTC date it
was set. At sign-on, a password at least that many days old must be
replaced before the command line ("Your password is 35 days old; passwords
expire after 30 days."). Passwords set before this existed have no date;
their age starts at their next sign-on. Without a firmware clock nothing
expires. There is no advance warning period, and an administrator's own
password expires the same way.

`DSPUSRPRF` shows your own profile in detail: user ID and group, class,
status, failed sign-ons in a row, whether a password is set, the date it
was set, how many days it has left under `EXPDAYS`, and how many objects
you own. Administrators can name any profile (`DSPUSRPRF STUDENT`); others
get "Not authorized" for profiles that are not theirs.

At sign-on, a profile with an expired password must choose a new, different one
before reaching the command line. Three consecutive invalid passwords disable a
non-administrator profile until an administrator runs `CHGUSRPRF name ENABLE`.
Administrators are never disabled automatically, an administrator cannot
disable or delete their own profile, and the last enabled administrator can't
be removed. User IDs are never reused: CRTUSRPRF hands out IDs from 3000
upward, so a retired ID can never inherit leftover objects. Older profile tables (formats 1 and 2) are migrated on the first boot of
this kernel: existing passwords are kept and `SECADM` is added without a
password. Migration is one-way; an older kernel cannot read the new table.

These commands borrow familiar IBM i command names for learning. They are not
IBM i's user-profile model: there are no special authorities beyond the single
administrator class, only the simple password rules above, no profile
attributes such as initial program or library list, and only the small
audit log described next, not an IBM i audit journal.

### Record files

A first, small step towards a database: a record file is one object holding
fixed-length records, each with a relative record number (RRN) from 1.

```
CRTPF DEMO/CUST RCDLEN(12)          File created; room for 313 records.
ADDRCD DEMO/CUST alice              Record 1 added.
CHGRCD DEMO/CUST 1 alice smith      Record 1 changed.
DLTRCD DEMO/CUST 1                  Record 1 deleted.
DSPPFM DEMO/CUST                    lists live records with their RRN
CLRPFM DEMO/CUST                    removes every record
```

`CRTPF DEMO/ITEM RCDLEN(20) KEYLEN(4)` makes a keyed file: the first 4
characters of each record are its key, which must be unique among live
records (`Duplicate key; record 1 has it.`), `DSPPFM` lists it in key
order, and a script can read by key with `RTVRCD FILE(DEMO/ITEM) KEY(A001)
VAR(&r)`. Keys compare byte by byte and are blank-padded; there is one key
per file and no index, so lookups scan the file.

Records are padded with blanks to `RCDLEN` (1-128). A deleted record's RRN
is never reused; `CLRPFM` starts numbering again from 1. In a script,
`RTVRCD FILE(lib/file) RRN(&n) VAR(&v)` copies a record (without trailing
blanks) into a variable, and fails, so that `MONMSG EXEC(LEAVE)` can end a
read loop, when there is no such record. Files obey object authority, so
`GRTOBJAUT ... *GROUP *CHANGE` lets the group add and change records.
A record file is an ordinary object, so programs can read it with the
object syscalls; `apps/mi/record_reader.c` does that. Programs can also
read by RRN or key, read a keyed file in key order, and add, update and
delete records with six record syscalls (`open400i_record_read()`,
`_read_key()`, `_read_next()`, `_add()`, `_update()`, `_delete()`; see
[docs/mi-abi-v1.md](docs/mi-abi-v1.md)), which check the format, keys and
authority for them; `apps/mi/record_io.c` uses them. This is plain record
I/O, not IBM i's open data paths: there are no opens, locks or cursors, and
each call reads and rewrites the whole file.

Field definitions (2026-12-06): `CRTPF DEMO/ITEMS FIELDS(ITEM:A6 QTY:S4
NOTE:A10) KEYFLD(ITEM)` describes each record as up to 8 named fields, `A`
for text (1-128 characters) or `S` for a signed whole number (1-9 digits,
stored right-aligned with leading zeros and an optional leading `-`). The
key is the run of fields up to the one `KEYFLD` names. `DSPFFD DEMO/ITEMS`
shows the layout. `ADDRCD DEMO/ITEMS VALUES(BOLT 5 'hex head')` and
`CHGRCD DEMO/ITEMS 1 VALUES(...)` take one value per field and line them up;
plain record text still works, and either way a number field must hold a
number. A script reads one field with `RTVRCD ... FIELD(QTY) VAR(&q)`,
numbers without their leading zeros, so they go straight into a `*DEC`
variable. MI programs ask for the layout with MI call 20 and read or set
fields with the helpers in `include/open400i_record.h` (see
`docs/mi-abi-v1.md`).

Date fields (2026-12-06): a field written `DUE:L` holds a date as
`YYYY-MM-DD` (10 characters, a real calendar day from 0001-01-01 to
9999-12-31); `ADDRCD`/`CHGRCD` refuse anything else, and `VALUES(... *CURRENT)`
stores today's date from the firmware clock (UTC). In scripts,
`%DAYS(d1 d2)` gives the days from `d1` to `d2` and `%ADDDAYS(d n)` the date
`n` days after `d` (`n` may be negative); each argument is a variable or a
literal, for example `CHGVAR VAR(&LATE) VALUE(%DAYS(&DUE &TODAY))`. Unlike
IBM i there is one date format only (no `*MDY`, `*EUR` or separators to
choose), no time or timestamp fields, and no date duration arithmetic in
months or years. `make check-dates` covers it.

Differences from IBM i physical files: fields are defined on `CRTPF`
itself rather than in DDS or SQL, there are only text and zoned-style whole
numbers (no packed, date or decimal-place types), only one simple unique
key, no logical files, members, journaling or commitment control,
the file must fit in one 16384-byte object, and `ADDRCD`, `CHGRCD`,
`DLTRCD` and `RTVRCD` are Open400i commands, not IBM i ones. `make
check-record-file` covers it.

### Data queues

A data queue hands short text entries from one job to another, oldest
first:

```
CRTDTAQ DEMO/WORK MAXLEN(20)
SNDDTAQ DEMO/WORK first job
DSPDTAQ DEMO/WORK
CLRDTAQ DEMO/WORK
```

Entries are up to `MAXLEN` (1-128) characters; a queue holds as many as fit
in one object (185 at `MAXLEN(20)`). A script takes the oldest entry with
`RCVDTAQ DTAQ(DEMO/WORK) VAR(&e)`, and an empty queue is a command failure
("Data queue is empty.") that `MONMSG` can catch. Script variables hold
at most 32 characters, so a longer entry can be sent and displayed but not
received; it stays on the queue. Queues are ordinary
objects: `GRTOBJAUT DEMO/WORK *GROUP *CHANGE` lets the group send and
receive, and `DLTOBJ` deletes one. Differences from IBM i data queues: a
receive never waits (there is nothing to wait for while jobs run one at a
time), there are no last-in-first-out queues and no sender information;
the commands are Open400i's own. Programs use two syscalls,
`open400i_dtaq_send()` and `open400i_dtaq_receive()` (see
[docs/mi-abi-v1.md](docs/mi-abi-v1.md)); `apps/mi/dtaq_worker.c` drains a
queue and answers on it. `make check-data-queue` and `make
check-data-queue-model` (a host test of `kernel/data_queue.c`) cover it.

Keyed queues (2026-12-06): `CRTDTAQ DEMO/KEYS MAXLEN(40) KEYLEN(5)` makes
the first 5 characters of every entry its key (blank-padded when shorter).
`RCVDTAQ DTAQ(DEMO/KEYS) VAR(&e) KEY(ORDER) ORDER(*GE)` takes the oldest
entry whose key compares as asked (`*EQ` by default; also `*NE *GT *LT
*LE`), and "No entry with a matching key." is a failure `MONMSG` can catch.
A receive without `KEY` still takes the oldest entry. Programs use
`open400i_dtaq_receive_key()` (`apps/mi/dtaq_keyed.c`). Unlike IBM i keyed
data queues, the key is part of the entry rather than a separate value.

### Backing up and restoring objects

`tools/object_backup.py` copies the object store of a disk image to a JSON
file and back, while QEMU is not running:

```sh
python3 tools/object_backup.py save build/open400-data.img backup.json
python3 tools/object_backup.py list backup.json
python3 tools/object_backup.py restore build/open400-data.img backup.json
```

`save` replays the log exactly as the kernel mounts it and writes every
live object with its owner, group, authority and value. `restore` replaces
the whole object store with a fresh one holding those objects, including
everything under `SYSTEM/` (profiles and passwords, settings, queues, job
logs, messages and the audit log); the program catalog is untouched, so a
backup can also be restored into a newly seeded disk. It is a whole-store
copy, not IBM i's `SAVLIB`/`RSTOBJ`: there is no per-library selection and
no media. `make check-backup-restore` saves, damages, restores, and
restores into a fresh disk.

Inside the guest (2026-12-06), save files copy one library:

- `SAVLIB LIB(DEMO) SAVF(BKUP/DEMOSAV)` copies every object of `DEMO` (a
  library you own) that you can read into the object `BKUP/DEMOSAV`, with
  its public and group authority.
- `DSPSAVF SAVF(BKUP/DEMOSAV)` lists what it holds.
- `RSTLIB SAVF(BKUP/DEMOSAV)` puts the objects back into `DEMO`, replacing
  ones with the same names; `RSTLIB(COPY)` restores into another library,
  which is created if it does not exist. An object you may not replace is
  reported and skipped.

The whole save file must fit in one object, 16384 bytes. Unlike IBM i,
there is no `CRTSAVF` (the save file is an ordinary object you can delete,
back up with `object_backup.py`, or grant to others), no tape or optical
device, no `SAVOBJ`, and private authorities and authorization lists are
not saved; restored objects belong to the profile that restores them. The
commands also work as script steps. `make check-save-restore` covers them.

Command failures have message IDs (2026-12-06): `OPN0002` not found,
`OPN0013` not authorized, `OPN0061` no such record or entry, and so on
(`DSPMSGD` lists them). In a script, `MONMSG MSGID(OPN0002) EXEC(...)`
monitors only that kind of failure, several `MONMSG` steps can follow one
command, and `RCVMSG MSGID(&v)` tells which failure was monitored. Unlike
IBM i there is no message file: one ID covers a class of failures, and the
messages keep their text. `make check-message-id` covers it.

### Recovering a lost administrator password

If every administrator password is lost, boot once with a kernel argument:

```sh
qemu-system-ppc64 -M pseries -cpu power8 -m 512M -nographic \
  -append open400.recover=secadm ...disk options... -kernel build/open400i.elf
```

The kernel prints "Recovery: SECADM is enabled with no password; the next
sign-on sets it." and makes `SECADM` an enabled security administrator with
no password, so whoever signs on as `SECADM` first chooses one. If `SECADM`
was deleted, it is re-created with a new user ID (IDs are never reused).
The old password stays in the history and cannot be chosen again. Each
recovery is written to the audit log as `RECOVERY`. Remove the argument
afterwards: every boot that has it repeats the recovery. Anyone who can
change the QEMU command line can do this, which is acceptable only for a
local learning VM. IBM i recovers its security officer through dedicated
service tools instead; this is not that.

### Security audit log

The kernel keeps the last 64 security events in `SYSTEM/AUDIT`: sign-ons,
wrong passwords, lockouts, attempts on a disabled profile, password sets
and changes, boot-time administrator recovery, `CRTUSRPRF`, `CHGUSRPRF` (`RESETPWD`, `ENABLE`, `DISABLE`),
`DLTUSRPRF`, `CHGTIMLMT`, `CHGPWDRULE` (detail: length x 2 + 1 if a digit
is required), and `SIGNOFF`. Each entry has a sequence number,
the UTC time, the acting profile, the event, the profile it concerns, and
one number (a user ID, or the new time limit). Administrators read it with
`DSPAUDLOG` (all kept entries) or `DSPAUDLOG n` (the last n):

```
Audit log: 16 of 64 entries kept; next sequence 17.
  SEQ   DATE       TIME     ACTOR     EVENT         SUBJECT   DETAIL
  11    2026-12-06 01:41:42 -         BAD-PASSWORD  CLERK     3000
  16    2026-12-06 01:41:56 SECADM    DLTUSRPRF     CLERK     3000
```

Differences from IBM i: there is no QAUDJRN journal, no audit levels or
system values to choose what is recorded, no object-access auditing, and
the log is a small ring that drops its oldest entries; it is checksummed but
not protected against someone who can write the disk image. `make
check-audit-log` covers it across four boots, including the ring wrapping.

### Deleting and transferring objects

- `DLTOBJ library/name` deletes an object.
- `DLTLIB name` deletes a library, only when it contains no objects from any
  owner, so nothing is left in a namespace that no longer exists.
- `CHGOBJOWN library/name profile` gives an object to another profile. Its
  group and public/group read settings stay as they were.

The object's owner can run these, and a security administrator can run them on
any object, which is also how to clean up objects left by profiles deleted
under the previous kernel. Library markers can only be removed with `DLTLIB`.
The `SYSTEM` library holds kernel bookkeeping (the profile table and per-profile
job queues and logs). Only the kernel can use it: `CRTLIB SYSTEM` is refused,
console commands cannot change objects there, and MI programs get an
access-denied result (-13) for every object call on a `SYSTEM/` name and never
see those names in listings. A profile's job queue and logs are still recorded
as owned by that profile, so `DLTUSRPRF` can find and discard them. An
ownership change is one atomic object-store record.

`WRKOBJ` shows each readable object with its owner and size. Security
administrators can run `WRKOBJ *ALL` to see every object, including kernel
bookkeeping (owner `*KERNEL`) and objects whose owner profile was deleted under
an older kernel (owner `*RETIRED:<id>`).

After sign-on, the console accepts `HELP`, `CRTLIB name`, `WRKLIB`,
`CRTOBJ library/name text`, `ADDLINE library/name text`, `DSPOBJ library/name`,
`WRKOBJ`, `WRKJOBQ`,
`WRKJOBH`, `DSPJOB [job-id]`, `SBMJOB <catalog-name|number>`, `RUNJOB`,
`HLDJOB`, `RLSJOB`, `ENDJOB`, `SNDMSG`, `DSPMSG`, `CLRMSGQ`, `CHGPWD`, `DLTOBJ`, `DLTLIB`, `CHGOBJOWN`,
`WRKUSRPRF`, `CRTUSRPRF`,
`CHGUSRPRF`, `DLTUSRPRF`, and `SIGNOFF`. `CRTLIB` registers an
owned namespace, `WRKLIB` lists the signed-on user's libraries, and `CRTOBJ`
creates or replaces a value in an owned library. `ADDLINE` appends a line to
an object (creating it if needed), which is how scripts longer than one
console line are written. `DSPOBJ` reads it subject to
object authority. Library metadata currently uses a private marker object;
this is not IBM i's full library object model, and MI calls may still use
arbitrary namespaced object names. `CHGPWD` requires the current password and
confirms the replacement before saving it. `WRKOBJ` lists only objects the
signed-on profile can read. `SBMJOB` queues a catalog program in a profile-owned
persistent queue (up to four pending jobs); `WRKJOBQ` lists it with each job's
`READY` or `HELD` status and `RUNJOB` executes the oldest ready job
(`RUNJOB *ALL` runs every job that is ready at that moment, one after another)
synchronously. `HLDJOB id` keeps a pending job from running (it keeps its
place in the queue), `RLSJOB id` releases it, and `ENDJOB id` removes a pending
job without running it and records it in the job history as `ENDED`, so
`WRKJOBH` and `DSPJOB id` still account for it. Only the last four job logs
are kept, but a per-profile job status index remembers the final state of the
last 32 jobs, so `DSPJOB id` for an older job still prints its name and exit
status (or `ENDED`) and says that its log is gone, and `WRKJOBH` lists those
older jobs under "Earlier jobs (status only)". `DSPJOB id` on a pending job reports its queue status.
These act only on your own pending jobs; because jobs run one at a time to
completion, there is never an active job to hold or end. Hold state survives
reboot (queue record format 3; formats 1 and 2 are read and rewritten as 3, so
an older kernel cannot read the queue afterwards).

### Messages

Each profile has a message queue:

- `SNDMSG TOUSR(profile) text` sends a message (up to 79 characters);
  `SNDMSG TOUSR(*ALL) text` sends it to every profile, including yourself.
- After sign-on, Open400i says how many new messages are waiting.
- `DSPMSG` lists your messages (`NEW` marks unread ones) and marks them read.
- `CLRMSGQ` deletes all of your messages.
- When a submitted (`SBMJOB`) job finishes, `*SYSTEM` leaves a message such as
  `Job 1 (writer) completed, exit status 0x00000000.` in the submitter's queue.
  Programs run directly from the menu or with `CALL` do not send one.

A queue holds 8 messages. When it is full, the oldest read message makes room;
if all 8 are unread, the send is refused. Scripts can use `SNDMSG TOUSR(...)`
too, for example to announce that a batch job finished; plain `SNDMSG text` in a
script only writes to the job log. Queues are kernel bookkeeping in `SYSTEM/`
and are removed with their profile. This is a simplified learning version of
message queues: no message IDs, severities, or break messages.

Inquiry messages (2026-12-06): a script step `SNDUSRMSG MSG('Continue the
run?') VALUES(Y N) DFT(N) MSGRPY(&R)` stops the job at the console that ran
`RUNJOB` until the operator types a reply. The reply is folded to
uppercase, must be one of `VALUES` if given, and an empty reply takes `DFT`.
It lands in `&R`, and the question and reply are in the job log. Without
`MSGRPY` the step just shows `Message from job N: text`. Unlike IBM i,
the question cannot go to another message queue (no `TOMSGQ`), there is no
reply list for unattended answers, and nothing else runs while the job
waits (`make check-inquiry`).

### Command-script jobs

A job can also be a short command script instead of a catalog program. Store
the commands in an object, separated by `;`, then submit it:

```
CRTLIB DEMO
CRTOBJ DEMO/BUILD SNDMSG go; CRTLIB WORK; CRTOBJ WORK/A hello; DSPOBJ WORK/A
SBMJOB SCRIPT DEMO/BUILD
RUNJOB
DSPJOB
```

`RUNJOB` runs the script as the submitting profile. Each command is echoed
with `> ` and its output goes to the job log, so `DSPJOB` shows the whole run
after a reboot. Scripts may use `CRTLIB`, `CRTOBJ`, `ADDLINE`, `DSPOBJ`, `DLTOBJ`,
`DLTLIB`, `CHGOBJOWN`, `WRKOBJ`, `WRKLIB`, `SNDMSG text` (prints the text),
`SBMJOB SCRIPT library/name` or `SBMJOB program` (queues a follow-up job that
runs at a later `RUNJOB`), and
`CALL program`, which runs a catalog program as a step of the same job (its
output lands in the script's log; it gets no job ID of its own). Exit status:
0 when every command ran, 1 when the script stopped at a command that is not
allowed (including anything that prompts), 2 when the script object could not
be read, and 3 when a `CALL` step failed, exited non-zero, or named an unknown
program (4 is a variable, label, or `IF` error and 5 the step limit, both
described below); the script stops at that
step unless the next step is `MONMSG`,
which marks that `CALL` failure as expected: the job notes it and continues
(for example `CALL cleanup; MONMSG; SNDMSG done`). A command
that fails (for example a missing library) reports its error and the script
continues; a `MONMSG` after it marks the failure as monitored.
`MONMSG EXEC(step)` after a failing `CALL` or object command also runs that
step (for example `CRTLIB DEMO; MONMSG EXEC(SNDMSG DEMO exists)`); after a
step that worked, `MONMSG` does nothing. Limits: script names up to 15 characters, scripts up to 1024 bytes,
steps up to 95 characters (console command lines up to 191).

Scripts can use simple text variables:

```text
DCL VAR(&LIB) VALUE(WORK); DCL VAR(&MSG) LEN(20) VALUE('hi there')
CRTLIB &LIB; CRTOBJ &LIB/NOTE &MSG
CHGVAR VAR(&MSG) VALUE(&LIB is ready); SNDMSG &MSG
```

`DCL VAR(&name) [TYPE(*CHAR)] [LEN(n)] [VALUE(text)]` declares a variable
(up to 16 per job, names of 1-10 characters, values up to 32 characters);
`CHGVAR VAR(&name) VALUE(text)` changes it. Later steps have every `&name`
replaced by its value, and the log shows the expanded step after `  = `.
`VALUE('...')` keeps spaces and parentheses; a `;` always ends the step.
A variable that is not declared, a duplicate `DCL`, or a value longer than
`LEN` stops the job with exit status 4. These look like CL's `DCL` and
`CHGVAR` but are much smaller (see `*DEC` below; no `*LGL`, `*CAT`, or general
expressions), and they work only inside command-script jobs.

`HELP SCRIPT` at the command line prints a one-screen summary of the
script language, and [command scripts](docs/script-language.md) is the full
reference, including how it differs from IBM i CL. Scripts can also branch and loop:

```text
DCL VAR(&N) VALUE(a); T: SNDMSG &N
IF COND(&N *EQ a--) THEN(GOTO CMDLBL(E))
CHGVAR VAR(&N) VALUE(&N-); GOTO T; E: SNDMSG done
```

A step may start with a label (`NAME:`, 1-10 characters). `GOTO
CMDLBL(name)` (or `GOTO name`) continues at the first step with that label.
`IF COND(a *EQ b) THEN(command)` runs one command when the condition holds.
Operators are `*EQ *NE *GT *LT *GE *LE` (or `= <> > < >= <=`); operands are
words or `'quoted text'` after variable substitution. Two integers compare as
numbers, anything else as exact text. Comparisons combine with `*NOT`,
`*AND` (which binds tighter) and `*OR`, grouped with parentheses, for
example `COND((&A *EQ x *OR &B *EQ y) *AND &I *LT 5)`. `THEN(DO)` opens a block
that `ENDDO` closes, and an `ELSE CMD(step)` or `ELSE CMD(DO) ... ENDDO` may
follow the `IF` step or its block:

```text
IF COND(&MODE *EQ test) THEN(DO); SNDMSG testing; CALL sample; ENDDO
ELSE CMD(SNDMSG production run)
```

Blocks may contain further `IF` steps, but an `IF` cannot be the `THEN` of
another `IF`. `DOWHILE COND(c) ... ENDDO` repeats its block while `c` holds;
`DOUNTIL COND(c) ... ENDDO` runs its block once and then until `c` holds, and
`DOFOR VAR(&n) FROM(a) TO(b) [BY(c)] ... ENDDO` counts a `*DEC` variable.
Inside any loop, `LEAVE` jumps past its `ENDDO` and `ITERATE` goes on to the
next pass (both also work as `IF ... THEN(LEAVE)`). Blocks nest up
to 8 deep, and a `GOTO` leaves every open block. `SELECT` ... `ENDSELECT`
holds `WHEN COND(c) THEN(step|DO)` steps and an optional
`OTHERWISE CMD(step|DO)`; the first `WHEN` that holds runs, and later ones
are not evaluated.

`TYPE(*DEC)` variables hold integers of up to `LEN` digits (1-9, default 9,
initial value 0), and their `CHGVAR` value may be `a + b`, `a - b`, `a * b`
or `a / b` (division truncates toward zero), which
makes counting loops possible:

```text
DCL VAR(&I) TYPE(*DEC) LEN(3); T: CHGVAR VAR(&I) VALUE(&I + 1)
SNDMSG pass &I; IF COND(&I *LT 3) THEN(GOTO T)
```

A result with more digits than `LEN` stops the job (exit status 4). Only one
operator is allowed per value, there is no decimal fraction, and dividing
by zero stops the job (status 4). A `*CHAR` value may join
pieces with `*CAT`, `*BCAT` (one blank between) or `*TCAT`, for example
`CHGVAR VAR(&MSG) VALUE(&LIB *BCAT 'is ready')`, and `%SST(&name start
length)` takes part of a value (start counted from 1), `%LEN(&name)` gives
the length of its current value, and `%TRIM(&name)` drops leading and
trailing blanks. `%SCAN('text' &name)` gives the position of `text` in the
value (from 1), or 0 when it is absent. `RTVJOBA USER(&u) NBR(&n)` copies
the job's profile name and job number into variables. `TYPE(*LGL)`
variables hold `'0'` or `'1'`, can be set from a condition
(`CHGVAR VAR(&OK) VALUE(&A *EQ abc)`), and can be tested alone or with
`*NOT` (`IF COND(*NOT &OK) THEN(...)`). A job stops after
256 steps (exit status 5), so a runaway loop cannot hang the console, and a
`GOTO` to a missing label stops it with exit status 4.
This is an Open400i learning feature, not IBM CL: there are no CL programs or
parameters, and this `MONMSG` takes no message IDs and only monitors the
step just before it. A crash before the queue update
can cause a completed job to run again, so execution is at least once. The
kernel saves status plus up to 2 KiB of output in a four-entry per-profile job
history. Each job also reports `Elapsed: N ms` (timebase
ticks converted with the device tree's `timebase-frequency`); a script
job's log keeps that line. `WRKJOBH` lists retained logs; `DSPJOB` displays the latest and
`DSPJOB <job-id>` selects one by ID, including after reboot. This is an early
CL-like interface, not IBM CL: jobs do not run concurrently and history rotates
after four completed jobs per profile.
The command shell and reboot-persistence checks are:

```bash
make check-command-shell
make check-job-log
make check-job-queue
make check-password-change
make check-profile-admin
make check-object-lifecycle
make check-system-namespace
make check-job-control
make check-command-script
make check-script-call
make check-format-migration
make check-message-queue
make check-password-rules
make check-script-vars
make check-script-control
make check-script-blocks
make check-script-numbers
make check-time-limit
make check-clock
make check-jobidx-upgrade
make check-audit-log
make check-admin-recovery
make check-object-authority
make check-record-file
make check-backup-restore
make check-password-expiry
make check-data-queue
make check-data-queue-model
make check-record-file-model
make check-call-parm
make check-user-fault
make check-inquiry
make check-storage-error
make check-save-restore
make check-message-id
make check-exceptions
make check-dates
```

A program that crashes ends only its own job. The console prints the raw
exception (`User fault VEC=...`) and a plain line such as `Program ended:
it wrote to storage it may not change, at 0x0.`, and the next command or
script step carries on. `apps/mi/fault.c` crashes on purpose in eight ways
(null write, reading kernel memory, writing its own code, illegal and
privileged instructions, a jump to 0, a stack overflow, an unaligned
reservation load); `make check-user-fault` runs them all.

Exceptions (2026-12-06): the kernel now installs its handlers at boot for
every exception a program or the kernel can cause, not only when the first
program starts. Before that, a program that touched a segment it does not
have hung the system, and a vector or VSX instruction ran whatever the
firmware had left at those vectors. Now each ends only the program
(`fault` modes `far`, `farjump`, `vector`, `vsx` and `trap`). A fault in the
kernel itself prints `Kernel exception VEC=... PC=... LR=...` and stops the
system with `System stopped: the kernel itself failed. Restart the
system.`, without touching the disk again; it never resumes. `make
check-exceptions` tests both, the kernel side with a test-only kernel
(`build/open400i-testhooks.elf`, whose `TESTKEXC TRAP|ILLEGAL` commands
fault on purpose). Floating point is on for programs. Unlike IBM i there
is no machine-check recovery, no main-storage dump, and no error log.

`CALL program PARM(one 'two words')` passes up to 4 text parameters (32
characters each; `''` inside quotes is a quote) to a program, from the
console or a script (`PARM(&V)` passes a variable's value). Programs read
them with `open400i_parameter()`; they are copies, so the program cannot
change the caller's variables, unlike IBM i's pass-by-reference `CALL`.
Instead a program can set a result of up to 32 characters
(`open400i_set_result()`): the console prints it as `Program result:`, and
a script gets it with `CALL program PARM(...) RTNVAL(&var)`.

`make check-password-expiry` moves the guest clock with QEMU's `-rtc base=`
to check that a 35-day-old password must be replaced under `EXPDAYS(30)`.

`make check-password-rules` tries the profile name as the first password, in
`CRTUSRPRF`, and in `RESETPWD`, tries an unchanged `CHGPWD`, and checks that
refused attempts leave the old password working.

`make check-message-queue` sends direct, `*ALL`, and script messages, fills a
queue until it refuses, and checks the sign-on notice, `DSPMSG`, and
`CLRMSGQ`.

`make check-format-migration` builds the kernel from a pinned earlier commit
(`LEGACY_COMMIT`, default `1be8cc9`) into `build/legacy-<commit>/`, uses it to
enroll a profile, run a job, and queue another, then boots the current kernel on
the same disk. It checks the profile-table, job-queue, and legacy job-log
upgrades and signs on by typed name. It needs the repository's git history.

`make check-job-control` holds, releases, and ends pending jobs, checks that
`RUNJOB` skips held jobs, and confirms the held state survives a reboot.
`make check-command-script` runs a good and a stopped script, checks the
rejected submissions, and reads the script's job log after a reboot.
`make check-script-call` runs scripts with passing, failing, and unknown
`CALL` steps, with and without `MONMSG`. `make check-script-vars` covers
variables, substitution, and the variable errors; `make check-script-control`
covers labels, `GOTO`, `IF`, a loop, and the step limit; `make
check-script-blocks` covers `DO`/`ENDDO`/`ELSE`, including a nested `IF`/`ELSE`
and the block errors, plus `DOWHILE`, `DOUNTIL`, `DOFOR`, `LEAVE`, `ITERATE` and `SELECT`; `make check-script-numbers` covers `*DEC`, numeric
comparisons, `*AND`/`*OR`, and their errors.

`DSPSYSSTS` shows up time, the date and time, memory, profile count, how
many of the 128 object slots and log sectors are in use, and the program
time limit. Each signed-on profile uses up to 7 `SYSTEM` objects (queue,
four job logs, status index, messages), which is why the object table was
raised from 32. `make check-clock` also creates 40 objects from one script
and checks `DSPSYSSTS` and `WRKOBJ` afterwards.

`make check-clock` checks the `Clock:` boot line, `DSPTIME`, and a script's
`RTVTIME` (including a variable too short for the value). It also checks
that `WRKJOBH` shows when each job finished, and that `DSPJOB` shows a
`Finished:` line (or `Ended:` for a job removed by `ENDJOB`), both for
retained logs and for older jobs kept only in the status index. `make
check-jobidx-upgrade` builds a test kernel that writes the older index
format, then checks that the current kernel reads it and upgrades it. The clock is
read from the firmware's RTAS `get-time-of-day` call, which QEMU answers
with the host's time. It is always UTC: there is no time zone, no
daylight-saving rule, and no command to set the clock. That is unlike IBM
i's date, time and time-zone system values.

`make check-time-limit` calls a program that loops forever, interactively
and as a queued job. The kernel's time limit stops it both times
("Program stopped: time limit (2 s) exceeded.", failure code `0x900`), and
the next program and job still run. `DSPTIMLMT` shows the limit (2 s on a
new disk). A security administrator can change it with `CHGTIMLMT seconds`
(1 to 3600). The change applies to every program and job, and it is saved
in the kernel's `SYSTEM/SETTINGS` record, so later boots keep it. A third
boot in the test checks this. The test's second boot, as
`SECADM`, raises the limit to 10 s. A program that waits 3 s then finishes
with its registers intact, because the timer interrupted and resumed it
along the way. With the limit at 5 s, the looping program is stopped after
5 s.

A queued job can carry its own limit: `SBMJOB name TIMLMT(seconds)` or
`SBMJOB SCRIPT library/name TIMLMT(seconds)`. Anyone can choose a limit up
to the current system limit. Only a security administrator can go above
it, up to 3600 s. When the job runs, its limit applies to each program it
runs, including every `CALL` in a script. `WRKJOBQ` shows it. The test
covers a refused value, a refused raise by `STUDENT`, a 1-second program
job and script job, and an administrator's 8-second job that outlives the
2-second system limit.

The limit is timebase (wall) time per program run, system calls included.
IBM i limits a job's CPU time through its class or `SBMJOB`. Here there is
one system-wide wall-time limit, optionally replaced by a job's `TIMLMT`.
It cannot be turned off, and it is measured per program run, not over the
whole job.

`make check-system-namespace` runs an MI program that tries to read, create,
delete, and share `SYSTEM/` objects and to list them, then checks the `WRKOBJ`
owner column and that only administrators can use `WRKOBJ *ALL`.

`make check-profile-admin` boots one disk four times: it bootstraps SECADM,
creates and disables profiles, checks the self-protection rules and expired
initial passwords, locks out a profile after three bad passwords, recovers it
with `RESETPWD`/`ENABLE`, deletes `GUEST`, and confirms the next profile gets a
new user ID and that a created profile can run a job.
`make check-object-lifecycle` boots one disk five times: it checks the reserved
`SYSTEM` library, `DLTOBJ`/`DLTLIB` owner and emptiness rules, `CHGOBJOWN`, and
all three `DLTUSRPRF` outcomes (refuse, `DLTOBJ`, and `CHGOWN` with a pending
job discarded). The new owner then reads, empties, and deletes the transferred
library.

Run the persistence checks:

```bash
make check-object-storage
make check-object-store-model
make check-profile-store-model
```

## RPG and COBOL host examples

The host-side language pilot contains a fixed-format COBOL arithmetic example
and an RPG IV example. Install GnuCOBOL for the COBOL check and build the
JaRIKo fat JAR for the RPG check; see the [language profile](docs/language-compatibility.md)
for exact versions and setup. Then run:

```bash
make check-languages
```

Set `JARIKO_JAR` to JaRIKo's `rpgJavaInterpreter-core-all.jar` to enable the RPG
run. The command reports a missing compiler/runtime as `SKIP`, and fails with
status 2 when no example can run. A host pass does not establish IBM i
portability; the same source must still be compiled and checked on the stated
IBM i compiler level.

## Changing guest RAM

QEMU starts with 512 MiB by default. To try another size, pass the same value
to the kernel build and QEMU run; the current FDT validator uses that value as
the guest RAM boundary. Clean before rebuilding so the bound is updated. For
example, to use 1 GiB:

```bash
make clean
make QEMU_RAM_MIB=1024
make check-boot QEMU_RAM_MIB=1024
```

## Current scope

This repository is an early boot prototype for an independent AS/400-inspired
learning environment. It boots a PPC64 kernel on QEMU pSeries and exercises an
early page allocator and a basic periodic decrementer interrupt. It does not
yet provide a command shell, general job queues, database, 5250 terminal, or
guest RPG/COBOL compiler/runtime. It can load a named ELF from the guest disk, enter problem
state, use the initial syscall ABI, exit, remove that job's HPT mappings, and
return to the menu for another sequential job. This remains a fixed address
layout with one active process at a time; user fault recovery and concurrent
jobs are not implemented. The project goals and remaining milestones are in
[docs/plan.md](docs/plan.md).

The kernel scans high memory for the FDT because QEMU's SLOF ELF boot path does
not pass it in the initial argument registers. The entry code computes SLOF's
ELF relocation delta and applies it to the stack, BSS, and TOC so they refer to
the loaded image. The timer prototype installs a relative branch at the
Book3S decrementer vector (`0x900`), counts three interrupts, and rearms DEC
every 10,000,000 timebase ticks. It assumes the QEMU pSeries exception prefix
is zero and uses SPRG0-SPRG2 as kernel-owned scratch state. A
virtual-memory manager, general allocator, and queued storage I/O remain
outstanding M1 tasks (multi-block transfers and the exception handlers for
every reachable vector exist since 2026-12-06).
