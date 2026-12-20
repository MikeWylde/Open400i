# Open400i MI syscall ABI, version 1

This is an original, documented register interface for future Open400i user
programs. It does not reproduce IBM i's proprietary machine interface (MI).

## Executable format

Programs are statically linked ELF64 PowerPC big-endian ELFv2 files. `_start`
is the entry point; the loader must provide a 16-byte-aligned stack and the
ELFv2 TOC register (`r2`). The initial version has no dynamic linker, shared
libraries, or relocatable program objects.

The host-side seeder writes an `O4CAT001` catalog at LBA 8 with up to four
named ELF entries and payloads beginning at LBA 16. Each ELF is limited to 2
MiB. The kernel lists catalog names in a pSeries terminal menu; `0` halts, and
the displayed number loads that ELF into a staging area (2 MiB; 32 MiB at
0x08000000 since 2026-12-07). Console input
uses `H_GET_TERM_CHAR`. The bring-up loader accepts bounded ELF headers and
program-header tables with at most 16 entries. It checks segment file and memory ranges, user virtual
address bounds, alignment, supported/readable permissions, and overlap before
copying. The entry must be aligned and reside in an executable segment.
Access rights are set per 4 KiB page, so since 2026-12-06 two segments may
not share a page (load error 9, "User program failed, code 0x00000109");
before that, a data segment that began in the text segment's last page was
silently mapped read-only and the first store to initialised data faulted.
`apps/mi/user.ld` starts `.data` on a new page.
Malformed or unsupported images are rejected; this is intentionally a small
static loader, not a general-purpose ELF implementation.

Program memory (2026-12-06). Segments are loaded at their own physical
addresses in the user segment, from 0x10000000. The ELF file was limited to
2 MiB (32 MiB since 2026-12-07), but its segments (with `.bss`) may now use up to 62 MiB, below
0x13F00000. The stack is 1 MiB, from 0x13F00000 up to 0x14000000 (one 4 KiB
page before; the program starts with `r1` 64 bytes below the top). Floating
point is enabled in user mode (MSR FP); the kernel does not use it. Guest
RAM must reach 320 MiB.

Jobs side by side (2026-12-14). Under `RUNJOB *ALL MAXACT(n)` the programs
of up to n jobs run at the same time. Each active job has its own address
space: the same addresses (the segments, the 1 MiB stack, the memory from
`OPEN400I_SYS_MEMORY`) are backed by 64 MiB of RAM of its own, so job k
uses 0x10000000 + k * 64 MiB (guest RAM of 512 MiB gives 4 spaces; with
less, fewer jobs are active at once). A program runs in 20 ms time slices
from the decrementer; at the end of a slice the kernel saves every
general-purpose and floating-point register, lets the other jobs run, and
resumes the program unchanged. Its time limit counts only its own slices.
Programs need do nothing for this. A program compiled into a stream file `NAME.PGM` (by
`CRTBNDC`) is run by `CALL NAME` when `NAME` is not in the catalog.

## System calls

A program places the system call number in `r0`, arguments in `r3` through
`r8`, and executes ordinary `sc` (system-call level 0). The kernel returns a
signed result in `r3`. The supervisor-only `sc 1` encoding is used by this
kernel for PAPR hypercalls and is not the application syscall instruction.
A call may change `r0`, `r3`-`r12`, CTR, XER, LR and condition register field
`cr0`; it keeps every other register, including `cr1`-`cr7` (enforced since
2026-12-06: before that the kernel returned its own `cr1`, `cr5`-`cr7`, which
broke compiled loops that kept a comparison across a call). The initial calls
are:

| Number | Name | Arguments | Result |
| --- | --- | --- | --- |
| 0 | ABI version | none | supported version in `r3` |
| 1 | write | `r3` buffer address, `r4` byte length | bytes written or negative error |
| 2 | exit | `r3` process status | does not return |
| 3 | object put | `r3` name, `r4` name length, `r5` value, `r6` value length | 0 or negative errno |
| 4 | object get | `r3` name, `r4` name length, `r5` output, `r6` capacity | byte count or negative errno |
| 5 | object delete | `r3` name, `r4` name length | 0 or negative errno |
| 6 | object list | `r3` output, `r4` capacity bytes | entry count or negative errno |
| 7 | get user ID | none | kernel-assigned current job user ID |
| 8 | object public read | `r3` name, `r4` name length, `r5` enabled (0 or 1) | 0 or negative errno |
| 9 | object group read | `r3` name, `r4` name length, `r5` enabled (0 or 1) | 0 or negative errno |
| 10 | data queue send | `r3` queue name, `r4` name length, `r5` entry, `r6` length (0-128) | entries now waiting, or negative errno |
| 11 | data queue receive | `r3` queue name, `r4` name length, `r5` output, `r6` capacity, `r7` key, `r8` key length + order << 8 | entry length, or negative errno |
| 12 | record read | `r3` file name, `r4` name length, `r5` RRN, `r6` output, `r7` capacity | RCDLEN, or negative errno |
| 13 | record read by key | `r3` file name, `r4` name length, `r5` key, `r6` key length, `r7` output, `r8` capacity | RRN, or negative errno |
| 14 | record add | `r3` file name, `r4` name length, `r5` data, `r6` length (0-RCDLEN) | new RRN, or negative errno |
| 15 | record read next | `r3` file name, `r4` name length, `r5` key, `r6` key length (0 = from the start), `r7` output, `r8` capacity | RRN of the next higher key, or negative errno |
| 16 | record update | `r3` file name, `r4` name length, `r5` RRN, `r6` data, `r7` length | 0 or negative errno |
| 17 | record delete | `r3` file name, `r4` name length, `r5` RRN | 0 or negative errno |
| 18 | parameter | `r3` index (from 0), `r4` output, `r5` capacity | parameter length, or negative errno |
| 19 | set result | `r3` text, `r4` length (0-32) | 0 or negative errno |

