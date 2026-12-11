# Known differences from IBM i

Open400i is an independent learning system inspired by IBM i. It is not
IBM i, is not compatible with it, and contains no IBM code or material.
Some command and concept names are borrowed so the ideas are easy to
recognise. The behaviour behind those names is Open400i's own. Nothing here
has been checked against a real IBM i system.

This page collects the known differences in one place. The README section
or document named in each row has the details. The list is not complete:
assume that anything not described in Open400i's documentation is missing.

## The system as a whole

| Area | IBM i | Open400i |
|---|---|---|
| Hardware | IBM Power servers, with Licensed Internal Code below the operating system | A QEMU pseries guest only ([QEMU settings](qemu-settings.md)) |
| Machine interface | MI with a technology-independent program model, single-level storage, tagged pointers | Its own small syscall ABI for ELF programs ([MI ABI v1](mi-abi-v1.md)). No single-level storage and no tagged pointers. Programs are ordinary PPC64 ELF code that runs in problem state. |
| Objects | Typed objects in libraries, in single-level storage | Named byte values (`LIB/NAME`) in a checksummed log in the first 12 MiB of one 256 MiB disk: at most 128 objects of at most 128 KiB ([object storage](object-storage-v1.md), [storage formats](storage-formats.md)) |
| Jobs | Subsystems, job queues, priorities, preemptive multitasking, interactive and batch jobs | One console session. Batch jobs queue with `SBMJOB` and run with `RUNJOB`. `RUNJOB *ALL MAXACT(n)` takes turns between scripts one step at a time; programs run one at a time (README, "Command-script jobs") |
| Commands | CL commands with prompting, keywords and positional parameters | Open400i's own commands that share some names. They do not accept IBM i parameters or behave like IBM i commands. |
| Control language | Compiled CL programs | Interpreted command scripts with a CL-like syntax ([script language](script-language.md), "Differences from IBM i CL") |
| Messages | Message files, message queues, CPF message IDs with text and data | `OPNnnnn` IDs, one class of failure per ID, without texts in a file. Small message files of your own (`CRTMSGF`, `ADDMSGD`: ID, severity, 80-character text with `&1`..`&9` filled from words; no second-level text or typed data). A small job message queue and inquiry replies (README, "Messages") |
| Languages | ILE RPG, ILE COBOL, ILE C, CL and others | C (occ, an own C11 compiler, `CRTBNDC`), COBOL (GnuCOBOL built with occ, `CRTBNDCBL`) and a free-form RPG subset (an own compiler, `CRTBNDRPG`), all compiled and run in the guest. One program per compile, with no modules, service programs or binding directories, no RPG cycle or fixed form. COBOL and RPG read and write record files natively, in key order, and hold embedded SQL (`CRTSQLCBL`, `CRTSQLRPG`: a precompiler, no `WHENEVER`, read-only forward cursors) ([languages/c](../languages/c/README.md), [COBOL](../languages/cobol/README.md), [RPG](../languages/rpg/README.md), [language compatibility](language-compatibility.md)) |
| Integrated file system | Hierarchical IFS with stream files, directories and authorities | Stream files only: up to 120 byte files of up to 32 MiB with `/` in their names but no directories, owner-only access, in one disk area |

## Security

| Area | IBM i | Open400i |
|---|---|---|
| User profiles | Many attributes, special authorities, group profiles, system values | Up to 8 profiles: user or security administrator, one group, disabled and password-expired flags, password history of 3 (README, "Profile administration") |
| Object authority | `*PUBLIC`, private authorities including `*EXCLUDE`, `*AUTLMGT`, adopted authority | Owner, group and public read flags; private authorities and authorization lists that only add access. No `*EXCLUDE`, no `*PUBLIC *CHANGE` and no adopted authority (README, "Object authority") |
| Auditing | `QAUDJRN` journal, audit levels set by system values | A 64-entry checksummed ring, `SYSTEM/AUDIT`, with fixed events (README, "Security audit log") |
| Network security | TLS, exit programs, many network attributes | None. The remote console, 5250 sessions and the SQL service are plain text, so keep them on 127.0.0.1 ([security review](security-review.md)) |

## Database and files

