# occ, the Open400i C compiler

occ is Open400i's own C compiler. It is original code, written for this
project. It reads C source files and writes a 64-bit PowerPC (big-endian)
ELF program for Open400i directly, with no separate assembler or linker. It
runs in two places:

- **Inside Open400i**, as the catalog program `OCC` behind the `CRTBNDC`
  command. The headers and the C library are built into it, so it needs only
  the program's own source files (stream files).
- **On the development machine**, as `build/occ-host`, to build the copy
  that runs inside Open400i and the test programs.

occ compiles itself. Inside Open400i it rebuilds itself from its own eight
source files in about 6 seconds under QEMU, and the result is byte-for-byte
the same as the copy built on the host. `make check-occ` checks this.

Why not an existing small compiler: TinyCC has no 64-bit PowerPC code
generator, and the larger compilers are far too big to bring up inside a
young operating system. A compiler of our own also keeps the project's rule
of original code only.

## Using it inside Open400i

```text
Open400i> EDTSTMF hello.c                (or seed the file with the host tools)
Open400i> CRTBNDC PGM(HELLO) SRCSTMF(hello.c)
Compiling hello.c into program HELLO (stream file HELLO.PGM).
...
Open400i> CALL HELLO PARM(Bestia)
Hello, Bestia, from a program compiled inside Open400i!
```

- `CRTBNDC PGM(name) SRCSTMF(file)` compiles one source file, or a list
  file. The program name has 1 to 10 of A-Z, 0-9 and `_`. The result is the
  stream file `NAME.PGM`, owned by you. Compiler messages appear on the
  console as `file:line: error: ...`.
- A source name ending in `.lst` is a list: the words of that file are
  sources and options. For example, occ itself is built from:

  ```text
  -DOCC_BASE="<builtin>"
  lex.c pp.c type.c parse.c gen.c main.c link.c builtin.c
  ```

- `CALL NAME [PARM(...)]` runs `NAME.PGM` when `NAME` is not a catalog
  program. Up to 4 parameters reach `main` as `argv[1]` to `argv[4]`.
- You can also call the compiler directly:
  `CALL OCC PARM(-o OUT.PGM a.c b.c)`.
- A compile may take up to 300 seconds (CRTBNDC raises the time limit for
  it); a hello-world program takes about 1 second.

## Objects and libraries

```text
occ -c a.c b.c                 a.o and b.o (one object per source)
occ -a -o libx.a a.o b.o       a library of objects
occ -o PROG.PGM main.c libx.a  link: sources, objects and libraries
occ -t ...                     also print each library member the linker takes
```

The linker takes a library member only when it defines a name the program
still needs, then keeps only the functions and variables that `_start` can
reach. Every program used to carry the whole C library (hello was 125 KiB);
now hello is 45 KiB. Objects and libraries are occ's own formats (`OCCOBJ01`,
`OCCLIB01`; see `link.c`), not ELF. GnuCOBOL's runtime and GMP are built this
way ([languages/cobol](../cobol/README.md)).

Memory: everything occ allocates while compiling one file (tokens, syntax
trees, types) is freed once that file's object is made, so a link of a large
program fits in the about 61 MiB an Open400i program may use.

## The language

C11 without the optional parts (no threads, atomics, complex numbers or
variable-length arrays):

- All the integer types, `float` and `double`, pointers, arrays, structs,
  unions, enums, bit-fields (packed from the most significant bit, as on
  big-endian PowerPC), typedefs and function pointers.
- Initializers with designators, compound literals, `static` and `extern`,
  string concatenation, `sizeof`, `_Alignof` and `_Static_assert`. `_Generic`
  is not supported yet.
- Variadic functions (`stdarg.h`), structs passed and returned by value.
- GNU extensions that real programs use: statement expressions, case
  ranges, `__typeof__`, `__builtin_offsetof`, `__builtin_expect`.