Keyed receive (2026-12-06): when `r8`'s low byte (the key length, at most
32) is not 0, call 11 takes the oldest entry whose key compares to the key
at `r7` as bits 8-15 of `r8` ask (`OPEN400I_DTAQ_KEY_EQ` 0, `NE` 1, `GT` 2,
`GE` 3, `LT` 4, `LE` 5), and gives -61 (ENODATA) when none does, -22 for an
unkeyed queue, a key longer than the queue's `KEYLEN`, or an unknown order.
Programs built before this pass `r7 = r8 = 0` and are unaffected. Use
`open400i_dtaq_receive_key()`; `apps/mi/dtaq_keyed.c` is the example.

Calls 10 and 11 were added on 2026-12-06 without changing the ABI version
(an older kernel answers -38, ENOSYS). The queue is a `CRTDTAQ` object (see
the documentation on the website and `docs/storage-formats.md`); the job needs change authority
to it. Receive removes the oldest entry and never waits: an empty queue
gives -11 (EAGAIN), and a capacity shorter than the entry gives -75
(EOVERFLOW) and leaves the entry in place. Send gives -90 (EMSGSIZE) for an
entry longer than the queue's `MAXLEN`, -28 (ENOSPC) when the queue is full,
and -74 (EBADMSG) for an object that is not a valid queue.
`apps/mi/dtaq_worker.c` uses both calls (`make check-data-queue`).

Calls 12-14 (2026-12-06, same ABI version) work on `CRTPF` record files.
Reads copy the whole record, blank-padded to RCDLEN, so the capacity must
be at least RCDLEN (else -75). A key is blank-padded to KEYLEN; a key for
an unkeyed file, or one longer than KEYLEN, gives -22. A missing or deleted
record, or an unknown key, gives -61 (ENODATA). Add appends at the next
RRN and gives -17 (EEXIST) for a duplicate key, -90 for data longer than
RCDLEN, and -28 when the file is full. Reading needs read authority to
the file; adding, updating and deleting need change authority. Updating
or deleting a record that another script job holds (`RTVRCD ...
LOCK(*YES)`, 2026-12-10) gives -16 (EBUSY) at once; programs do not wait.

Calls 15-17 were added the same day. Read-next returns the live record
whose key is the smallest one greater than the given key (a key length of
0 starts at the lowest key) and -61 after the last, so a program reads a
keyed file in key order by passing back the key it just read; it is for
keyed files only (-22 otherwise). There is no cursor: each call scans the
file. Update replaces a live record (-61 if there is none, -17 if the new
key belongs to another record); delete marks a record deleted, and its RRN
is never reused. `apps/mi/record_io.c` uses all six calls (`make
check-record-file`).

Call 18 (2026-12-06) returns the parameters of `CALL program PARM(...)`,
from the console or a script: up to 4, each up to 32 bytes, as text. It
gives -61 past the last parameter and -75 when the capacity is too short.
A run started any other way (a menu number, `SBMJOB`/`RUNJOB`) has none.
Parameters are passed by value; a program cannot change the caller's
variables (unlike IBM i, where CALL passes by reference).
`apps/mi/show_parms.c` prints them (`make check-call-parm`).