| Area | IBM i | Open400i |
|---|---|---|
| Physical files | DDS or SQL definitions, members, logical files, journaling, commitment control | Fields defined on `CRTPF`, text and zoned numbers of up to 9 digits (with decimal places since 2026-12-10), dates and times. A key of up to 8 fields, ascending or descending; unique unless `UNIQUE(*NO)` (IBM i's default is the other way round). At most 128 KiB per file (64 KiB before 2026-12-10). Record locks (2026-12-10) only for script jobs (`RTVRCD ... LOCK(*YES)`); programs never lock what they read, and a lock wait is at most 60 seconds. No members, DDS, journals or commitment control |
| Logical files | DDS logical files: other keys, select/omit, joins, several record formats, maintained access paths | `CRTLF` and SQL `CREATE INDEX`: another key (up to 8 fields) over one physical file, unique or not, at most 8 per file. All of the physical file's fields; no select/omit, joins or renamed fields. Key order is worked out on each read, not kept as a stored index |
| SQL | Db2 for i | A one-line subset: `CREATE`/`DROP TABLE`, `INSERT`, `SELECT` with `WHERE`/`ORDER BY`/aggregates, `UPDATE`, `DELETE`, and a one-table transaction. No NULL, joins, `GROUP BY`, views or client protocol; cursors only in embedded SQL (README, "SQL"; [languages/sql](../languages/sql/README.md)) |
| Data queues | Keyed and LIFO queues, sender information, waits | FIFO and keyed queues. A receive never waits and the key is part of the entry (README, "Data queues") |
| Save and restore | `SAVLIB`/`RSTLIB` to save files, tape and optical | `SAVLIB`/`RSTLIB`/`DSPSAVF` to save-file objects (up to 8 libraries and about 128 KiB per save file), plus a host backup tool. No `SAVOBJ`, `*ALLUSR` or saving changed objects only. Private authorities and authorization lists are not saved (README, "Backing up and restoring objects") |
| Dates and times | Many formats, time zones, microseconds | `YYYY-MM-DD`, `HH:MM:SS` and `YYYY-MM-DD-HH.MM.SS`, always UTC, whole seconds |

## Screens and networking

| Area | IBM i | Open400i |
|---|---|---|
| Display files | DDS display files with record formats, indicators, subfiles with options, colours | Own screen objects (`TEXT`, `IN`, `OUT`, `SFL`) with HI/RI/UL attributes and a read-only paged list (README, "Screens (display files)"). Scripts show them with SNDRCVF, programs with MI call 32 (values passed as NAME=value text, no record formats or indicators), RPG with `DCL-F ... WORKSTN` and `EXFMT` (one screen per file, `*IN03`/`*IN12` for F3/F12), COBOL with `CALL "O4SCREEN"` naming each field (no SCREEN SECTION). A list can take one option per Enter (`SFL ... SELECT opt key`): the first option typed counts, and there are no input-capable subfile fields or subfile records read one by one |
| 5250 | Device descriptions, sign-on display, 24 x 80 and 27 x 132, the full 5250 data stream | A Telnet 5250 server for one 24 x 80 session that shares the console. It sends Write To Display and Read MDT Fields only, with alphanumeric input fields, Enter, F1, F3, F4, F5, F6, F7, F8, F9, F11, F12 and Page Up/Down, in CCSID 37. A sign-on display, menus and work-with screens built into the kernel (no menu or panel-group objects). F4 prompting covers a fixed set of commands with a simple form, and F1 help shows a menu's or list's options or a command's HELP text, not field-level help (README, "5250 sessions") |
| Spooled files and printing | Printer files, output queues, writers, spooled file attributes and pages | `OUTPUT(*PRINT)` on display commands, HELP, SQL and CALL (the program's console output) writes the output as text to a spooled file kept as a stream file of its owner; `WRKSPLF`, `DSPSPLF`, `CPYSPLF` and `DLTSPLF` handle them. `PRTSPLF` and one writer (`STRPRTWTR`, `ENDPRTWTR`) print plain text to a single printer, a QEMU virtual terminal that writes to a file. No output queues, printer device descriptions, holding or pages, and programs have no printer files: they print through `CALL ... OUTPUT(*PRINT)` |
| TCP/IP | Configurable lines, interfaces, routes, servers, IPv6 | A fixed address 10.0.2.15; one console connection (remote console or 5250) and up to 3 SQL service connections (port 4400, a line protocol of its own, not a database client protocol such as DRDA). ICMP echo, UDP echo, the two console services and the SQL service only (README, "Networking and the remote console") |

## Recovery and operations

| Area | IBM i | Open400i |
|---|---|---|
| Crash recovery | Journals, main-storage dumps, machine-check handling | The object log keeps its last committed state across crashes. A failing program ends only its own job. No dumps and no error log |
| Recovery of the security officer | Dedicated service tools | The `open400.recover=secadm` boot argument (README, "Recovering a lost administrator password") |
| Releases and fixes | Licensed releases, PTFs | A versioned source archive with a seeded disk image ([release process](release.md)). There are no fixes for an installed system: you boot a new kernel on the same disk |
