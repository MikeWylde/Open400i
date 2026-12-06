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
the displayed number loads that ELF into a 2 MiB staging area. Console input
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
the README and `docs/storage-formats.md`); the job needs change authority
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
the file; adding, updating and deleting need change authority.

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
field). The buffer holds the record length, key length and field count (2
bytes each), 2 zero bytes, then per field its name (10, blank-padded), type
(`A` or `S`), length, offset in the record (2) and 2 zero bytes.
`include/open400i_record.h` decodes it and reads or sets a field in a
record buffer (`open400i_record_field_find`, `_get_text`, `_set_text`,
`_get_number`, `_set_number`); a changed record goes back with call 16,
which checks number fields again (-22). `apps/mi/record_fields.c` uses it
(`make check-record-file`). IBM i programs get this from externally
described files at compile time; here a program asks at run time.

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
