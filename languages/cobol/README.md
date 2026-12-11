# COBOL in Open400i (GnuCOBOL built with occ)

Open400i compiles and runs COBOL inside the system. The compiler is
[GnuCOBOL](https://gnucobol.sourceforge.io/) 3.2 (with one small change to
libcob for `CALL`, see the end of this page), compiled for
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

COPY books: `COPY CUSTREC.` brings in the stream file `CUSTREC.cpy` from
the folder the source is in (examples/copyuse.cob). cobc also looks in
`cobol/copy`.

Program parameters: `CALL PARMS PARM(Ada 42)` gives the program two
parameters; `ACCEPT n FROM ARGUMENT-NUMBER` gets their count and each
`ACCEPT x FROM ARGUMENT-VALUE` the next one (examples/parms.cob).

Calling other programs: `CALL "ADDTAX" USING AMOUNT ZONE RATE` runs the
Open400i program `ADDTAX.PGM`, written in RPG, COBOL or C, as a nested call
(the same kernel call RPG uses; see the RPG README, "Calling programs").
Each parameter goes as text of up to 32 bytes: a numeric field as its
number, such as `100.00`, any other field as its bytes. When the called
program hands values back (an RPG program changes its parameters), they
are moved back into the COBOL fields, so `AMOUNT` and `RATE` change. A
COBOL program that is called gets its parameters through
`ARGUMENT-VALUE` but hands nothing back. `RETURN-CODE` is 0, or 65536 plus
the program's status when it ended with an error. A name with no
`NAME.PGM` raises the `ON EXCEPTION` branch, or stops the program when
there is none (examples/callcob.cob calls the RPG program ADDTAX and the
COBOL program PARMS). At most 4 parameters and 16 different program names
per program.

A source with errors: cobc lists them (`file:line: error: ...`) and
CRTBNDCBL ends with `COBOL compile failed in cobc`; no program is made
(tests/undefined_name.cob).

## Files on record files

`ORGANIZATION INDEXED` and `RELATIVE` files, and `SEQUENTIAL` files whose
name is a record file (`LIB/FILE`), are Open400i record files: the same
physical and logical files that `CRTPF`, `CRTLF`, `DSPPFM` and SQL use
(examples/custfile.cob, checked by `make check-cobol-files`). The file must
exist; `OPEN` does not create it.

```text
Open400i> CRTLIB SHOP
Open400i> CRTPF SHOP/CUST FIELDS(ID:A5 NAME:A12 BAL:S7) KEYFLD(ID)
Open400i> CRTLF SHOP/CUSTNAME PFILE(SHOP/CUST) KEYFLD(NAME)
Open400i> CRTBNDCBL PGM(CUSTFILE) SRCSTMF(custfile.cob)
Open400i> CALL CUSTFILE
```

```cobol
           SELECT CUST ASSIGN TO "SHOP/CUST"
               ORGANIZATION IS INDEXED
               ACCESS MODE IS DYNAMIC
               RECORD KEY IS CUST-ID
               FILE STATUS IS CUST-STATUS.
           SELECT BYNAME ASSIGN TO "SHOP/CUSTNAME"
               ORGANIZATION IS INDEXED
               ACCESS MODE IS DYNAMIC
               RECORD KEY IS BN-NAME
               FILE STATUS IS BN-STATUS.
```

- The COBOL record must be as long as the file's records, and for
  `INDEXED` the `RECORD KEY` must be the file's key: the key fields one
  after another, ascending, at the key item's place in the record. To
  read in another order, name a logical file with that key (above,
  `SHOP/CUSTNAME` by name); there is no `ALTERNATE RECORD KEY`.
- `INDEXED`: `READ` by key, `READ NEXT` and `READ PREVIOUS` in key order,
  `START` with `=`, `>`, `>=`, `<`, `<=`, `FIRST` and `LAST`, and with a
  shorter key (`START BYNAME KEY IS EQUAL TO BN-NAME(1:2)`) for the first
  record that starts with it. `WRITE`, `REWRITE` and `DELETE` check every
  unique key, the physical file's and those of its logical files.
- `RELATIVE`: the `RELATIVE KEY` is the record number (RRN). `WRITE` only
  adds at the end, so a random `WRITE` takes the next RRN and anything
  else is status 24.
- `SEQUENTIAL`: records in arrival (RRN) order. `OPEN OUTPUT` and `EXTEND`
  add to the file and do not clear it (`CLRPFM` does).
- File status: 00, 05 (an `OPTIONAL` file that does not exist), 10 end of
  file, 21 the key changed on `REWRITE`, 22 duplicate key, 23 no such
  record, 24 file full or RRN out of range, 35 no such file, 37 not
  authorized, 39 the program's record or key does not fit the file, 71 a
  field does not hold its type (letters in a number field)
  (tests/file_status.cob).
- Limits are the record files': records up to 128 bytes, 8 fields,
  128 KiB per file. Each operation is one system call; programs do not
  lock records (a record a script job holds with `RTVRCD ... LOCK(*YES)`
  cannot be rewritten or deleted).

Embedded SQL (`EXEC SQL ... END-EXEC`, compiled with `CRTSQLCBL`) is
described in [languages/sql](../sql/README.md).

## Finding mistakes

`CRTBNDCBL PGM(name) SRCSTMF(file) DEBUG(*YES)` compiles with cobc's
run-time checks (`-debug`): subscripts and reference modification out of
range, bad numeric data and the like stop the program with the source file
and line, the item, and the last statement run, instead of reading or
writing past the item. examples/dbgtest.cob reads past its table;
`make check-cobol-debug` checks the message.

## Screens

A program shows an Open400i display file (the screen objects that scripts
show with `SNDRCVF`; see the main README, "Screens (display files)") with

```cobol
CALL "O4SCREEN" USING BY CONTENT "DEMO/ORDSCR"
     BY CONTENT "ITEM" BY REFERENCE WS-ITEM
     BY CONTENT "QTY"  BY REFERENCE WS-QTY
     BY REFERENCE WS-KEY
```

After the display file come pairs: a field's name in the display file and
the item that holds its value. The values are shown, the operator edits the
input fields, and what was typed comes back into the items. A last item
without a name gets the key that ended the screen: 0 Enter, 3 F3, 12 F12.
`RETURN-CODE` is 0, or -2 (no such display file), -13 (not authorized) or
-22 (not valid). A list line `SFL row rows LIB/FILE SELECT OPT KEY` adds two
names to pass, OPT and KEY: the option typed next to a record and that
record's first field. examples/ordscr.cob is an order-entry screen, checked over
5250 by `make check-cobol-screen`. The SCREEN SECTION is not supported.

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
make check-cobol      # CRTBNDCBL and CALL of the examples in QEMU
make check-cobol-screen # ordscr.cob's order-entry screen over 5250
```

GnuCOBOL is free software under the GNU GPL (the compiler) and LGPL (libcob);
GMP is under the LGPL or GPL. Open400i uses GMP unchanged. `build_cobol.py`
makes three marked changes to GnuCOBOL. In `libcob/call.c`: when `CALL`
finds no COBOL module of that name, it asks `open400i_call.c`, which runs
`NAME.PGM` if that stream file exists. In `libcob/fileio.c`: the table of
file handlers sends `INDEXED` and `RELATIVE` files, and `SEQUENTIAL` files
named like a record file, to `open400i_fileio.c`. In `cobc/tree.c`: cobc
built for Open400i accepts `ORGANIZATION INDEXED` without an ISAM library.
`open400i_call.c` and `open400i_fileio.c` are part of Open400i (MIT
license) and are added to libcob.a.
