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

**Current implementation note (2026-11-30):** QEMU/SLOF does not pass the FDT in the initial argument registers, but the kernel's bounded high-memory scan finds the tree at runtime. The first FDT range parse produced an invalid range, so the kernel now rejects that range and uses the matching `QEMU_RAM_MIB` build/run value as a temporary allocator bound. The startup stack has also been moved to the end of BSS; this fixes a real overlap where the stack top shared an address with the first C globals and corrupted parser state. The local QEMU boot check reaches the banner, reports FDT discovery and the fallback, then allocates and verifies two pages. This is not yet a general RAM map or complete M1 memory manager. The next boot tasks are to fix FDT cell/range parsing, derive the loaded kernel bounds from the firmware handoff, and stop relying on a RAM-size build-time guess.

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
- **Done when:** objects survive reboot and recovery restores a consistent state after an interrupted write.

### M4 — Jobs, users, and command environment

- Add user profiles, groups/authorities, job queues, job lifecycle, messages, and job logs.
- Build a small CL-like interpreter with a documented initial command set (for example, create library/object, submit job, display job, and copy data).
- Provide a local console login and scripted batch mode.
- **Done when:** an authenticated user can create objects, submit a command job, and inspect its output/log after restart.

### M5 — Database and networking

- Choose a first database scope: object-backed record files and transactions, then a SQL subset and client protocol.
- Add virtio-net and a minimal network stack or a well-defined user-space networking service.
- Define backup/restore and export formats before claiming persistence compatibility.
- **Done when:** a client can create/query a small database and restore it from a backup image.

### M6 — 5250 workflow and language support

- Implement a 5250 data-stream server and terminal session handling, tested with an existing emulator.
- Integrate the RPG/COBOL toolchain and portable subset into the job workflow; expose source compilation, job submission, output queues/logs, and debugging support.
- Add 5250 display-file behavior in layers, starting with a portable screen API and later implementing an explicitly scoped subset of IBM i display-file conventions.
- **Done when:** a terminal session can sign on, run commands, and interact with a basic application screen.

### M7 — Hardening and release

- Document architecture, MI/ABI, object formats, supported QEMU settings, and known incompatibilities.
- Add reproducible image creation, backup/restore, upgrade/recovery procedures, and a versioned release process.
- Review authorization boundaries, disk corruption handling, and malformed-input paths before describing it as safe for real data.

## Immediate next steps

1. Preserve the existing working-tree changes to `Makefile` and `include/open400i.h`; use them as the current prototype baseline.
2. Verify compiler/linker output and boot behavior against the selected QEMU pSeries firmware. Replace the provisional MMIO console constant and linker assumptions with device-tree-derived information.
3. Add a minimal serial console and QEMU run/debug documentation; keep the first image disposable.
4. Write a portability charter: supported RPG/COBOL dialects, baseline compiler levels, source encoding/CCSID assumptions, portable runtime calls, SQL subset, and explicit exclusions.
5. Build a tiny cross-platform example suite first (calculation, record processing, subprogram call, SQL CRUD). Use IBM i as a validation target when available, not as a build dependency for local learners.
6. Write a short MI/object-model design note before adding larger kernel subsystems. Decide whether the first persistent-object prototype is kernel-resident or a user-space service.
7. Establish a small acceptance check for each milestone (boot output, user program, persistence/recovery, command job, terminal session, and cross-platform language conformance) so regressions are visible.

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
