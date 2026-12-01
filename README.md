# Open400i

Early open-source prototype toward an independent, AS/400-inspired learning
environment with a documented IBM i source-portability profile.

## Documentation
Everything about the project you find it here.
https://open400i.github.io/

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

QEMU starts in the current terminal with a text console. The kernel currently
prints its boot status, verifies two allocated pages, then halts. To exit QEMU,
press **Ctrl-A**, release the keys, then press **X**.

To run the automated boot check instead:

```bash
make check-boot
```

The check allows up to 60 seconds for SLOF firmware to boot under TCG, captures
output in `build/qemu-boot.log`, verifies the boot banner, FDT discovery, the
RAM fallback, and the page allocator, then stops the halted guest. A timeout is
expected because the kernel has no shutdown path yet.

Expected kernel lines include:

```text
Open400i 0.1.0 booted on QEMU pseries
FDT found
RAM map invalid
Page allocator OK
```

`RAM map invalid` is a known limitation: FDT discovery works, but the current
memory-range parser rejects QEMU's range. The early allocator therefore uses
the configured RAM size below. Do not interpret the two-page check as proof of
a complete memory manager.

## Changing guest RAM

The initial page allocator uses the configured guest RAM size, defaulting to
512 MiB. The build-time bound and QEMU's actual RAM must match. Clean before
changing sizes so the kernel is rebuilt with the new bound. For example, to
use 1 GiB:

```bash
make clean
make QEMU_RAM_MIB=1024
make check-boot QEMU_RAM_MIB=1024
```

## Current scope

This repository is an early boot prototype for an independent AS/400-inspired
learning environment. It boots a PPC64 kernel on QEMU pSeries and exercises an
early page allocator. It does not yet provide a command shell, jobs, database,
5250 terminal, or RPG/COBOL compiler/runtime. The project goals and remaining
milestones are in [docs/plan.md](docs/plan.md).

The kernel scans high memory for the FDT because QEMU's SLOF ELF boot path does
not pass it in the initial argument registers. Fixing FDT memory-range parsing
and deriving the kernel's loaded bounds from the firmware handoff remain
outstanding boot and memory tasks.
