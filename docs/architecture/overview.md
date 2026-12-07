# Architecture overview (0.6.0)

Open400i is one freestanding big-endian PPC64 kernel (`build/open400i.elf`)
plus separately built ELF programs that run in problem state. QEMU's SLOF
firmware loads the kernel. Everything else (console, storage, network,
jobs, commands, scripts, database) is in the kernel. There is no C library
and nothing is linked from outside the tree.

```text
                 serial console (hvterm)      TCP 23 / 5250 (spapr-vlan)
                          \                      /
   boot/entry.S ──► kernel.c: console, sign-on, commands, scripts, screens, jobs
                          │        │         │          │          │
                     user.c +   object_   profile_   record_file  net.c ─ tn5250.c
                     syscall.S  store.c   store.c    data_queue    (IPv4, TCP)
                     (ELF, MI   (log on   (users,    sql.c
                     syscalls)  disk)     passwords) decimal.c
                          │        │
                       mmu.c    vscsi.c (sPAPR virtual SCSI, raw 12 MiB disk)
```

## Layers

| File | Role |
|---|---|
| `boot/entry.S`, `linker.ld` | Entry from SLOF, stack, clearing BSS, the jump to `kernel_main`. SLOF relocates only BSS, stack and TOC, so initialized pointers in data keep link-time addresses. Set pointers at run time. |
| `kernel/kernel.c` | The device tree (RAM, timebase, RTAS clock), page allocator and heap checks, the decrementer timer and exception vectors. Also the console readers and writers, sign-on, the command interpreter, command scripts and their jobs, display files, the job queue and history, messages, and the audit log. |
| `kernel/mmu.c` | Hash page table entries through `H_ENTER`. Kernel addresses are in segment 0, with no problem-state access. A program's pages are in segment 1. |
| `kernel/user.c`, `kernel/syscall.S` | The static ELF loader, the problem-state transition, the MI syscall dispatcher ([MI ABI v1](../mi-abi-v1.md)) and recovery from user faults. |
| `kernel/vscsi.c` | The sPAPR virtual SCSI client: block reads and writes with TCE-mapped buffers, and the program catalog at the start of the disk. |
| `kernel/object_store.c` | Objects as an append-only, checksummed log in two banks with redundant selectors. Compaction is atomic. A group of records commits as a unit, for values of up to 64 KiB ([object storage](../object-storage-v1.md), [storage formats](../storage-formats.md)). |
| `kernel/profile_store.c` | `SYSTEM/PROFILES`: profiles, groups, flags, PBKDF2-HMAC-SHA256 verifiers and password history. |
| `kernel/record_file.c`, `kernel/data_queue.c`, `kernel/decimal.c` | Record files with fields and keys, data queues, and exact decimal arithmetic. Each is stored as an ordinary object, so object authority applies. |
| `kernel/sql.c` | The SQL subset, run on record files through the same calls as the commands. |
| `kernel/net.c` | The spapr-vlan driver and a polled IPv4 stack: ARP, ICMP echo, UDP echo and one TCP connection. |
| `kernel/tn5250.c` | Telnet 5250: an ANSI screen model of the console turned into 5250 records, and display-file screens. |

## Control flow

- **Boot:** checks, network, storage mount, program catalog and profile
  table, then the sign-on loop. After sign-on comes the program menu and
  the command loop. `SIGNOFF` halts the system.
- **One console session:** the serial console, the remote console (port
  23) and a 5250 session (port 5250) share one session. Input is polled.
  `console_read_char` also polls the network, handles connection events
  and locks the console when a connection arrives while a profile is
  signed on.
- **Jobs:** `SBMJOB` queues a program or a script and `RUNJOB` runs it.
  Programs run one at a time in problem state, with a time limit enforced
  by the decrementer. `RUNJOB *ALL MAXACT(n)` takes turns between script
  jobs one step at a time. Each job has a log and an entry in the history.
- **Storage writes:** each command's change is one object put, or one
  record group, which commits as a unit. A failed disk operation fails
  that call, and the next call mounts the store again.

## Tests

The guest is tested through QEMU only (`make check-*`, listed in the
README). Python tools drive the serial console, a TCP client, a 5250 client
and the real `tn5250` program. Host-side model tests build
the object store, profile store, record file, data queue and decimal code
natively and test them in isolation (`check-*-model`).