- A full preprocessor: object and function-like macros, `#` and `##`,
  `__VA_ARGS__` and `__VA_OPT__`, `#if` expressions, `#include` and
  `#pragma once`. Predefined: `__OPEN400I__`, `__occ__`, `__powerpc64__`,
  `__BIG_ENDIAN__`, `__LP64__` and `__CHAR_UNSIGNED__` (plain `char` is
  unsigned, as in the PowerPC ABI).
- Each file is its own translation unit; external names are linked by name.
- `__syscall(number, args...)` makes an Open400i system call
  (`<open400i.h>` names them).

## The C library

`lib/libc.c` is compiled with every program (`-nostdlib` leaves it out). The
headers in `include/` are written by `mkheaders.py`.

- `string.h`, `ctype.h`, `stdlib.h` (a first-fit heap that grows with the
  MEMORY system call, `qsort`, `bsearch`, `strtol`, `strtod`, `atexit`,
  an environment for `getenv`/`setenv` that starts empty), `stdio.h`
  (`printf` and `scanf` families with floating point, files, `getline`),
  `math.h` (`sqrt`, `pow`, `exp`, `log`, `sin`, `cos`, `atan`, `atan2` and
  more, about 15 significant digits), `setjmp.h` (`setjmp`/`longjmp`, written
  by the code generator), `time.h` (UTC from the CLOCK system call,
  `strftime`, `mktime`).
- **Files are stream files.** `fopen("hello.c", "r")` reads the whole file;
  writes are kept in memory and stored when the file is flushed or closed.
  A file holds at most 32 MiB. `/x` and `./x` name the stream file `x`.
  Objects are reached with the system calls in `<open400i.h>`.
- **POSIX-like parts** (`lib/posix.c`, headers from `posixheaders.py`) for
  programs written for POSIX systems, such as GMP and GnuCOBOL: `open`,
  `read`, `write`, `lseek`, `close`, `stat`, `access`, `unlink` on a file
  descriptor table over the same stream files; `unistd.h`, `fcntl.h`,
  `sys/stat.h`, `sys/time.h`, `signal.h` (only signals a program raises
  itself), `locale.h` (only "C"), `dlfcn.h` (dlopen always fails), `getopt`.
  There is one process: `fork`, `pipe`, `popen` and `system` fail.
- Console output goes through the WRITE system call; `stdin` reads lines
  typed on the console (the INPUT system call shows `Input> ` and waits
  for one line).

## How it works

| File | Part |
|---|---|
| `lex.c` | Tokenizer and helpers; the built-in file table |
| `pp.c` | Preprocessor |
| `parse.c` | Parser: C to a typed syntax tree |
| `type.c` | Types for the 64-bit PowerPC ELFv2-style ABI (LP64, big-endian) |
| `gen.c` | Code generator and ELF writer |
| `main.c` | Driver and options |
| `link.c` | Objects, libraries and the linker (unused code removed) |
| `lib/libc.c`, `lib/posix.c` | The C library |
| `mkheaders.py`, `mkbuiltin.py` | Write `include/` and `builtin.c` |

The code generator is a simple stack machine: each expression leaves its
value in `r3` (or `f1`), and temporaries go on the stack. Calls follow the
ELFv2 layout: arguments in `r3`-`r10` and `f1`-`f13`, a parameter save area
on every call, and a hidden first argument for a struct result. Programs are
linked at 0x10000000, the start of the Open400i user segment. The code is
not optimized; correctness came first.

## Building and checking

```bash
make build/occ-host          # the compiler for the development machine
make build/occ.elf           # the compiler for Open400i
make check-occ               # all of the checks below, in QEMU
```

`make check-occ` runs `tests/basic.c` (language checks) and `tests/float.c`
(floating point and math), compiles and runs `examples/hello.c` with
CRTBNDC, edits a file with EDTSTMF, and has occ compile itself inside
Open400i and compares the result with the host build.