Call 20 (2026-12-06), record describe (`r3` name, `r4` name length, `r5`
buffer, `r6` capacity), returns a record file's layout and its field count
(0 for a file without fields, -75 if the buffer is shorter than 8 + 16 per
field). The buffer holds the record length and key length (2 bytes each), a
flags byte (2026-12-07: bit 0 the key is unique, bit 1 the name is a
logical file, bit 2 numeric key fields sort by value; 0 before), the field
count (1 byte), the slot count (2 bytes: records ever added, deleted ones
included, so a program reading by RRN knows where the file ends; zero before
2026-12-07), then per field its name (10, blank-padded), type
(`A`, `S`, `L`, `T` or `Z`), length, offset in the record (2), decimal
places (2026-12-10: set for an `S` field made as `Sn.p`, else 0) and, for an `O4PF0004` file or a logical file, the
field's place in the key (from 1, plus 0x80 when it sorts descending; 0
when it is not a key field; always 0 for older files, whose key is the
leading key-length bytes).
`include/open400i_record.h` decodes it and reads or sets a field in a
record buffer (`open400i_record_field_find`, `_get_text`, `_set_text`,
`_get_number`, `_set_number`); a changed record goes back with call 16,
which checks number fields again (-22). `apps/mi/record_fields.c` uses it
(`make check-record-file`). IBM i programs get this from externally
described files at compile time; here a program asks at run time.

Calls 21-24 (2026-12-06) use stream files: byte files of up to 32 MiB (4 MiB
before 2026-12-07) in
their own disk area (see `kernel/stream_file.c`). Names have 1 to 63 of
`A-Z a-z 0-9 . _ -`, with `/` between parts. FILE_READ (`r3` name, `r4`
name length, `r5` buffer, `r6` capacity, `r7` offset) copies up to
`capacity` bytes from `offset` and returns the count; with capacity 0 it
returns the file's size. FILE_WRITE (`r3` name, `r4` length, `r5` data,
`r6` length) creates or replaces the whole file and returns 0. FILE_DELETE
(`r3` name, `r4` length) returns 0. FILE_LIST (`r3` buffer, `r4` capacity)
writes 72 bytes per readable file (the name, NUL-padded to 64 bytes, then
size and owner as big-endian 32-bit numbers) and returns the count. Only a
file's owner may read, replace or delete it; files owned by 0 (seeded by the
host) may be read by everyone and changed by nobody. Errors: -2 no such
file, -13 not the owner, -22 bad name, -27 larger than 32 MiB, -28 area or
directory (120 files) full, -5 disk error, -19 the disk has no stream-file
area (smaller than 64 MiB), -14 a bad buffer.

Call 25 (2026-12-06), MEMORY (`r3` bytes), adds that much zeroed, writable
memory (rounded up to 4 KiB) right after the program's previous end and
returns its address. The first call starts at the page after the ELF
segments. It returns -12 when the space below the stack runs out (about
61 MiB in all, less the program). The occ C library's `malloc` uses it.

Call 26 (2026-12-07), CLOCK (`r3` which): 0 returns the wall clock as
seconds since 1970-01-01 UTC (-19 when the machine has no clock), 1 the
timebase (a counter that only grows), 2 the timebase ticks per second. The
occ C library builds `time`, `clock_gettime`, `gettimeofday`, `clock` and the
sleep functions on it.

Call 27 (2026-12-07), INPUT (`r3` buffer, `r4` capacity): writes `Input> `
on the console and waits for one typed line (an empty line is an answer, at
most 255 characters). Copies up to `capacity` bytes without the line end and
returns the count (-14 for a bad buffer). The occ C library reads `stdin`
(`fgets`, `getchar`, `scanf`, `read(0, ...)`) through it, a line at a time;
COBOL `ACCEPT` and RPG `DSPLY` with a response use it too.

Call 28 (2026-12-07), CALL_PROGRAM (`r3` name, `r4` name length, `r5`
parameter list, `r6` count): runs the program stream file NAME.PGM (1-10
letters, digits or `_`) in the same job and then returns to the caller. The
list holds `count` entries (at most 4) of three doublewords: a buffer's
address, the length of the value in it and the buffer's capacity (at most
32). The called program gets the values as its parameters (call 18); what
it leaves in them with call 29 comes back into the buffers, and the new
lengths into the entries. Returns 0 when the program ended with status 0,
0x10000 plus its status when it ended with another, 0x20000 plus the run
status when it was stopped (a fault or the time limit); -2 no such program,
-13 not authorized, -11 more than 4 programs active, -12 no room to save
the caller. Programs load at fixed addresses, so the kernel copies the
caller's segments, heap and the used part of its stack (up to 16 MiB for all
waiting callers) aside, with its registers, and copies them back when the
called program ends; each active program has its own exception stack. RPG
`DCL-PR ... EXTPGM` calls use it.

