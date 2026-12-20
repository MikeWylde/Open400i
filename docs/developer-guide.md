# Open400i developer guide

Building Open400i from source, its automated checks, and how the
prototype is put together. Using the system is documented on the
website, <https://open400i.github.io/>.

## About the prototype

Early open-source prototype toward an independent, AS/400-inspired learning
environment with a documented IBM i source-portability profile.

## Documentation
See the [implementation plan](plan.md), [MI ABI](mi-abi-v1.md), and
[RPG/COBOL portability profile](language-compatibility.md).
The first guest object-store format and syscalls are in
[object storage v1](object-storage-v1.md); the kernel's own records
(profiles, job queues and logs, message queues) are in
[storage formats](storage-formats.md).
Release 0.6.0 adds an [architecture overview](architecture/overview.md),
the [supported QEMU settings](qemu-settings.md), the
[known differences from IBM i](differences-from-ibm-i.md), the
[release process](release.md) (`make release`,
`make check-reproducible`) and a [security review](security-review.md).
Release 0.8.0 adds the compilers that run inside Open400i (C, COBOL, RPG
and embedded SQL), keyed record files shared by them, help, spooled output
and printing, and screens for programs: MI call 32, RPG `EXFMT` and COBOL
`CALL "O4SCREEN"`. Release 0.8.3 adds pick lists, batch compiles,
COBOL debugging, decimal places in record files and SQL, record locks,
objects up to 128 KiB and the SQL service on TCP port 4400. Release 0.8.4
adds texts for the system's message IDs (`MSGF(*SYSTEM)`), break messages
(`SNDBRKMSG`), `CHGJOB ENDSEV`, object-store transactions, so a command that writes
several objects keeps all of its writes or none after a crash, and separate
sessions for telnet clients on TCP port 2424. Release 0.8.6 (in progress)
lets another session answer a job's inquiry (`WRKINQ`, `RPYINQ`) and runs
the programs of jobs side by side in time slices.
For continuation in another coding assistant, see the
[Claude handoff](claude-handoff.md).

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

## Build checks

To run the automated boot check instead:

```bash
make check-boot
```

The check allows up to 80 seconds for SLOF firmware to boot under TCG, captures
output in `build/qemu-boot.log`, enrolls the default test profile if needed,
answers `1` at the command menu, and verifies the
boot banner, FDT discovery, memory checks, storage, object-store mount, and user
program exit. It attaches a disposable 256 MiB SCSI disk and terminates QEMU
after the guest exits. The object selectors use LBAs 16380–16381, the two
object banks use LBAs 16384–24575, and stream files use the rest of the disk
from LBA 24576 (256 MiB since 2026-12-07, 64 MiB before that; a 12 MiB disk
from before 2026-12-06 simply has no stream files).

Expected kernel lines include:

