# Open400i implementation plan

## Goal and scope

Build an independent, open-source AS/400-inspired learning environment that boots on QEMU's `pseries` machine and supports business programs written in RPG and COBOL that can also be built and run on a real IBM i system, within a clearly documented portable subset.

The primary compatibility goal is **source portability**, not binary compatibility: users write one program and build it separately with Open400i's toolchain here and IBM's licensed compiler on IBM i. Target commonly used RPG IV/ILE RPG and COBOL/ILE COBOL language features, then add portable SQL and selected service interfaces. Open400i will define and document its own runtime, object formats, and application ABI. It will not load IBM i program objects or claim to reproduce IBM's SLIC/TIMI implementation. IBM documents separate ILE RPG and ILE COBOL compiler/runtime models, and embedded SQL support for both, so language and database compatibility need explicit, testable profiles.

The learning objective is that a person without IBM i access can practice the language and application concepts locally. When they later have licensed IBM i access, the same portable source should compile and behave consistently there, subject to the documented compatibility profile and validation on IBM i.

## Platform assumptions

- QEMU system emulation, `qemu-system-ppc64 -M pseries`, with POWER8 as the initial CPU baseline.
- Start with QEMU TCG so development does not depend on a POWER host; use KVM where available as an optional acceleration path.
- Use the platform firmware/device tree and paravirtualized `virtio` devices where practical. Avoid hard-coded physical addresses for console, storage, and interrupts.
- Keep the current PPC64 big-endian target as the first boot target, but isolate endian-sensitive disk and network formats so a future little-endian port remains possible.
- Make the compiler front end and shared language runtimes host-side components where practical. Use the PPC64 guest for operating-system services and realistic job execution; do not require language developers to wait for the OS kernel before trying source examples.
- Treat the current ELF entry point, provisional load address, and console register as unvalidated prototypes. First milestone replaces those assumptions with a verified firmware handoff and device-tree based discovery.

QEMU describes `pseries` as an sPAPR guest environment, supports POWER8, and provides SLOF firmware plus virtio devices. This gives a practical virtual Power platform, but does not emulate the proprietary IBM i machine interface.

## Architecture

1. **Boot and hardware abstraction** — firmware entry, device tree parsing, exception vectors, timebase, interrupt controller, memory map, serial console, and virtio block/net.
2. **Kernel core** — physical and virtual memory, allocator, synchronization, interrupt dispatch, timers, and a small driver model.
3. **Machine interface (MI)** — documented syscall/object operations between compiled programs and the OS. Keep it independent from PowerPC instructions and internal kernel structures.
4. **Object and storage layer** — typed objects with names/libraries, ownership and authority, durable object IDs, journaling, recovery, and a single-level address space backed by RAM and disk.
5. **Process and job services** — job queues, scheduling, activation contexts, messages, job logs, and user profiles/authorization.
6. **Userland** — command interpreter first; then filesystem/import-export tools, SQL service, and language runtimes.
7. **Access and operations** — 5250-compatible terminal protocol, host-side terminal client, management/diagnostics, and install/upgrade image.
8. **Portable language toolchain** — integrate and adapt open-source RPG/COBOL compilers or interpreters where their licenses and feature coverage fit; add only the missing glue/runtime pieces. Keep a shared source portability profile, compiler diagnostics, and runtime libraries. Keep IBM-specific APIs behind compatibility adapters and list unsupported features at compile time.

Keep the kernel small: database, CL parser, RPG/ILE tooling, and terminal services should live in user space behind stable interfaces where feasible.

## Milestones

### M0 — Boot contract and repeatable run (base for current prototype)

- Record exact QEMU version/options and firmware assumptions.
- Load the kernel through the supported pSeries firmware path; parse the device tree and establish a stack/BSS safely.
- Bring up a serial console using the discovered device, then print a version/build banner and stop cleanly.
- Add a documented one-command QEMU launch target and a debug recipe for GDB.
- **Done when:** clean boot prints the banner in headless QEMU TCG without relying on guessed MMIO addresses.

### M1 — Minimal kernel services

- Establish exception vectors, timer interrupts, memory map and page allocator.
- Add a basic physical allocator, virtual-memory mapping, kernel heap, and panic diagnostics.
- Enumerate virtio devices; implement block I/O and a simple test disk format.
- **Done when:** kernel can allocate memory, handle timer ticks, and read/write a known block range in a disposable disk image.

**Current implementation note (2026-12-03):** QEMU/SLOF does not pass the FDT in the initial argument registers, so the kernel performs a bounded high-memory scan and validates the complete header and structure block. The parser reads the pSeries root cell widths and `/memory` node `reg` range. A runtime ELF relocation delta is calculated at entry and applied to the stack, BSS, initial-register snapshot, and TOC. The early memory services include a page free list and a small page-backed, 16-byte-aligned heap (allocations are limited to one page and are not individually freed yet). The timer prototype writes a relative branch at the Book3S decrementer vector (`0x900`), configures a periodic DEC interrupt, and counts three ticks; it currently assumes the QEMU pSeries exception prefix is zero and reserves SPRG0-SPRG2 for its handler. The vSCSI path discovers `IBM,v-scsi` from FDT, maps CRQ/IU/data pages through the advertised TCE window, registers the CRQ, and logs in with SRP. Its synchronous one-block transfer helper implements READ(10) and WRITE(10). The smoke check verifies seeded LBA 1, writes and reads back LBA 2, and the host check confirms the raw image contains the guest-written pattern. It retries an initial SCSI CHECK CONDITION. `make check-boot`, `make check-sequential-jobs`, and `make check-storage` require guest and host-side storage checks. M1 still needs virtual-memory management and durable Open400i storage semantics. Since 2026-12-06 the kernel installs handlers for every reachable vector at boot (0x200, 0x300, 0x380, 0x400, 0x480, 0x600, 0x700, 0x800, 0x900, 0xC00, 0xD00, 0xF20, 0xF40, 0xF60): a program's fault ends that program, and a kernel-state fault reports and stops the system (`make check-exceptions`, with a test-hooks kernel). Multi-block transfers exist since 2026-12-06: one command moves up to 8 blocks (one DMA page) for object values and program images, while headers, commits and selectors stay ordered single-block writes (`make check-object-store-model`, `make check-backup-restore`). Queued I/O exists since 2026-12-06: a transfer of up to 32 blocks sends up to four commands (separate IU slots and data pages) before polling, and responses are matched by tag in whatever order they arrive (`DSPSYSSTS` "Disk queue", `make check-large-file`); completion is still polled, not interrupt-driven, and the caller waits for the whole transfer.