Call 32 (2026-12-09), SCREEN (`r3` display file name, `r4` name length,
`r5` field values, `r6` their length, `r7` the buffer's capacity, at most
4096): shows a display file (the objects SNDRCVF shows) for the program.
The values are lines `NAME=value`, one per field the display file names
(at most 15 names of 1-10 letters, digits or `_`, not starting with `Q_`;
values of at most 32 characters). The input fields are edited together
(on a 5250 session as one screen; on the console Tab moves between them),
number fields must hold whole numbers, and F7/F8 page a list. The kernel
then writes every name's value back into the buffer as lines and returns
the key that ended the screen (0 Enter, 3 F3, 12 F12) plus the new length
shifted left 16 bits. -22 when the lines are malformed or the display file
is not valid (a message says why), -2 no such display file, -13 not
authorized, -90 the answer does not fit. `open400i_screen()` in
`open400i_abi.h` wraps it; `apps/mi/screen_form.c` is an order-entry
example (`make check-program-screen`).

Call 29 (2026-12-07), SET_PARAMETER (`r3` index, `r4` value, `r5` length):
replaces the program's parameter `index` (from 0) with up to 32 bytes, for
a CALL_PROGRAM caller to get back (-61 when there is no such parameter).
RPG programs hand their parameters back this way when they end.

Call 30 (2026-12-07), RECORD_POSITION (`r3` name, `r4` name length | op
<< 16 | parts << 24, `r5` key, `r6` key length | from << 32, `r7` buffer,
`r8` capacity), reads a record by its place in key order and returns its
RRN, copying the record like call 12. `name` may be a physical or a logical
file; a logical file brings its own key. op: 1 FIRST, 2 LAST, 3 EQ (the
first record with the key), 4 GE, 5 GT, 6 LE (the last record with the key
or the next lower), 7 LT, 8 NEXT and 9 PREV (the record after or before RRN
`from` in key order; equal keys are in RRN order). The key is the key
fields one after another as they are in a record, blank-padded to the
length of the first `parts` key fields (0: all); EQ to LT compare only
those, which gives partial-key reads. NEXT and PREV with key length 0 take
the key of the record at `from`, which must exist; with the full key given
they work after that record was deleted. A file without a key has RRN order
and takes FIRST, LAST, NEXT and PREV. Returns -61 when there is no such
record, -22 for a bad op, parts or key, plus the record-file errors. The
COBOL file handler and RPG `SETLL`/`READE` build on it.

Call 31 (2026-12-07), SQL (`r3` statement, `r4` length, `r5` buffer, `r6`
capacity), runs one statement of the SQL subset (the `SQL` command's) for
the program, without writing to the console, except the messages of
statements that make or delete objects. A SELECT leaves its rows in the
buffer: a 16-bit item count per row, a 32-bit row count, then each value
as a 16-bit length and its text, row after row. Returns the rows read or
changed (0 for statements without rows), or minus the Open400i message
number on failure (-2 no such table or column, -17 a duplicate key, -22 a
statement that is not valid), with the message as text in the buffer;
-90 when the rows do not fit. A program's statements, and those of the
programs it calls, are one SQL session: a transaction begun with `BEGIN`
is rolled back if the program ends with it open. Embedded SQL
(languages/sql) builds on it.

Call 19 (2026-12-06) sets the run's result text, up to 32 bytes (-90 if
longer; a later call replaces it). After a console run it is printed as
`Program result: text`; in a script, `CALL program ... RTNVAL(&var)`
stores it in a `*CHAR` variable (empty if the program set none), also
when the program fails, so a `MONMSG` can look at it. IBM i has no such
call: there a program returns values through its by-reference parameters.

Pointers are guest virtual addresses and lengths are bytes. The kernel must
validate ranges before accessing them. The initial static ELF loader and
syscall dispatcher load and execute this example, print through the write
syscall, and return its exit status. The program enters PPC problem state. A
pSeries hash-MMU bootstrap inserts mappings through the hypervisor `H_ENTER`
call, using the HPT size advertised by the FDT. Kernel text/data and exception
vectors use segment zero with problem-state access denied. ELF PT_LOAD pages
and a separate stack page use segment one; read, write, and execute access
comes from the ELF flags, with the stack read/write and non-executable. The
QEMU acceptance check verifies PR on syscall entry, expects a problem-state
read from kernel text and a write to ELF read/execute text to fault, then runs
the normal ELF and verifies output/exit. `SYS_WRITE` checks that the buffer is
within a readable loaded region before accessing it; the example also passes
a supervisor-only address and expects `EFAULT` before a valid write. This is a
fixed-layout first-process prototype, not a general VM manager: it has no
address-space creation, mapping teardown, guard pages, demand paging, or
multiple concurrent processes.

## Build status

`make check-user-abi` compiles and links the example with the PPC64 cross
toolchain and checks its ELF class, endian, machine, and entry point. The
QEMU boot check also requires the program's syscall output and clean exit.
Guest object call behavior and its persistent disk record format are described
in [object storage v1](object-storage-v1.md); `make check-object-storage`
validates persistence across two QEMU boots and incomplete-tail recovery.
