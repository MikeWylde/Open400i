# Third-party software and Open400i

Open400i's own code (the kernel, occ, rpgc and the RPG run-time library,
the tools, tests, examples and documents in this repository) is under the
MIT License in [LICENSE](LICENSE), copyright (c) 2026 Mihai-Nicolae
Popescu. This repository and the release archive (`make release`) contain
no third-party code. The source is at <https://github.com/MikeWylde/Open400i>.

Some builds fetch, compile or use third-party software. That software stays
under its own license, which this page lists. Whoever passes on a build
that contains it (for example a disk image with the COBOL compiler) must
follow that license as well as Open400i's.

## Compiled into Open400i disks by `make cobol`

`make cobol` (and `make check-cobol`) downloads these sources from
ftp.gnu.org, checks their SHA-256, and compiles them with occ into
`COBC.PGM`, `libcob.a` and `libgmp.a` for an Open400i disk. They are not
changed. The license texts come with the sources (`COPYING*` files under
`build/cobol/src/`), and `build_cobol.py` copies them to
`build/cobol/out/cobol/licenses/`.

| Software | Version | Part used | License |
|---|---|---|---|
| [GnuCOBOL](https://gnucobol.sourceforge.io/) | 3.2 | the compiler `cobc` (COBC.PGM) | GNU GPL, version 3 or later |
| GnuCOBOL | 3.2 | the run-time library `libcob` | GNU LGPL, version 3 or later |
| [GNU MP (GMP)](https://gmplib.org/) | 6.3.0 | the arithmetic library `libgmp` | GNU LGPL, version 3 or later, or GNU GPL, version 2 or later |

A disk image that holds these programs may be shared only together with
their license texts and with their source code, or a written offer of it
(the GPL's terms). The original sources are
`https://ftp.gnu.org/gnu/gnucobol/gnucobol-3.2.tar.xz` and
`https://ftp.gnu.org/gnu/gmp/gmp-6.3.0.tar.xz`; Open400i's build scripts
that turn them into Open400i programs are in `languages/cobol/`. GMP is
used unchanged. GnuCOBOL is changed in three places, each a marked block
that `build_cobol.py` adds: `libcob/call.c`, so that `CALL` of a name with
no COBOL module asks `languages/cobol/open400i_call.c` to run the Open400i
program of that name; `libcob/fileio.c`, whose table of file handlers sends
indexed, relative and record-file sequential files to
`languages/cobol/open400i_fileio.c`; and `cobc/tree.c`, so that cobc
accepts indexed files without an ISAM library. The three `open400i_*.c`
files (`open400i_sql.c` runs embedded SQL, with `languages/sql/o4sql.h`)
are Open400i code (MIT license) added to libcob.a. A COBOL
program compiled inside Open400i links libcob and libgmp, so the LGPL
applies to the copies of those libraries that it contains.

## Used to build, run or test, not included

| Software | Use | License |
|---|---|---|
| QEMU (with the SLOF firmware of the pseries machine) | runs Open400i | GNU GPL, version 2 (QEMU); BSD (SLOF) |
| GNU binutils and GCC for powerpc64 | build the kernel and the host tools | GNU GPL, version 3 or later |
| Python 3 | build and check scripts | Python Software Foundation License |
| Pillow | optional, `make pictures-5250` | MIT-CMU (HPND) |
| tn5250 | optional, `make check-5250-emulator` | GNU LGPL |

These programs are installed on the developer's machine and are not part
of Open400i or its release archive.

## Names

IBM, IBM i, AS/400 and 5250 belong to their owners. Open400i is an
independent learning system: it is not IBM i, contains no IBM code, and
claims no compatibility.
