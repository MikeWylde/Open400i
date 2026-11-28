# Open400i

Open-source independent implementation of an IBM AS/400-inspired
and IBM i-compatible computing environment.

## Documentation
Everything about the project you find it here.
https://open400i.github.io/

## Objectives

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

## Build

```bash
make check-toolchain
make