```text
Open400i 0.8.6 booted on QEMU pseries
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
`build/open400i-data.img` as a raw SCSI disk. To put several statically linked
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
storage driver polls (no interrupts). Since 2026-12-06 a command moves up to
eight 512-byte blocks (one DMA page), and a transfer of up to 32 blocks sends
up to four commands before waiting, so the device works on them at the same
time and answers them in any order (matched by tag): a 16 KiB object is read
as four commands in flight together, and program images load four pages per
round trip. The caller still waits for the whole transfer. Record headers,
commits and bank selectors are still written one block per command, in
order, each after the previous one finished. `DSPSYSSTS` shows
`Disk reads:` and `Disk writes:` (commands and sectors since boot) and
`Disk queue:` (transfers with more than one command in flight, the most in
flight at once, and answers that overtook an earlier command). Partitions,
interrupt-driven completion, and I/O that overlaps program execution are not
implemented. While the console waits for a key (2026-12-11) the processor
sleeps with `H_CEDE` until the next decrementer tick, at most 10 ms, instead
of spinning; the network and the SQL service are polled after each tick.
`DSPSYSSTS` counts these sleeps (`Idle sleeps:`). Since the same day the
LAN's interrupt goes through the XICS interrupt controller (RTAS
`ibm,set-xive` and `ibm,int-on`, `H_VIO_SIGNAL`), so an arriving frame ends
the sleep at once; the interrupt is let through (CPPR) only during the
sleep, and the 0x500 code accepts and ends it (`H_XIRR`, `H_EOI`). QEMU's
console refuses `H_VIO_SIGNAL`, so keys are still found by the tick; the
disk is still polled. `DSPSYSSTS` shows `device interrupts:` and how many
devices raise them (`make check-sql-service` checks the LAN's). Storage errors (2026-12-06): when a disk read or write fails,
that one operation fails, and the next object-store call mounts the store
again from disk, exactly as a boot does. A half-written record is ignored and
later overwritten, and nothing kept before the error is lost. Reads keep
working even while the disk refuses writes. `DSPSYSSTS` shows `Storage
recoveries:` since boot. `make check-storage-error` makes QEMU's `blkdebug`
driver fail one write and checks that the system carries on.

Host fuzz tests (2026-12-11): `make check-fuzz` builds the code that reads
network input for the host, with the address and undefined-behaviour
sanitizers when the compiler has them, and feeds it seeded random input.
`check-net-fuzz` (tests/net_fuzz.c) includes `kernel/net.c` with
`OPEN400I_HOST_TEST`, so its hypervisor calls and time base come from the
test; it plays four peers sending ARP, ICMP, UDP and TCP (handshakes and
data in order, plus damaged and random frames) and checks every frame the
stack sends. `check-tn5250-fuzz` plays a 5250 emulator against
`kernel/tn5250.c` and checks every record sent. `check-sql-fuzz` runs
generated and damaged SQL statements through `kernel/sql.c` and
`kernel/record_file.c` over an object store in memory, and checks that every
stored table still loads. Each prints its counts; a failure prints the
generator's state, and a seed can be given as the test's second argument
(`build/sql-fuzz-test 30000 7`). `FUZZ_STEPS=10` runs ten times as long.
They found and fixed: a receive-queue bounds check that could wrap around,
half-open TCP handshakes that kept a connection slot for good (they now
end after 3 s), a 5250 cursor address one past a full field (off the
screen in column 80), a `CREATE TABLE` argument buffer too short for eight
long key columns, and a stale key length that could make a table fail to
open as damaged right after a file with a longer key. If another QEMU process holds
the default test image open, select a separate image with
`make check-boot QEMU_TEST_DISK=/tmp/open400i-test-disk.img`.

### Commands that write several objects

Wrap a kernel command that writes more than one object in
`object_store_transaction_begin()` and `object_store_transaction_end()`
(see `command_transaction_end()` in `kernel/kernel.c`), so that a crash or a
disk error keeps all of its writes or none. Transactions nest; only the
outermost end commits. `make check-object-store-model` cuts power at every
write of transactional workloads, and `make check-transactions` fails the
second write of `CRTLF` in QEMU. The on-disk rule is in
docs/object-storage-v1.md, "Transactions".

### Separate sessions

A telnet client on TCP port 2424 gets a session of its own (up to
`NET_SESSION_SLOTS`, 2): `session_main()` in `kernel/kernel.c` runs the
sign-on and the command loop on the session's own kernel stack, and while
it runs, `session_current` sends console output to its connection and reads
keys from it only. Sessions take turns only where a wait allows it
(`session_wait_ok`: the sign-on prompt, the command prompt and a
`SNDUSRMSG` reply). A global that belongs to the signed-on user or to the
command line must move with the session: add it to `session_state_move()`.
Programs still run on the console only. `make check-separate-sessions`
drives the console and two sessions at once with
`tools/multi_session_check.py`. A job waiting at an inquiry lists it in
`waiting_inquiries` (WRKINQ, RPYINQ); `sessions_run()` also gives a turn
to a session whose inquiry got a reply, since no key arrives there
(`make check-inquiry-sessions`).

### Jobs side by side

`RUNJOB *ALL MAXACT(n)` runs each active job on its own kernel stack
(`job_slot_prepare`), and its programs in its own user context and address
space: `user_context_select(slot)` (kernel/user.c) switches the state of a
running program (frame, regions, parameters, output, called programs,
exception stacks, floating-point registers) and `mmu_select_space()`
(kernel/mmu.c) points the user segment at the slot's 64 MiB of RAM. Kernel
code that touches user memory must go through `user_to_kernel()`, never the
user address itself, because only space 0 maps addresses to themselves. A
program's time slice ends in the decrementer handler (syscall.S), which
saves every register in the frame and calls `open400i_slice_dispatch()`;
that charges the slice to the time limit and calls `open400i_job_preempt()`
(kernel.c) to give the other jobs a turn. `make check-side-by-side` runs two
programs at the same addresses and checks their memory and registers.

### The printer

`make run`, `make run-languages` and the release's `run.sh` give QEMU a
second pSeries virtual terminal at address 0x71000020, connected to a file:
`build/printer.txt` (or `printer.txt` in a release folder), appended to on
each start. `PRTSPLF`, the printer writer (`STRPRTWTR`) and option 6 on Work
with Spooled Files send text there, each spooled file after a heading line
and followed by a form feed. Set `PRINTER_FILE=...` on `make run` for
another file. Without that terminal the commands answer "No printer".
`make check-spool` covers spooled files without a printer and
`make check-print` with one.

## First MI program artifact

The Open400i syscall register contract and its freestanding example are in
[docs/mi-abi-v1.md](mi-abi-v1.md). Build and inspect the standalone PPC64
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

## A disk with the compilers

`make run` boots a disk with only the sample program. To work with the
compilers inside Open400i, build them once and boot the languages disk:

```bash
make cobol rpg sql        # cobol downloads GnuCOBOL 3.2 and GMP 6.3.0
make run-languages
```

`make cobol` first checks for the cross compiler, its binutils, `m4` (GMP's
configure needs it) and `make`, and names the packages to install if one
is missing. When a configure or make step fails, it prints the end of that
step's log.

`build/open400i-languages.img` holds OCC, COBOL (COBC.PGM, libcob, libgmp),
RPG (RPGC.PGM, librpg), SQLPRE.PGM, the examples of languages/c, cobol, rpg
and sql, and `try.txt` (languages/try-languages.txt), which lists commands
to type. `make run-languages` makes the disk only when it is missing, so
your work on it stays; `make languages-disk` makes it again, without your
work, after a compiler changed. `make check-languages-disk` checks a copy:
try.txt displays, and one example in each language compiles and runs.

## RPG and COBOL host examples

The host-side language pilot contains a fixed-format COBOL arithmetic example
and an RPG IV example. Install GnuCOBOL for the COBOL check and build the
JaRIKo fat JAR for the RPG check; see the [language profile](language-compatibility.md)
for exact versions and setup. Then run:

```bash
make check-languages
```

Set `JARIKO_JAR` to JaRIKo's `rpgJavaInterpreter-core-all.jar` to enable the RPG
run. The command reports a missing compiler/runtime as `SKIP`, and fails with
status 2 when no example can run. A host pass does not establish IBM i
portability; the same source must still be compiled and checked on the stated
IBM i compiler level.

## Current scope

This repository is an early boot prototype for an independent AS/400-inspired
learning environment. It boots a PPC64 kernel on QEMU pSeries and exercises an
early page allocator and a basic periodic decrementer interrupt. It does not
yet provide a guest RPG/COBOL compiler/runtime (the command shell, job
queues, record files, SQL, 5250 sessions and the C compiler came later; see
above). It can load a named ELF from the guest disk, enter problem
state, use the initial syscall ABI, exit, remove that job's HPT mappings, and
return to the menu for another sequential job. This remains a fixed address
layout with one active process at a time; user fault recovery and concurrent
jobs are not implemented. The project goals and remaining milestones are in
[docs/plan.md](plan.md).

The entry code first sets MSR[SF] (64-bit mode; 2026-12-07): SLOF may enter
in 32-bit mode, where record-form instructions set CR0 from the low 32 bits,
so GCC's 64-bit bit-mask tests failed for values 32-63.
The kernel scans high memory for the FDT because QEMU's SLOF ELF boot path does
not pass it in the initial argument registers. The entry code computes SLOF's
ELF relocation delta and applies it to the stack, BSS, and TOC so they refer to
the loaded image. The timer prototype installs a relative branch at the
Book3S decrementer vector (`0x900`), counts three interrupts, and rearms DEC
every 10,000,000 timebase ticks. It assumes the QEMU pSeries exception prefix
is zero and uses SPRG0-SPRG2 as kernel-owned scratch state. A
virtual-memory manager and general allocator remain outstanding M1 tasks
(multi-block and queued transfers and the exception handlers for every
reachable vector exist since 2026-12-06).

## License

Open400i's own code is under the [MIT License](../LICENSE), copyright (c) 2026
Mihai-Nicolae Popescu. The source is at <https://github.com/MikeWylde/Open400i>. The repository and the release archive contain no
third-party code. `make cobol` downloads and compiles GnuCOBOL and GMP,
which keep their GNU licenses; see
[third-party notices](../THIRD_PARTY_NOTICES.md) for them and for the tools
used to build and run Open400i. The 5250 sign-on display names the license.