**M2 progress:** `docs/mi-abi-v1.md` defines an original versioned syscall register contract. The host can seed up to four named static ELF64 PPC64 programs in an `O4CAT001` catalog at LBA 8; the kernel lists them in a terminal menu and loads the selected payload from vSCSI into a bounded staging area. The loader rejects malformed headers, unsupported flags, out-of-range or overlapping segments, and non-executable entry points. The kernel reads the FDT-advertised HPT size and installs pSeries `H_ENTER` mappings. Kernel and vector pages are protected in segment zero; ELF pages and the stack occupy segment one with ELF-derived permissions. A checksummed kernel-owned object persists the `STUDENT` (1000) and `GUEST` (2000) profile IDs, salted password verifiers, and shared group membership. A user selects a profile and must verify its password before running jobs; `GETUID` reports the kernel-assigned ID. This is a local learning login, not suitable for real accounts. `make check-boot` verifies one job; `make check-sequential-jobs` runs five direct jobs in one QEMU boot and checks the four-entry history ring, log retrieval by ID, and eviction of the oldest entry. The prototype still has a fixed process layout and runs one process at a time; user fault recovery, guard pages, demand paging, concurrency, and general address-space creation remain ahead. Profile administration is described under M3. Fault recovery is validated since 2026-12-06: `make check-user-fault` crashes a program eight ways (including a stack overflow, which faults because nothing is mapped below the 4 KiB stack page) and checks that only that job ends.

