# Supported QEMU settings

Open400i runs only as a QEMU guest. This page lists the settings the checks
use. Anything else is untested, so treat it as unsupported.

## Tested host

- QEMU 10.2.1 (`qemu-system-ppc64`, Ubuntu package), with its bundled SLOF
  firmware (release 20251026). The guest runs under TCG, which emulates the
  CPU on an x86-64 host.
- Cross-compiler: `powerpc64-linux-gnu-gcc` (GNU C, big-endian ELFv2).
- The 5250 checks: Python 3, plus the `tn5250` program for
  `make check-5250-emulator`, which is skipped if `tn5250` is missing.

## Machine

| Setting | Value | Notes |
|---|---|---|
| Machine | `-M pseries` | PAPR (sPAPR) machine. The kernel uses hypervisor calls for the console, storage, LAN and memory translation. |
| CPU | `-cpu power8` | The kernel is built with `-mcpu=power8` and runs in big-endian mode. Other CPU models are untested. |
| CPUs | one (the QEMU default) | Only the boot CPU is used. `-smp` above 1 is untested. |
| Memory | `-m 512M` | The kernel is built for the same size (`QEMU_RAM_MIB`, default 512). To change it, rebuild with the same value (README, "Changing guest RAM"). |
| Console | `-nographic` | The serial console is the PAPR virtual terminal (`hvterm`). QEMU's VGA and USB devices are present but not used. |
| Firmware | QEMU's default SLOF | `-kernel build/open400i.elf` is the boot path. SLOF loads the ELF. |
| Accelerator | TCG (the default) | KVM on a POWER host is untested. |

## Storage

- One raw disk on the virtual SCSI adapter:
  `-drive file=DISK.img,if=scsi,format=raw`.
- The disk is 256 MiB (since 2026-12-07, a sparse file; 64 MiB from 2026-12-06). The object store uses fixed block
  addresses in its first 12 MiB (README, "Build and run") and stream files
  use the rest; a 12 MiB disk still works, without stream files, and
  `make run` grows an older run disk to 256 MiB. `tools/seed_qemu_disk.py` writes a
  fresh disk with the program catalog. `make release` puts one in the
  archive.
- qcow2 and other formats are untested, and so is a second disk.
- `make check-storage-error` uses QEMU's `blkdebug` driver on purpose to
  fail single writes.

## Network

- `-M pseries` always adds an `spapr-vlan` LAN device, so the network
  driver starts on every boot.
- The guest address is fixed: 10.0.2.15/24, gateway 10.0.2.2. That matches
  QEMU's user-mode network: `-nic user,model=spapr-vlan`. Other network
  back ends (tap, bridge) are untested and would need the same addresses.
- Services: ICMP echo, UDP echo on port 7, the plain-text remote console on
  TCP port 23, 5250 sessions on TCP port 5250 (one of these two at a time),
  the SQL service on TCP port 4400 (2026-12-10; up to 3 connections
  besides the console's), and separate sessions on TCP port 2424
  (2026-12-14; up to 2, each with its own sign-on and command line).
- To reach the guest from the host, forward the ports to 127.0.0.1 only:

```sh
-nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:2323-:23,hostfwd=tcp:127.0.0.1:5250-:5250,hostfwd=tcp:127.0.0.1:4400-:4400,hostfwd=tcp:127.0.0.1:2424-:2424
```

A telnet client on port 2424 (`telnet 127.0.0.1 2424`) gets a separate
session: its own sign-on, profile, command line and break messages, while
the console and the port 23 or 5250 client keep theirs. Sessions take
turns at their prompts, so a long command in one holds the others until
it finishes. Programs (`CALL`, the compiles, program jobs) run on the
console only for now.

The SQL service is a line protocol a program or `nc 127.0.0.1 4400` can
use: the guest asks for a profile and its password, then takes one SQL
statement per line and ends each answer with `OK.` or `FAILED OPNnnnn.`
(`QUIT` ends the connection). Each connection is its own SQL session: a
`BEGIN` there is rolled back if the connection closes before `COMMIT`.
Statements run while the console waits at its command line or profile
prompt. While a console command or job runs (2026-12-11), the service
still takes connections and signs clients on, and a statement sent then
waits: the client gets `Waiting: the system is running a command; the
statement runs when it ends.` and the answer follows once the console is
free. `NETSTAT` counts the statements that waited. A program that computes
for a long time without output or system calls still holds everything up.
`tools/sql_service_check.py` drives it from the host.

Nothing on the network is encrypted or rate-limited. A password typed on
the remote console, in a 5250 session or to the SQL service crosses the
connection in clear text. Never forward these ports to an address that other machines can
reach (see [security review](security-review.md)).

## Timing

SLOF takes 20 to 40 seconds to start under TCG. The checks allow 80 to 150
seconds for each boot. The timebase is read from the device tree
(512 MHz on QEMU pseries). The clock comes from the firmware's RTAS
`get-time-of-day` call, in UTC.
