# Security review (M7, 2026-12-06)

This review covers the three areas named by the M7 milestone:
authorization boundaries, disk corruption handling, and paths that take
malformed input. It describes Open400i 0.6.0. It was done by reading the
code and running the existing checks. There was no outside audit. Host
fuzz tests of the network, 5250 and SQL code followed on 2026-12-11 (see
Malformed input).

**Verdict.** Open400i is a learning system. Do not use it for data that
matters, and do not make its network ports reachable from other machines.
The boundaries inside the guest hold in every check. The weak points are
the network services and the fact that whoever can read or write the disk
image controls the system.

## Threat model

- **In scope:** a user signed on as an ordinary profile; a program run by
  that user, which can make any syscall with any arguments; a disk image
  damaged by a crash or a bad write; a network peer that can reach the
  forwarded ports.
- **Out of scope:** a person with access to the host. The disk image is a
  plain file, and QEMU's monitor and the host user can read or change all
  guest memory. Side channels in the emulated CPU are also out of scope.

## Authorization boundaries

| Boundary | How it is enforced | Checked by |
|---|---|---|
| Problem state against kernel | Programs run in problem state with their own page mappings. Syscalls take only ranges that the loader mapped for the job, with read/write flags (`user_range_accessible` in `kernel/user.c`), and then check that those ranges are in guest RAM. A program that faults ends only its own job. | `check-user-fault` (eight kinds of fault), `check-system-namespace` |
| `SYSTEM/` objects | Kernel only. Calls with a user ID get -13 and listings leave them out. | `check-system-namespace` |
| Object authority | Owner, group, public read, private authorities and authorization lists, checked in the object store and in every command that reads or changes an object. | `check-object-authority` (14 boots), `check-object-storage` |
| Profiles | Only a security administrator manages other profiles. The last enabled administrator cannot be removed. Three bad passwords disable a non-administrator. | `check-profile-admin`, `check-password-rules` |
| Passwords | PBKDF2-HMAC-SHA256 with 10,000 rounds and a 16-byte salt per password, compared in constant time. The plain password is never stored. | `profile_store_model` host test |
| SQL and record files | SQL runs through the same record-file calls as the commands, under the signed-on user's authority. | `check-sql`, `check-record-file` |

Findings:

| # | Severity | Finding | Status |
|---|---|---|---|
| A1 | Medium | Administrators are never disabled after bad passwords, so `SECADM` could be guessed without limit at the console, including over the network. | Mitigated in 0.6.0: each bad administrator password in a row waits 1, 2, 4, 8, 16, then 30 seconds before the next try ("Next try allowed in N s."). A successful sign-on resets the count. |
| A2 | Low | Salts come from the timebase and the profile's IDs. They are unique in practice but predictable. This matters only to someone who already has the disk image. | Accepted for a learning system. |
| A3 | Info | `open400.recover=secadm` resets the administrator. Anyone who can change QEMU's command line can use it. That is the same person who can already edit the disk. | By design (README, "Recovering a lost administrator password"). |

## Disk corruption

- Every object record has a checksum. A bad record ends the log at that
  point, and the mount keeps everything before it.
- Two banks and two selectors make compaction atomic. The model test runs
  a crash at every write point of a compacting workload
  (`make check-object-store-model`).
- A torn tail, a damaged save-file part and a damaged audit entry are each
  detected and reported (`check-object-storage`, `check-save-restore`,
  `check-audit-log`).
- A failed disk write fails that call only. The next call mounts the store
  again from disk (`check-storage-error`, with QEMU `blkdebug`).

| # | Severity | Finding | Status |
|---|---|---|---|
| D1 | Info | Checksums find accidents, not tampering. Anyone who can write the image can change any object, profile or audit entry and fix the checksum. | By design; out of scope. |
| D2 | Low | Profiles, the audit log and job logs are plain records. Anyone who can read the image sees user names, groups, salts and password verifiers. They can then guess passwords offline, at the cost of 10,000 HMAC rounds per guess. | Accepted; keep image files private. |

## Malformed input

| Input | Handling | Status |
|---|---|---|
| Ethernet, ARP, IPv4, ICMP, UDP, TCP (`kernel/net.c`) | Every length is checked against the frame before it is read. IPv4 and TCP checksums are verified. Fragments are dropped and IP options are skipped. Echo replies are at most 1400 bytes. The receive ring is 1 KiB and data past it is dropped. | Reviewed. Fuzzed on the host since 2026-12-11 (`make check-net-fuzz`): fixed a receive-queue bounds check that could wrap around (the device's length is trusted less now), and half-open handshakes that held a connection slot for good (see N5). |
| Telnet and 5250 records (`kernel/tn5250.c`) | Records are capped at the buffer size and subnegotiations at 64 bytes. Answer fields are matched to known fields by position and cut to the field width. Display-file fields are at most 32 wide and the copy buffers hold 40. | Reviewed. One display bug fixed (an input field at row 1, column 1 now starts at column 2, because a 5250 field needs an attribute position before it). Fuzzed on the host since 2026-12-11 (`make check-tn5250-fuzz`): fixed the cursor address of a full field ending in column 80 (it pointed off the screen). |
| Console lines, commands and script steps | Fixed-capacity readers. Characters past the capacity are ignored, and so are control characters. | Covered by the command checks. |
| SQL text | One statement of at most 191 characters (95 in a script), parsed into fixed tables. Bad statements fail with a message. | Fuzzed on the host since 2026-12-11 (`make check-sql-fuzz`): fixed an argument buffer that eight long key columns overflowed, and a table that could fail to open as damaged right after a file with a longer key. |
| ELF programs | The loader checks headers, segment bounds and flags before mapping. | `check-user-fault`, the program-catalog checks |

Network findings:

| # | Severity | Finding | Status |
|---|---|---|---|
| N1 | High | The remote console and 5250 sessions share the one console session. If a user disconnected while signed on, the next connection got that session without a password, and so did a peer that connected while the console was signed on. | Fixed in 0.6.0: a connection that arrives while a profile is signed on locks the console until that profile's password is typed (on either side). Bad passwords count toward disabling the profile; when a non-administrator is disabled the system halts. An open display-file screen ends as F3. `check-remote-console` covers it. |
| N2 | High | Nothing is encrypted. Passwords and data cross the connection in clear text. | By design for this version; use only on 127.0.0.1. |
| N3 | Medium | Initial TCP sequence numbers come from the timebase and are predictable, so a peer on the same network could inject data into a connection. | Open. QEMU's user-mode network keeps other machines off that network. |
| N4 | Low | ARP replies addressed to the guest are believed, so a peer on the same network could redirect the guest's traffic. | Accepted; the same limit applies as for N3. |
| N5 | Low | There is no limit on connection attempts or packets per second. A peer can keep the console connection, or the 3 SQL service connections (port 4400, 2026-12-10), busy and lock others out. The SQL service counts failed passwords like the console's sign-on, so guessing disables a non-administrator profile. | Accepted for a single-user learning system. Since 2026-12-11 a handshake that is not finished within 3 s frees its connection, so SYNs alone no longer hold the slots. |

## Next steps

1. Done 2026-12-11: `make check-fuzz` (network, 5250 and SQL code built
   for the host with sanitizers). Coverage-guided fuzzing (libFuzzer or
   AFL) of the same harnesses would go further.