**M3 object-store progress:** `kernel/object_store.c` mounts a checksummed guest object log and exposes object operations through the Open400i syscall ABI. Names are case-insensitive `NAME` or `LIBRARY/NAME` values; the prototype allows 128 live objects (32 until 2026-12-06) and values of up to 16384 bytes (4096 until 2026-12-06). Version 4 records preserve owner IDs, group IDs, and public/group read flags; versions 1–3 remain readable. The selected profile owns new objects; other IDs cannot replace, delete, or change authority, and can read/list objects only through public or matching group access. A persistent kernel-owned profile table stores salted password verifiers and group assignments; authenticated users can change their own passwords with `CHGPWD`. Two log banks rotate through checksummed generation selectors; compaction keeps the old bank selected until all live values are committed in the new bank. Host and QEMU checks cover interrupted writes, selector fallback, compaction, profile persistence, password verification/change, and owner/group/public access. Profile table format 3 (2026-12-05) adds a security-administrator class, disabled and password-expired flags, a consecutive failed sign-on counter, and a persistent next-user-ID counter so deleted IDs are never reused; formats 1 and 2 migrate on load and gain a `SECADM` bootstrap administrator. Administrators can create, disable/enable, reset, and delete profiles; reset and initial passwords expire at first sign-on; three bad passwords disable a non-administrator profile; the last enabled administrator cannot be removed; and failed writes roll the in-memory table back. Object lifecycle (2026-12-05): `DLTOBJ`, `DLTLIB` (empty libraries only), and `CHGOBJOWN` for owners and administrators; `DLTUSRPRF` refuses while user objects remain unless told to delete (`DLTOBJ`) or transfer (`CHGOWN`) them, always discards the profile's job queue/logs, and removes the profile entry last so a rerun completes an interrupted delete. Ownership changes are single atomic records (`object_store_reassign`). The same work fixed a defect where an authority change that triggered compaction rewrote the object with another object's bytes. `SYSTEM/` is kernel-only in the object store itself: calls with a user ID get -13 and listings omit it, and the kernel writes per-profile bookkeeping with `object_store_put_owned` so it stays attributed to the profile (verified by `make check-system-namespace` with an MI probe program). `WRKOBJ` shows owners, and `WRKOBJ *ALL` gives administrators a full view including orphans. M3 remains in progress (password length, digit and expiry rules are configurable since 2026-12-06): a fuller audit trail (a 64-entry security audit log exists since 2026-12-06), configurable recovery beyond the boot-time `open400.recover=secadm` argument (2026-12-06), authorization lists (private per-user authorities exist since 2026-12-06, without `*EXCLUDE`; lists followed the same day), and stronger block-write ordering guarantees remain outstanding. Record files have date fields (`L`, `YYYY-MM-DD`), time fields (`T`, `HH:MM:SS`) and scripts `%DAYS`/`%ADDDAYS` since 2026-12-06 (`make check-dates`). Display files and full-screen forms (`SNDRCVF`, `SNDF`; ANSI on the serial console; `make check-screens`) exist since 2026-12-06 as a first M6 step, with display attributes (`HI`, `RI`, `UL`), a paged record list (`SFL`, F7/F8) and block-mode input (`MODE(*BLOCK)`) added the same day (`make check-screens-block`). Values of up to 64 KiB are stored as an object plus hidden parts written as one atomic record group since 2026-12-06 (selector format 4; record files and save entries use it; `make check-large-file`). Block-write ordering is checked at every crash point of a compacting workload since 2026-12-06 (`make check-object-store-model`; it found that crash leftovers past the tail needed an end marker, now written). Command failures carry message IDs since 2026-12-06 (`OPN0002` not found and so on; `MONMSG MSGID(...)`, `RCVMSG MSGID(&v)`, `DSPMSGD`; `make check-message-id`). In-guest save files exist since 2026-12-06 (`SAVLIB`, `RSTLIB`, `DSPSAVF`; one library into one 16 KiB object, or up to 8 parts since later the same day; `make check-save-restore`). Storage-error recovery exists since 2026-12-06: a failed disk operation fails that call only, and the next call remounts the store from disk (`make check-storage-error` injects a write error with QEMU's blkdebug driver).

### M2 — User mode and first program ABI

- Define a versioned MI syscall ABI and executable format; add user/kernel transition and process isolation.
- Implement program loading, basic syscalls, exit status, and a minimal init process.
- Ship a host-side cross-build toolchain/container instructions, keeping target ABI and host tools distinct.
- **Done when:** a separately built user program prints through a syscall and exits with a reported status.

### M2a — Portable RPG and COBOL learning path

- Define versioned language profiles, initially selecting exact RPG and COBOL dialect/feature baselines. Publish examples that compile on Open400i and identify the IBM i compiler/version assumptions for compiling the same source there.
- **COBOL starting point:** evaluate GnuCOBOL first. It is an open-source compiler that translates COBOL through C, and documents an IBM dialect mode. Treat that mode as a syntax aid, not proof of ILE COBOL equivalence. Prototype native host-side learning first; then decide whether to cross-compile and port/adapt the runtime for the guest, or provide an Open400i job service that invokes the compiler/runtime in a contained environment.
- **RPG starting point:** evaluate JaRIKo, an open-source Kotlin/JVM RPG interpreter, for the ILE RPG subset it currently supports. Run it as a host-side tool/service initially; later package the JVM and interpreter in the guest only if resource cost and licensing work. Consider RPG II-only compilers such as rpglang only for a distinct legacy-RPG track, not as an ILE RPG substitute.
- Preserve a clean build split: Open400i uses the selected open-source implementation; IBM i users build the same portable source separately with IBM's licensed compiler. Do not emit IBM program objects or depend on IBM compiler internals.
- Before adoption, pin versions and audit each project's license, transitive dependencies, runtime license, target platforms, and contribution/redistribution terms. Preserve required notices and provide source offers/source as required by the chosen licenses.
- Implement useful subsets incrementally: arithmetic, control flow, records/data structures, subprogram calls, file I/O, and diagnostics. Avoid IBM compiler internals, proprietary object formats, licensed binaries, and undocumented interfaces.
- Provide a compatibility profile header/copybook and thin adapters for selected documented IBM i APIs. Feature-detect at build time and report unsupported dependencies clearly rather than silently pretending compatibility.
- Build a cross-platform conformance suite of shared source examples and expected inputs/outputs. Run it on Open400i and, when available, on a licensed IBM i test system; record the IBM i release/compiler options used.
- **Done when:** a starter set of RPG and COBOL examples builds independently on Open400i and IBM i and produces matching results, with any platform-specific source isolated in documented adapters.

### M2b — Portable SQL and data access

- Select a documented SQL subset supported by Open400i and intended IBM i Db2 levels; exercise embedded SQL from both language profiles.
- Implement common host-variable, cursor, transaction, and error behavior. Where dialect semantics differ, document the difference and provide portability tests.
- Add portable record/file data access only after specifying a mapping that can be represented on both platforms; keep IBM i native file and system APIs out of the mandatory portable subset initially.
- **Done when:** the shared RPG/COBOL SQL samples build on both systems and pass the same CRUD/transaction tests against each database.

### M3 — Object model and durable single-level storage

- Specify object types, names/library namespaces, references, authority checks, and persistence semantics before implementing them.
- Implement object create/open/read/write/list/delete, transaction journal, checkpoints, and crash recovery on virtio block storage.
- Expose object references through the MI; avoid treating raw host paths as the permanent system namespace.
- **Persistence and compaction slices verified:** objects survive reboot, incomplete tails are ignored, and two-bank compaction preserves the old bank if selector commit fails. The full M3 milestone still requires authority, broader object types, and stronger block-device ordering tests.

### M4 — Jobs, users, and command environment

- Add user profiles, groups/authorities, job queues, job lifecycle, messages, and job logs.
- Build a small CL-like interpreter with a documented initial command set (for example, create library/object, submit job, display job, and copy data).
- Provide a local console login and scripted batch mode.
- **Done when:** an authenticated user can create objects, submit a command job, and inspect its output/log after restart.

***DEC multiply and divide (2026-12-05):** `a * b` and `a / b` in `*DEC` values, with overflow caught by the LEN check and division by zero reported (`make check-script-numbers`).

**Completion notices no longer lost (2026-12-05):** when a message queue is full of unread messages, a new job-completion notice replaces the oldest unread `*SYSTEM` notice instead of being dropped; messages from people are never displaced.

**RTVJOBA (2026-12-05):** scripts can read their own profile name and job number (`make check-script-numbers`).

**%SCAN (2026-12-05):** find text in a variable's value from a script (`make check-script-numbers`).

**%LEN and %TRIM (2026-12-05):** two more built-in functions in script steps and values (`make check-script-numbers`).

**MONMSG EXEC (2026-12-05):** object commands in scripts now report failure to the runner, so `MONMSG` can monitor them as well as `CALL`, and `MONMSG EXEC(step)` runs a step when it monitored a failure (`make check-script-call`).

**Data queues (2026-12-06):** `CRTDTAQ`, `SNDDTAQ`, `DSPDTAQ`, `CLRDTAQ`, the script step `RCVDTAQ`, and MI syscalls 10/11 for programs (FIFO, one object per queue, no waiting); the queue logic is `kernel/data_queue.c` (`make check-data-queue`, `make check-data-queue-model`). Keyed queues followed the same day (`KEYLEN`, `RCVDTAQ ... KEY() ORDER()`, keyed MI receive). Not yet: waiting receives, LIFO, sender data.

**Program parameters (2026-12-06):** `CALL program PARM(...)` (console and scripts) and MI call 18 (`apps/mi/show_parms.c`, `make check-call-parm`). By value only; no numeric types. Results come back through MI call 19 and `RTNVAL(&var)` (scripts) or `Program result:` (console).

**Record-file fields (2026-12-06):** `CRTPF ... FIELDS(name:An|Sn|L ...) KEYFLD(name)`, `DSPFFD`, `ADDRCD`/`CHGRCD ... VALUES(...)`, number checks, and `RTVRCD ... FIELD(name)` (`make check-record-file`, `make check-record-file-model`). MI programs got field access the same day (call 20 and `include/open400i_record.h`). Date (`L`) and time (`T`) fields came later the same day; not yet: packed decimal.

**Key-order reads in scripts (2026-12-06):** `RTVRCD ... KEYGT(k)` reads the next higher key, so a script can walk a keyed file in order (`make check-record-file`).

**Record syscalls (2026-12-06):** record-file logic moved to `kernel/record_file.c`; MI calls 12-17 read by RRN, read by key, read in key order, add, update and delete (`apps/mi/record_io.c`, `make check-record-file`, `make check-record-file-model`). Not yet: record locks, files larger than one object, or field definitions.

**ELF page fix (2026-12-06):** a data segment sharing the text segment's last page was mapped read-only, so writes to initialised data faulted; `apps/mi/user.ld` now page-aligns `.data` and the loader refuses segments that share a page (load error 9).

**DSPUSRPRF (2026-12-06):** one profile in detail, including the password date and days left; own profile for anyone, any profile for administrators (`make check-password-expiry`).

**Password expiry (2026-12-06):** `CHGPWDRULE EXPDAYS(n)`; each password keeps the UTC date it was set (format 4 entry offset 72, formerly zero), and an older one must be replaced at sign-on (`make check-password-expiry`, which moves the guest clock with `-rtc base=`).

**Configurable password rules (2026-12-06):** `CHGPWDRULE [MINLEN(4-32)] [DIGIT(*YES|*NO)]` (administrators, audited, kept in `SYSTEM/SETTINGS`) and `DSPPWDRULE`; enforced in `profile_store` for every way a password is set (`make check-password-rules`, `make check-profile-store-model`). Not yet: other character classes.

**Keyed record files (2026-12-06):** `CRTPF ... KEYLEN(k)` makes the first k characters a unique key; `DSPPFM` lists in key order and `RTVRCD ... KEY(v)` reads by key (`make check-record-file`). No index yet: lookups scan the file.

**User-stack syscall fix (2026-12-06):** syscalls now translate pointers into the user stack page; before, a stack buffer passed to `OBJECT_GET`, `OBJECT_LIST` or `WRITE` was accessed at the wrong physical address (`make check-object-storage` now catches it). An MI program reads a record file (`make check-record-file`).

**Object backup and restore (2026-12-06):** `tools/object_backup.py` saves every live object of a disk image to JSON and restores it into the same or a fresh disk, profiles included (`make check-backup-restore`). Together with record files this covers a small version of the M5 "restore from a backup image" goal; an in-guest save command is not done.

**Record files (2026-12-06), first M5 step:** `CRTPF` creates a fixed-length record file in one object; `ADDRCD`, `CHGRCD`, `DLTRCD`, `DSPPFM`, `CLRPFM` maintain it by relative record number, and scripts read it with `RTVRCD` (`make check-record-file`). Not yet: fields, keys, files larger than 4 KiB, SQL, or backup/restore. (Fields, keys and backup came later the same day; objects, and so files, grew to 16 KiB.)

**Object authority commands (2026-12-06):** `GRTOBJAUT`, `RVKOBJAUT` and `DSPOBJAUT` expose public read, group read, and a new group-change authority (members may replace an object's value but not delete it or change its authority) at the console and in scripts (`make check-object-authority`, `make check-object-store-model`). Private authorities for named profiles (`*USE`/`*CHANGE`, `SYSTEM/PRVAUT`, audited) followed the same day, then authorization lists (`CRTAUTL`, `ADDAUTLE`, `RMVAUTLE`, `DSPAUTL`, `DLTAUTL`, `GRTOBJAUT ... AUTL(list)`; `SYSTEM/AUTL`, audited). Not yet: `*EXCLUDE`, `*PUBLIC` on a list, adopted authority.

**Administrator recovery (2026-12-06):** booting with `-append open400.recover=secadm` re-enables `SECADM` with no password (re-creating it if deleted), keeps its password history, and audits the recovery (`make check-admin-recovery`).

**Password history (2026-12-06):** profile table format 4 keeps the last 3 replaced passwords (salt and verifier) per profile; owners cannot reuse them, and version 3 tables upgrade at boot (`make check-password-rules`, `make check-profile-store-model`).

**Security audit log (2026-12-06):** `SYSTEM/AUDIT` keeps the last 64 sign-on and security-administration events with time, actor and subject; administrators read it with `DSPAUDLOG` (`make check-audit-log`). Not IBM i's QAUDJRN: no audit levels, no object auditing, and the oldest entries are dropped.

**16 script variables (2026-12-06):** scripts may declare 16 variables instead of 8, and the 128-object limit moves into the user ABI header so MI programs can list every object (`make check-script-vars`, `make check-system-namespace`).

**DSPSYSSTS and 128 objects (2026-12-06):** a system-status command (up time, clock, memory, profiles, object and log usage, time limit), and the object table grows from 32 to 128 live objects with no format change (`make check-clock`, `make check-object-store-model`).

**RETURN (2026-12-06):** ends a script early; a called script returns to its caller with its PARM values (`make check-script-call`).

**CALL SCRIPT PARM (2026-12-06):** up to 4 values as `&P1`..`&P4`, with `&name` arguments copied back (`make check-script-call`).

**CALL SCRIPT (2026-12-06):** a script can run another script inside the same job, one level deep, with separate variables; a failing called script can be monitored (`make check-script-call`).

**DLYJOB in scripts (2026-12-06):** `DLYJOB DLY(seconds)` waits 1-60 seconds (`make check-clock`).

**Saved system settings (2026-12-06):** `CHGTIMLMT` is written to a kernel-owned `SYSTEM/SETTINGS` record and loaded at boot (`make check-time-limit`).

**Per-job time limit (2026-12-06):** `SBMJOB ... TIMLMT(seconds)` for programs and scripts, capped at the system limit unless a security administrator submits it (`make check-time-limit`).

**Job finish times (2026-12-06):** job logs and the job status index (now v2) record when each job finished or was ended; `WRKJOBH` and `DSPJOB` show it (`make check-clock`, `make check-jobidx-upgrade`).

**Wall clock (2026-12-06):** the date and time in UTC from the firmware's RTAS clock, shown at boot and by `DSPTIME`, and read by scripts with `RTVTIME` (`make check-clock`).

**Configurable time limit (2026-12-05):** `DSPTIMLMT`, and `CHGTIMLMT seconds` (1–3600) for security administrators (saved across boots since 2026-12-06 in `SYSTEM/SETTINGS`). Limits longer than one decrementer period (about 4.2 s) are counted in chunks, and the timer handler resumes the program between them (`make check-time-limit`).

**User-program time limit (2026-12-05):** the decrementer stops a program that runs more than 2 seconds; the console and later jobs carry on (`make check-time-limit`).

**SBMJOB from scripts (2026-12-05):** a script can queue follow-up script or program jobs, which run at later `RUNJOB`s (`make check-script-call`).

**Condition expressions (2026-12-05):** `COND` now has parentheses and `*AND`-before-`*OR` precedence, so the two can be mixed (`make check-script-numbers`).

***LGL variables (2026-12-05):** logical script variables, conditions with a lone logical term, and `*NOT` (`make check-script-numbers`).

**Job elapsed time (2026-12-05):** the kernel reads `timebase-frequency` from the device tree (boot prints `Timebase: 512000000 Hz` under QEMU) and every job reports `Elapsed: N ms`; for script jobs the line is in the captured log, so `DSPJOB` shows it. No record format changed.

**Timer interrupt fixed (2026-12-05):** the decrementer handler in `boot/entry.S` used `addi 0, 0, 1`, which on PowerPC loads the constant 1 (an RA of 0 means zero, not r0), so the tick counter never passed 1. It now increments with `nor`/`neg` and no longer clobbers CR; boot prints `Timer interrupt OK` again and `check-boot` requires it.

**DOUNTIL and DOFOR (2026-12-05):** the remaining loop forms, with `LEAVE`/`ITERATE` working in all three (`make check-script-blocks`).

**SELECT (2026-12-05):** `SELECT`/`WHEN`/`OTHERWISE`/`ENDSELECT` on the same block stack; the first true `WHEN` runs (`make check-script-blocks`).

**DOWHILE loops (2026-12-05):** `DOWHILE COND(c) ... ENDDO` with `LEAVE` and `ITERATE`, on a block stack of up to 8 entries (`make check-script-blocks`).

**%SST (2026-12-05):** `%SST(&name start length)` in any script step or value, including inside `*CAT` and `IF` conditions; out-of-range parts stop the job with status 4 (`make check-script-numbers`).

**RUNJOB *ALL and a boot fix (2026-12-05):** `RUNJOB *ALL` runs every ready job in order (bounded by the count when it starts). Testing it exposed that `boot/entry.S` cleared BSS with an uninitialised `r0`, so many globals did not start at zero; that is fixed, and it revealed that the decrementer smoke test had never really run: the timer interrupt is delivered at most once under QEMU/TCG, so boot now reports "Timer interrupt not observed" after a bounded wait (open issue).

**Text joining (2026-12-05):** `*CAT`, `*BCAT`, `*TCAT` in `*CHAR` `DCL`/`CHGVAR` values, with literal quoted operands (`make check-script-numbers`).

**Multi-line objects (2026-12-05):** `ADDLINE library/name text` appends a line to an object (console and scripts), so scripts up to the 1024-byte limit can be entered from the one-line console (`make check-script-numbers`).

**Script language reference (2026-12-05):** [docs/script-language.md](script-language.md) documents the command-script language and lists its known differences from IBM i CL; its example runs in `make check-script-numbers`.

**Script numbers and compound conditions (2026-12-05):** `TYPE(*DEC)` integer variables (1-9 digits) with `a + b` / `a - b` in `CHGVAR`; `IF` gains `*GT *LT *GE *LE` (numeric when both operands are integers) and `*AND`/`*OR` chains of one kind (`make check-script-numbers`). Not yet: `*CAT`, multiplication/division, parenthesised conditions.

**Script blocks (2026-12-05):** `IF ... THEN(DO)` / `ENDDO` and `ELSE CMD(step|DO)`, with nested IF/ELSE inside blocks; ELSE without an IF and DO without ENDDO stop the job with status 4 (`make check-script-blocks`). Not yet: `*AND`/`*OR`, numeric comparisons, `SELECT`/`WHEN`, `DOWHILE`.

**Job status index (2026-12-05):** `SYSTEM/JOBIDX<id>` keeps the final state of each profile's last 32 jobs, so `DSPJOB id` answers after the four-log history has moved on and `WRKJOBH` lists them as earlier jobs (`make check-sequential-jobs`).

**Script control flow (2026-12-05):** step labels, `GOTO [CMDLBL(]label[)]`, and `IF COND(a *EQ|*NE b) THEN(command)` with text comparison; a 256-step limit (exit status 5) guards loops; console command lines grow to 191 characters (`make check-script-control`). Not yet: `ELSE`, `DO` groups, numeric comparisons, `*AND`/`*OR`.

**Script variables (2026-12-05):** command scripts accept `DCL VAR(&name) [TYPE(*CHAR)] [LEN(n)] [VALUE(text)]` and `CHGVAR VAR(&name) VALUE(text)`; `&name` is substituted in later steps, and variable errors end the job with status 4 (`make check-script-vars`). Not yet: numeric/logical types, expressions, `IF`/`GOTO`, or compiled CL programs; source written this way is not claimed to be portable to IBM i CL.

**Ended jobs in history (2026-12-05):** `ENDJOB` first writes an `ENDED` entry (job log flag 8, no exit status) into the four-entry history, then removes the job from the queue; `WRKJOBH` and `DSPJOB id` show it (`make check-job-control`). Jobs older than the last four completions or ends are still reported as not found.

**Monitored CALL steps (2026-12-05):** in a command script, `MONMSG` right after a `CALL` turns that CALL's failure into a logged, non-fatal event (`N monitored failure(s).` in the job log); elsewhere it is a no-op (`make check-script-call`). `EXEC` actions and monitoring of object commands followed later, and message IDs (`MONMSG MSGID(...)`) on 2026-12-06.

**Job completion messages (2026-12-05):** a finished `SBMJOB` job (program or script) leaves a `*SYSTEM` message with its job ID, name and exit status in the submitter's queue, after its log is saved (`check-job-queue`, `check-message-queue`). A full queue is reported on the console and does not affect the job.

**Password rules (2026-12-05):** passwords may not equal the profile name (case-insensitive) and owner changes must differ from the current password; enforced in `profile_store` so every path (first sign-on, expired-password replacement, `CHGPWD`, `CRTUSRPRF`, `RESETPWD`) shares them (`make check-password-rules`, model test). Not yet: password history, character-class rules, or expiry intervals.

**Messages (2026-12-05):** per-profile message queues (`SYSTEM/MSGQ<id>`, 8 entries, checksummed) with `SNDMSG TOUSR(profile|*ALL) text`, `DSPMSG`, `CLRMSGQ`, and a new-message notice at sign-on; scripts can send messages (`make check-message-queue`). Inquiry messages followed on 2026-12-06: the script step `SNDUSRMSG ... MSGRPY(&var)` waits for the operator's reply at the console, with `VALUES` and `DFT` (`make check-inquiry`). A system reply list (`ADDRPYLE`, `RMVRPYLE`, `WRKRPYLE`, `CHGJOB INQMSGRPY(*SYSRPYL|*DFT|*RQD)`, `SNDUSRMSG MSGID()`) and fixed severities per failure class (`DSPMSGD`, `RCVMSG SEV()`) followed later that day (`make check-reply-list`). Not yet: replies from another session, message text behind the IDs, or break messages.

**Sign-on and upgrade testing (2026-12-05):** the sign-on prompt accepts a typed profile name (case-insensitive) as well as its menu number. `make check-format-migration` builds the kernel from pinned commit `1be8cc9`, writes a disk with it, and verifies the current kernel's upgrades of the profile table, job queue, and legacy job log.

**M4 command jobs (2026-12-05):** `SBMJOB SCRIPT library/name` queues an object holding `;`-separated console commands; `RUNJOB` runs it as the submitting profile with a fixed list of non-interactive commands plus `SNDMSG`, echoes each command, and stores the captured console output in the job log (log flag 4 marks scripts). With this, the M4 "done when" path works end to end: an authenticated user creates objects, submits a command job, and inspects its output after restart (`make check-command-script`). `CALL program` runs catalog ELFs as steps of the script job and stops the script (status 3) when a step fails (`make check-script-call`). Not yet: CL variables, control flow, or `MONMSG`-style error handling.

**M4 progress:** The authenticated console has an initial, kernel-resident CL-like loop with `HELP`, `CRTLIB name`, `WRKLIB`, `CRTOBJ library/name text`, `DSPOBJ library/name`, `WRKOBJ`, `WRKJOBQ`, `WRKJOBH`, `DSPJOB [job-id]`, `SBMJOB <catalog-name|number>`, `RUNJOB`, `HLDJOB`, `RLSJOB`, `ENDJOB`, `SNDMSG`, `DSPMSG`, `CLRMSGQ`, `CHGPWD`, `DLTOBJ`, `DLTLIB`, `CHGOBJOWN`, `WRKUSRPRF`, `CRTUSRPRF`, `CHGUSRPRF`, `DLTUSRPRF`, and `SIGNOFF`. `CRTLIB` registers an owner-controlled namespace with a private marker object; `CRTOBJ` from the console requires that library to exist and belong to the signed-on profile, and `DSPOBJ` reads values through normal object authority checks. This is not a distinct IBM i library object type, and MI calls may still use arbitrary namespaced values. `CHGPWD` asks for the current password and confirms the replacement. `WRKOBJ` filters entries through the active profile's owner/group/public read rights. `SBMJOB` persists up to four pending jobs per profile; `WRKJOBQ` lists them and `RUNJOB` executes the oldest job that is not held, synchronously. `HLDJOB`, `RLSJOB`, and `ENDJOB` hold, release, or remove a pending job; `WRKJOBQ` shows READY/HELD and `DSPJOB <id>` reports a pending job's status (queue record format 3 adds per-entry flags; formats 1-2 migrate; verified by `make check-job-control` and a manual boot of a queue written by the previous committed kernel). A crash before queue removal can cause a job to execute again, so completion is at least once. Job IDs share a persistent per-profile sequence across queued and direct program runs. The kernel captures up to 2 KiB of guest output and retains the four most recently completed job logs in completion order; `WRKJOBH` lists them and `DSPJOB <job-id>` selects one after reboot. The queue record is checksummed, and version 2 adds the persistent log-ring cursor while loading version 1 records for migration. QEMU checks cover command operations, four-entry history wrap and retrieval by ID, pending jobs across reboot and queue limits, password replacement, and existing storage behavior. Since 2026-12-06 `RUNJOB *ALL MAXACT(1-4)` runs ready script jobs concurrently: each active job has its own kernel stack (context switch in `kernel/syscall.S`) and its own copy of the interpreter state and job log; scheduling is cooperative, one step per turn, and `DLYJOB` and `RCVDTAQ ... WAIT()` give way (`make check-concurrent-jobs`). Program jobs, preemptive scheduling and subsystems remain future work, as does the full library/object model. M4 remains in progress.

### M5 — Database and networking

**Timestamps (2026-12-06):** record fields of type `Z` (`YYYY-MM-DD-HH.MM.SS`, checked on writes, `*CURRENT`) and the script functions `%SECS` and `%ADDSECS` (`make check-timestamps`). Script `*DEC` variables take `LEN(digits places)` (up to 15 digits) with exact decimal arithmetic cut to the places, in `kernel/decimal.c` (`make check-decimal-model`, `make check-decimal`). Record fields with decimal places and packed BCD storage are still missing: record fields stay text.

- Choose a first database scope: object-backed record files and transactions, then a SQL subset and client protocol. **Done (2026-12-06), first part:** `SQL` runs CREATE TABLE / DROP TABLE / INSERT / SELECT (WHERE, ORDER BY, FETCH FIRST, COUNT/SUM/MIN/MAX/AVG) / UPDATE / DELETE and BEGIN / COMMIT / ROLLBACK over record files (`kernel/sql.c`); `make check-sql` does the "done when" below from a client on the remote console, restoring the table from a `SAVLIB` save file. Still missing: decimal places, NULL, joins and grouping, multi-table transactions with a journal, and a real client protocol.
- **Done (2026-12-06), first part:** a polled driver for the pSeries virtual LAN (`spapr-vlan`, chosen over virtio-net because `-M pseries` provides it by default) and a minimal IPv4 stack in `kernel/net.c`: ARP, ICMP echo, UDP echo (port 7), and one TCP connection on port 23 that mirrors the console (`NETSTAT`, `PING`; `make check-network`, `make check-remote-console`). Still missing: configuration, DHCP/DNS, more than one connection, a client protocol for the database, and any encryption.
- Define backup/restore and export formats before claiming persistence compatibility.
- **Done when:** a client can create/query a small database and restore it from a backup image.

### M6 — 5250 workflow and language support

- Implement a 5250 data-stream server and terminal session handling, tested with an existing emulator.
- Integrate the RPG/COBOL toolchain and portable subset into the job workflow; expose source compilation, job submission, output queues/logs, and debugging support.
- Add 5250 display-file behavior in layers, starting with a portable screen API and later implementing an explicitly scoped subset of IBM i display-file conventions.
- **Done when:** a terminal session can sign on, run commands, and interact with a basic application screen.

**M6 progress, RPG (2026-12-07):** RPG compiles and runs inside Open400i with a compiler of our own. rpgc ([languages/rpg](../languages/rpg/README.md), original C) reads free-form RPG and writes C; `CRTBNDRPG PGM(name) SRCSTMF(file)` runs rpgc and then occ inside Open400i, linking the RPG run-time library. Covered: CHAR/VARCHAR/PACKED/ZONED/INT/IND variables, constants, arrays, data structures (QUALIFIED, LIKEDS), procedures with return values and VALUE/CONST/reference parameters, subroutines, program parameters, IF/DOW/DOU/FOR/SELECT, MONITOR, 24 built-in functions, and READ/CHAIN/SETLL/WRITE/UPDATE/DELETE on keyed and unkeyed record files whose fields rpgc reads while compiling. Numbers are scaled 64-bit integers (18 digits) with 128-bit products and quotients. `make check-rpg-model` (host) and `make check-rpg` (QEMU) pass. The record describe call now reports the slot count, so a program reading by RRN can step over deleted records. Later the same day: console input for programs (INPUT system call 27; occ's `stdin`, so COBOL `ACCEPT` and RPG `DSPLY` with a response work, both covered by the checks), and %EDITC, %CHECK, %CHECKR, %SCANRPL, %MAX, %MIN, %SIZE in RPG. Then data structures became byte areas: subfields with POS, OVERLAY and LEN, zoned, packed and binary numbers in their byte forms, the whole structure usable as a character value (examples/layout.rpgle, in both checks). Not yet: the RPG cycle, fixed form, %EDITW, a date type, display files, calls to other programs.

**M6 progress, COBOL (2026-12-07):** COBOL compiles and runs inside Open400i. GnuCOBOL 3.2 (unchanged) and GMP 6.3.0 are compiled by occ ([languages/cobol](../languages/cobol/README.md); `make cobol` fetches, checks and builds them). `CRTBNDCBL PGM(name) SRCSTMF(file)` runs cobc inside Open400i to turn the COBOL into C, then occ to compile it with libcob; `make check-cobol` covers decimal arithmetic, tables, a sequential file, STRING, INSPECT and intrinsic functions. For this occ gained object files, libraries and unused-code removal, a POSIX-like layer in its C library, and setjmp/longjmp; the kernel takes programs and stream files of up to 32 MiB on a 256 MiB disk and has a CLOCK system call. Still missing for COBOL: indexed files, dynamic CALL (console input came later the same day). Later: COPY books, program parameters (`ACCEPT ... FROM ARGUMENT-VALUE`) and `CALL` of other Open400i programs (RPG, COBOL or C) with values handed back, through a small marked change in libcob's `call.c` and an Open400i bridge; all in `make check-cobol`. Next, by the user's decision: data access in the AS/400 manner (keyed physical and logical files shared with SQL, native COBOL and RPG file I/O on them, embedded SQL for both languages). Milestone 1 of that is done: keys on any fields (ascending or descending, unique or not), logical files (`CRTLF`, `DSPDBR`, SQL `CREATE INDEX`/`DROP INDEX`) that keep unique keys unique on every write and protect their physical file from deletion, and a system call that reads by key order (first, last, equal, greater, less, next, previous, with partial keys); `make check-logical-file-model` and `make check-logical-files`. Milestone 2 is done too: COBOL `INDEXED`, `RELATIVE` and `SEQUENTIAL` files are those record files, through a file handler that build_cobol.py hooks into libcob (`READ` by key, `READ NEXT`/`PREVIOUS`, `START` including partial keys, `WRITE`, `REWRITE`, `DELETE`, a logical file for another key, the usual file status codes); `make check-cobol-files`. Milestone 3 is done as well: RPG `READ`, `READP`, `READE`, `READPE`, `CHAIN`, `SETLL`, `SETGT`, `WRITE`, `UPDATE` and `DELETE` work in key order on physical and logical files with keys of several fields, with partial keys and `%EQUAL`, and by record number on files without a key (examples/orders.rpgle in `make check-rpg-model` and `make check-rpg`). Milestone 4 completes it: embedded SQL for COBOL and RPG ([languages/sql](../languages/sql/README.md)). `CRTSQLCBL` and `CRTSQLRPG` run a precompiler of our own (sqlpre) that turns `EXEC SQL` into calls of an SQL run-time, then cobc or rpgc, then occ; programs use host variables, `SELECT INTO`, forward cursors, `SQLCODE`/`SQLSTATE`, and transactions that end with the program; a new SQL system call runs the statements in the kernel; `make check-sql-programs`. To make the compilers easy to try, `make run-languages` boots a disk that holds them, the examples and a short guide (`try.txt`); `make check-languages-disk`. Main menu option 10, Programs and Languages, gathers the compile commands, CALL, Work with Stream Files and `HELP LANGUAGES` (`make check-5250-programs`). `WRKFILE` and Work with Database Files list physical and logical files with their records and keys, with options for records, fields, logical files and delete. `HELP name` shows the help of one command. On Work with Stream Files, option 7 compiles a source with the command its extension calls for (the SQL variant when it holds `EXEC SQL`) and option 9 calls a compiled program (`make check-5250-compile`). `WRKDTAQ` and Work with Data Queues list data queues with their entries, to display, clear or delete. On a menu's command line, a command name and F4 open a form for its parameters (CRTPF, CRTLF, CRTDTAQ, CALL, SQL, the compilers and more). F1 explains the menu or list on screen, or shows the help of the command or option typed, and F9 brings back earlier commands. Programs can show display files too: MI call 32 shows one with values the program passes and hands back what the operator typed and the key pressed (`make check-program-screen`), RPG uses it with `DCL-F ... WORKSTN` and `EXFMT` (`make check-rpg-screen`) and COBOL with `CALL "O4SCREEN"` (`make check-cobol-screen`). This state is version 0.8.0. Debugging, a first step: RPG `DUMP` lists a program's variables, and an unhandled RPG error shows them too (`make check-rpg`). Spooled output: `OUTPUT(*PRINT)` on a display command, or on `CALL` for a program's own output, writes a spooled file; `WRKSPLF`, `DSPSPLF`, `CPYSPLF`, `DLTSPLF` and Work with Spooled Files handle them and `PRTSPLF`, a printer writer (`STRPRTWTR`, `ENDPRTWTR`) and option 6 print them on a printer that QEMU writes to a file (`build/printer.txt` with `make run`).

**M6 progress, languages (2026-12-06):** the in-system C compiler came first, since the RPG compiler will translate RPG to C and GnuCOBOL also compiles through C. occ ([languages/c](../languages/c/README.md)) is original code: a C11 compiler that writes 64-bit PowerPC ELF programs directly, with its own C library (stdio on stream files, a growing heap, printf with floating point, math). It runs inside Open400i: `CRTBNDC PGM(name) SRCSTMF(file.c)` compiles a stream file into `NAME.PGM`, and `CALL NAME` runs it. occ compiles itself inside Open400i in about 6 seconds, byte-for-byte the same as the host build (`make check-occ`). For this the kernel gained stream files (byte files of up to 4 MiB in a new disk area, so the disk is now 64 MiB, with WRKSTMF, DSPSTMF, EDTSTMF and DLTSTMF), programs of up to 62 MiB with a 1 MiB stack, a MEMORY system call, and floating point in user mode. Next: GnuCOBOL built for and run inside Open400i, then an RPG compiler of our own (free-form RPG to C, then occ).

**M6 progress (2026-12-06):** 5250 sessions on TCP port 5250 (`kernel/tn5250.c`): Telnet 5250 negotiation, a 24 x 80 screen model of the console output sent as Write To Display records in EBCDIC, Read MDT Fields for input, non-display password fields, and display files (`SNDRCVF`) as one 5250 screen with all their input fields, F3/F12 and F7/F8 paging. Tested with an own Python 5250 client (`make check-5250`) and with the existing `tn5250` emulator (`make check-5250-emulator`). A full-screen sign-on display and numbered menus with sub-menus, a command line, F3 and F12 followed later the same day (`MENU` shows them on any console). This meets the "Done when" line for the 5250 part; the RPG/COBOL part of M6 is planned last, after M7. Later the same day: a sign-on display and numbered menus, then work-with screens (libraries, objects, job queue, job history, user profiles) with option fields, paging and refresh, and message screens (work with messages, display, send) with the 5250 message-waiting indicator. On 2026-12-07 the main menu gained option 8, About Open400i (the `ABOUT` command: what the system is, and its author), and option 9, Support this project and donate (`SUPPORT`, link in `OPEN400I_DONATE_URL`), both covered by `make check-5250`. Then: Open400i's code is under the MIT License (LICENSE, THIRD_PARTY_NOTICES.md for GnuCOBOL and GMP, both in the release archive); the 5250 sign-on display got a colored OPEN400i block logo and a license line, the 5250 screen model understands colors (SGR 31-37, 41-47 become 5250 color attributes), and `make pictures-5250` draws the sign-on display and the main menu as PNG files. Finding the missing colors showed that the kernel ran in 32-bit mode (MSR[SF] clear from SLOF); boot/entry.S now sets 64-bit mode first. Also: QR codes (`QRCODE text`, and the donation link on the Support screen) from an encoder of our own, checked by decoding them (`make check-qr`). RPG later the same day: `%EDITW`, a `DATE` type with date arithmetic and formats, and calls from one program to another (`DCL-PR ... EXTPGM`; new system calls CALL_PROGRAM and SET_PARAMETER, programs nest up to 4 deep), all in `make check-rpg-model` and `make check-rpg`. The README was then cut down to an introduction, install, getting started and uninstall; the user documentation moves to the website's Documentation section, and the build and check details to `docs/developer-guide.md`.

### M7 — Hardening and release

- Document architecture, MI/ABI, object formats, supported QEMU settings, and known incompatibilities.
- Add reproducible image creation, backup/restore, upgrade/recovery procedures, and a versioned release process.
- Review authorization boundaries, disk corruption handling, and malformed-input paths before describing it as safe for real data.

**M7 progress (2026-12-06):** documented in [architecture overview](architecture/overview.md), [QEMU settings](qemu-settings.md), [differences from IBM i](differences-from-ibm-i.md), [release process](release.md) and [security review](security-review.md) (the MI ABI and object formats were already documented). Version 0.6.0: `make release` builds a reproducible archive with the kernel, a seeded disk, a run script and the documents, and `make check-reproducible` compares two builds from differently named directories byte for byte. Backup/restore and upgrade notes are in the release page. The review fixed the shared-session hand-over (a new connection now locks the console until the password is typed) and slowed administrator password guessing; open items are host fuzzing of the parsers and the plain-text network services. Open400i is still not safe for real data.

## Immediate next steps

1. **Done:** the host model injects torn payload and commit sectors and verifies that the preceding committed object survives; it also checks selector checksum fallback, empty values, maximum value size, malformed/missing names, bounded list capacity, and the 32-live-object limit.
2. **Done (2026-12-05):** profile administration and recovery for local learning use (`WRKUSRPRF`, `CRTUSRPRF`, `CHGUSRPRF`, `DLTUSRPRF`), expired passwords, sign-on lockout, and non-reused user IDs; verified by `make check-profile-admin` and `make check-profile-store-model`. Follow-up done the same day: object delete/transfer commands and safe `DLTUSRPRF` (`make check-object-lifecycle`).
3. Start M4 with a small CL-like command loop for library/object operations, sequential submit, job status, and job output logs.
4. Keep the host RPG/COBOL compiler pilot parked while the OS services progress; return to it later for actual compiler runs and IBM i source-portability validation.

## Main risks and decisions

- **Scope:** “Replica” can mean familiar workflows, source compatibility, API compatibility, or binary compatibility. This plan targets familiar learning workflows and a growing source-portable RPG/COBOL subset. Full IBM i binary/MI compatibility is out of scope.
- **Language compatibility:** RPG and COBOL dialects, compiler options, ILE binding, built-in functions, record I/O, data types/precision, CCSID behavior, and runtime APIs differ. Promise portability only for tested combinations and maintain a published matrix by language feature, IBM i release, and Open400i release.
- **Open-source component fit:** GnuCOBOL is a useful COBOL base but does not itself recreate IBM i services; JaRIKo is an interpreter, not a full IBM ILE runtime. Validate their actual feature matrices and licensing before making either mandatory. Build a narrow, standards-based adapter layer and keep alternative/fallback paths available.
- **Storage semantics:** true single-level storage affects addressing, persistence, recovery, and authority together. Specify object identity and crash consistency before optimizing.
- **PowerPC bring-up:** firmware handoff conventions, device tree, interrupt controller version, endianness, and QEMU device choices must be validated on the chosen pSeries configuration.
- **Compatibility surface:** SQL, CL, RPG, ILE, data queues, and 5250 are distinct projects. Track each interface and version separately rather than using a broad “compatible” claim.
- **Security and durability:** user authority and journal recovery need designs early; retrofitting them after object persistence will be costly.
- **Legal and clean-room practice:** implement from public language standards and documented interfaces, with original code and documentation. Do not copy IBM compiler/runtime code, manuals, licensed program objects, internal source, or proprietary file formats; do not redistribute IBM software. Keep branding clear that this is an independent project and avoid implying IBM sponsorship. These are project guardrails, not a legal opinion; obtain qualified review before distribution or making compatibility/trademark claims.

## References

- [QEMU pSeries machine documentation](https://www.qemu.org/docs/master/system/ppc/pseries.html)
- [IBM i Machine Interface introduction](https://www.ibm.com/docs/en/i/7.6.0?topic=interface-machine-introduction)
- [IBM i ILE RPG programming](https://www.ibm.com/docs/en/i/7.5.0?topic=introduction-rpg-programming-in-ile)
- [IBM i ILE COBOL Programmer's Guide](https://www.ibm.com/docs/en/i/7.6.0?topic=cobol-ile-programmers-guide)
- [IBM i SQL concepts and supported precompilers](https://www.ibm.com/docs/en/i/7.4.0?topic=language-sql-concepts)
- [GnuCOBOL compiler and dialect documentation](https://gnucobol.sourceforge.io/doc/gnucobol.html)
- [JaRIKo RPG interpreter](https://github.com/smeup/jariko)
- [rpglang RPG II compiler](https://github.com/jenkstom/rpglang)
- [IBM Redbooks: IBM i architecture overview](https://www.redbooks.ibm.com/redbooks/pdfs/sg247103.pdf)
