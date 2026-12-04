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
Malformed or unsupported images are rejected; this is intentionally a small
static loader, not a general-purpose ELF implementation.

## System calls

A program places the system call number in `r0`, arguments in `r3` through
`r8`, and executes ordinary `sc` (system-call level 0). The kernel returns a
signed result in `r3`. The supervisor-only `sc 1` encoding is used by this
kernel for PAPR hypercalls and is not the application syscall instruction. The
initial calls are:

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
