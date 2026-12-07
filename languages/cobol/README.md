# COBOL in Open400i (GnuCOBOL built with occ)

Open400i compiles and runs COBOL inside the system. The compiler is
[GnuCOBOL](https://gnucobol.sourceforge.io/) 3.2, unchanged, compiled for
Open400i by occ, Open400i's own C compiler ([languages/c](../c/README.md)).
GnuCOBOL translates COBOL to C; occ compiles that C together with GnuCOBOL's
runtime library (libcob) and the GMP arithmetic library that libcob uses.
All three steps run inside Open400i.

```text
Open400i> CRTBNDCBL PGM(HELLO) SRCSTMF(hello.cob)
Compiling hello.cob into program HELLO, step 1 of 2: cobc translates the COBOL into HELLO.c.
...
Step 2 of 2: occ compiles HELLO.c into HELLO.PGM.
...
Open400i> CALL HELLO
Hello from COBOL on Open400i
Total:       183.75
Divided by 7:        26.25
```

`CRTBNDCBL PGM(name) SRCSTMF(file)` runs two jobs. The first is cobc (the
stream file `COBC.PGM`) with `-x -C -oNAME.c file`. When cobc ends with
status 0, the second job starts by itself: occ with
`-o NAME.PGM NAME.c cobol/cobol.lst`, where the list file adds the include
path and the two libraries. If cobc fails, its messages are on the console
and `COBOL compile failed in cobc` ends the command. Each step may take up to
300 seconds; under QEMU, cobc takes about 0.4 s and occ about 5 s for a small
program. `CALL NAME` then runs `NAME.PGM`.

What works (checked by `make check-cobol`): the usual DATA and PROCEDURE
DIVISION statements, decimal arithmetic (display, packed `COMP-3`, binary),
edited pictures, tables with `OCCURS` and `REDEFINES`, `STRING`, `INSPECT`,
intrinsic functions, and `LINE SEQUENTIAL` files, which are stream files.

`ACCEPT` reads a line typed on the console after the `Input> ` prompt
(examples/ask.cob, covered by `make check-cobol`).

Not yet: indexed files (no ISAM handler is built), `CALL` of another COBOL
program at run time (Open400i has no dynamic loading; programs are linked
statically), the screen section, and COPY books (cobc looks in
`cobol/copy`, which is empty).

## Building it

GnuCOBOL and GMP are not in this repository. `make cobol` runs
`build_cobol.py`, which:

1. fetches `gnucobol-3.2.tar.xz` and `gmp-6.3.0.tar.xz` from ftp.gnu.org and
   checks their SHA-256 (`make cobol TARBALLS=dir` takes them from a folder
   instead);
2. configures and builds both with the `powerpc64-linux-gnu` cross compiler.
   That build only serves to run the configure checks, to generate GMP's
   tables and to record every compile command;
3. compiles each of those files again with occ, with a `config.h` edited for
   Open400i (`config_open400i.py`: no alloca, mmap, signals, processes,
   locales or computed goto; occ as the C compiler; `cobol/config` and
   `cobol/copy` as directories);
4. makes the occ libraries, links cobc (about 5.7 MB), and keeps only the
   219 GMP members that libcob can reach (found with `occ -t`).

It takes about a minute. `build/cobol/out/files.txt` lists the stream files
an Open400i disk needs, as `NAME=PATH` lines for
`tools/seed_qemu_disk.py --file`:

| Stream file | What it is |
|---|---|
| `COBC.PGM` | cobc, the GnuCOBOL compiler |
| `cobol/libcob.a`, `cobol/libgmp.a` | The runtime and its part of GMP, as occ libraries |
| `cobol/include/...` | `libcob.h`, `libcob/common.h` and friends, `gmp.h` |
| `cobol/config/default.conf` | cobc's default dialect configuration |
| `cobol/cobol.lst` | `-Icobol/include cobol/libcob.a cobol/libgmp.a` for occ |

```bash
make cobol            # build/cobol/out (needs the network the first time)
make check-cobol      # CRTBNDCBL and CALL of examples/hello.cob and orders.cob in QEMU
```

GnuCOBOL is free software under the GNU GPL (the compiler) and LGPL (libcob);
GMP is under the LGPL or GPL. Open400i uses them unchanged.
