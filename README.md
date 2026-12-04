# Open400i

Early open-source prototype toward an independent, AS/400-inspired learning
environment with a documented IBM i source-portability profile.

## Documentation
See the [implementation plan](docs/plan.md), [MI ABI](docs/mi-abi-v1.md), and
[RPG/COBOL portability profile](docs/language-compatibility.md).
The first guest object-store format and syscalls are in
[object storage v1](docs/object-storage-v1.md).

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

QEMU starts in the current terminal with a text console. After its boot and
storage checks, the kernel shows a menu: press `1` to launch the ELF stored on
the disk, or `0` to halt. After a program exits, the kernel reports its status
and returns to the menu so another job can run. To exit QEMU, press **Ctrl-A**,
release the keys, then press **X**.

To run the automated boot check instead:

```bash
make check-boot
```

The check allows up to 80 seconds for SLOF firmware to boot under TCG, captures
output in `build/qemu-boot.log`, answers `1` at the boot menu, and verifies the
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

`make check-sequential-jobs` boots QEMU once, runs two separate catalog jobs,
checks that both return status 0 and reach `Job complete`, then selects `0` to
halt. It also checks that the catalog and payloads are present in the test disk.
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
Before the program menu, select profile `1` for `STUDENT` or `2` for `GUEST`.
Each profile asks you to enroll a password on first use and verifies it on
later boots. To run the second catalog program as `STUDENT`, set
`BOOT_CHOICES=1,learnme,learnme,2` (profile, password, confirmation, program).
For multiple jobs in one boot, use `BOOT_CHOICES=1,learnme,learnme,1,2,0`.
These are local learning credentials, not suitable for real accounts. The
storage driver still transfers
one 512-byte block per synchronous command; partitions, queued I/O, and general
storage-error recovery are not implemented. If another QEMU process holds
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
interruption. A kernel-owned profile object persists the `STUDENT` (ID 1000)
and `GUEST` (ID 2000) profiles and their shared training group. On first use,
each profile enrolls a password; later boots verify it before running jobs.
This local training login uses a timebase-derived salt and is not suitable for
real accounts. New objects record their owner and group; owners can grant
public or group read/list access while retaining control over writes and
deletion. `GETUID` reports the current job identity. `CHGPWD` lets an
authenticated user change their own password; administrative reset/recovery
and profile creation/deletion are still ahead.

After sign-on, the console accepts `HELP`, `CRTLIB name`, `WRKLIB`,
`CRTOBJ library/name text`, `DSPOBJ library/name`, `WRKOBJ`, `WRKJOBQ`, `DSPJOB`,
`SBMJOB <catalog-name|number>`, `RUNJOB`, `CHGPWD`, and `SIGNOFF`. `CRTLIB` registers an
owned namespace, `WRKLIB` lists the signed-on user's libraries, and `CRTOBJ`
creates or replaces a value in an owned library. `DSPOBJ` reads it subject to
object authority. Library metadata currently uses a private marker object;
this is not IBM i's full library object model, and MI calls may still use
arbitrary namespaced object names. `CHGPWD` requires the current password and
confirms the replacement before saving it. `WRKOBJ` lists only objects the
signed-on profile can read. `SBMJOB` queues a catalog program in a profile-owned
persistent queue (up to four pending jobs); `WRKJOBQ` lists it and `RUNJOB`
executes the first pending job synchronously. A crash before the queue update
can cause a completed job to run again, so execution is at least once. The
kernel saves its status plus up to 2 KiB of output in a profile-owned job log.
`DSPJOB` displays the latest completed job, including after reboot. This is an
early CL-like interface, not IBM CL: jobs do not run concurrently and only the
latest log per profile is retained.
The command shell and reboot-persistence checks are:

```bash
make check-command-shell
make check-job-log
make check-job-queue
make check-password-change
```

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
is zero and uses SPRG0-SPRG2 as kernel-owned scratch state. A configurable
exception framework, virtual-memory manager, general allocator, and queued or
multi-block storage remain outstanding M1 tasks.
