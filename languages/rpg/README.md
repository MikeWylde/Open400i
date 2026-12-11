# Open400i RPG

Open400i has its own RPG compiler, `rpgc`, written in C for this project. It
reads free-form RPG and writes C; occ compiles that C inside Open400i and
links it with the RPG run-time library. Both steps run in the guest:

```
Open400i> CRTBNDRPG PGM(INVOICE) SRCSTMF(invoice.rpgle)
Compiling invoice.rpgle into program INVOICE, step 1 of 2: rpgc translates the RPG into INVOICE.c.
...
Step 2 of 2: occ compiles INVOICE.c into INVOICE.PGM.
Open400i> CALL INVOICE
```

The language is a subset of free-form RPG chosen for teaching, written
in the usual free-form syntax so that a program can stay close to what other
RPG compilers accept. No compatibility is claimed: the differences we know of
are listed under "Not there (yet)" and "Numbers". The compiler, the run-time
library, the messages and the examples are original work.

| File | Part |
|---|---|
| `rpgc.c` | The compiler: tokens, a syntax tree, then C (one file, about 3,000 lines) |
| `rpgrt.c`, `rpgrt.h` | Run-time library: decimal arithmetic, character values, built-in functions, MONITOR, record files, program parameters |
| `rpghost.h` | Record files as text files, for rpgc and rpgrt.c built on a development machine |
| `build_rpg.py` | Compiles both with occ for an Open400i disk (`make rpg`) |
| `check_model.py` | Host check: the examples with gcc (`make check-rpg-model`) |
| `examples/` | `hello`, `invoice`, `stock` (record file), `orders` (keys of several fields, a logical file, READE/READPE/SETGT, record numbers), `greet` (parameters), `features` (smaller features), `ask` (console input; its answers are in `ask.input`), `layout` (data structure overlays), `report` (edit words), `dates` (the DATE type), `calltax` (calls `addtax`, which calls `taxlog`), each with the output it must print |
| `tests/` | Sources that must be refused with a given message, and one that must stop with a run-time error |

## Building and checking

```bash
make rpg              # build/rpg/out: RPGC.PGM, rpg/librpg.a, rpg/include/rpgrt.h, rpg/rpg.lst
make check-rpg-model  # host: rpgc + gcc, outputs compared (no QEMU)
make check-rpg        # QEMU: CRTBNDRPG and CALL of every example inside Open400i
make check-rpg-screen # QEMU: ordscr.rpgle's order-entry screen over 5250
```

`make check-rpg` seeds a disk with occ, rpgc and the library, creates the
record files DEMO/STOCK, SHOP/ORDERS and SHOP/NOTES with CRTPF and the
logical file SHOP/BYAMT with CRTLF, compiles the examples with CRTBNDRPG,
runs them (CALLTAX calling ADDTAX and TAXLOG), shows the file with DSPPFM and checks that a source
with a type error ends in rpgc's message.

## The language

A source is free-form: statements end with `;`, `//` starts a comment, case
does not matter outside quotes, and an optional `**FREE` line comes first.

**Declarations**

- `DCL-S name type [INZ(value)] [DIM(n)];` with the types `CHAR(n)`,
  `VARCHAR(n)`, `PACKED(digits:decimals)`, `ZONED(digits:decimals)`,
  `BINDEC(...)`, `INT(3|5|10|20)`, `UNS(...)`, `IND`, `LIKE(name)` and
  `LIKEDS(ds)`, and `DATE` (see Dates below). `TIME` and `TIMESTAMP` are
  character values of 8 and 19 characters here.
- `DCL-C name value;` (or `CONST(value)`).
- `DCL-DS name [QUALIFIED] [DIM(n)]; subfields; END-DS;` and
  `DCL-DS name LIKEDS(other);`. Without QUALIFIED the subfields are plain
  names too. A data structure is one area of bytes: each subfield sits
  after the one before unless `POS(n)` places it at byte n or
  `OVERLAY(other[:n])` puts it inside another subfield (at byte n of it).
  `LEN(n)` on the `DCL-DS` line makes the area n bytes long. Numbers keep
  their usual byte forms there: `ZONED` one digit per byte with the sign in
  the last one (`p`-`y` for 0-9 when negative), `PACKED` two digits per
  byte and a sign half-byte (`F` or `D`), `INT`/`UNS` big-endian binary
  of 1, 2, 4 or 8 bytes. The whole structure can be used as a character
  value and assigned from one. `VARCHAR` subfields are not allowed, and a
  number or indicator subfield cannot be a `FOR` counter or a reference
  parameter.
- `DCL-F name EXTFILE('LIB/FILE') [KEYED] [USAGE(...)];` names an Open400i
  record file made with `CRTPF ... FIELDS()`, or a logical file made with
  `CRTLF` (its physical file's fields, its own key). rpgc reads the file's field
  list while compiling (the RECORD_DESCRIBE system call) and declares one
  variable per field: `An` fields become `CHAR(n)`, `Sn` fields `ZONED(n:0)`
  (`ZONED(n:p)` for a field with decimal places, `Sn.p`; examples/prices.rpgle),
  `L`, `T` and `Z` fields `CHAR(10)`, `CHAR(8)` and `CHAR(19)`.
- `DCL-F name WORKSTN EXTFILE('LIB/NAME');` names a display file, the
  screen objects that scripts show with `SNDRCVF` (see the main README,
  "Screens (display files)"). rpgc reads it while compiling and declares one
  variable per `IN` or `OUT` field: `An` becomes `CHAR(n)`, `Sn` a whole
  number of n digits. `EXFMT name;` shows the screen with the variables'
  values, waits for the operator and puts what was typed back into them;
  `*IN03` or `*IN12` is on when F3 or F12 ended it. A list line
  `SFL row rows LIB/FILE SELECT OPT KEY` declares OPT as `CHAR(1)` and KEY
  like the list file's first field: after EXFMT they hold the option typed
  next to a record and that record's first field (examples/pick.rpgle,
  `make check-pick-list`). There are no record formats, indicators on
  fields or input-capable subfiles. examples/ordscr.rpgle is an
  order-entry screen; on the host (check-rpg-model) EXFMT prints the values
  and reads `NAME=value` lines until `ENTER`, `F3` or `F12`, and the display
  file is examples/LIB.NAME.dspf.
- `DCL-PI *N; parameters; END-PI;` outside a procedure: the program's
  parameters from `CALL name PARM(...)` (at most 4, character or number).
- `DCL-PROC name; DCL-PI *N [return type]; parameters; END-PI; ...
  END-PROC;` defines a procedure. Parameters are passed by reference unless
  marked `VALUE` or `CONST`; a reference parameter needs a variable of
  exactly its type. `DCL-PR` prototypes of procedures and `CTL-OPT` are
  accepted and skipped.
- `DCL-PR name EXTPGM('PROGRAM'); parameters; END-PR;` declares another
  program to call (`EXTPGM` alone calls the program of the prototype's
  name); see Calling programs below.
- `BEGSR name; ... ENDSR;` and `EXSR name;` in the main part.

**Statements**: assignment (`x = expr;`, `EVAL`, `EVAL(H)` to round, `+=`,
`-=`, `*=`, `/=`, and `%SUBST(var:start:len) = value;`), `IF`/`ELSEIF`/`ELSE`/
`ENDIF`, `DOW`, `DOU`, `FOR i = a TO|DOWNTO b [BY c]`, `SELECT`/`WHEN`/`OTHER`/
`ENDSL`, `ITER`, `LEAVE`, `LEAVESR`, `RETURN`, `DSPLY value` (or
`DSPLY value '' variable;`, which then waits for a line typed on the console
after `Input> ` and puts it in the variable), `CLEAR`
(`RESET` does the same), `CALLP` or a plain call, `MONITOR`/`ON-ERROR`/
`ENDMON`, and the file operations `READ`, `READP`, `READE [key]`,
`READPE [key]`, `CHAIN key`, `SETLL key|*START|*END|*LOVAL|*HIVAL`, `SETGT`
(the same), `WRITE`, `UPDATE`, `DELETE [key]` (`OPEN` and `CLOSE` do
nothing: record files need no opening). Several key values go in
parentheses: `CHAIN (a:b) file;`; fewer values than the file has key
fields make a partial key.

**Expressions**: numbers with up to 18 digits, `'text'` (`''` for a quote),
`+ - * / **` (whole-number literal powers), `+` joining character values,
`= <> < > <= >=`, `AND`, `OR`, `NOT`, `*ON`, `*OFF`, `*BLANKS`, `*ZEROS`,
`*INLR`, `*IN01`-`*IN99`, array elements `name(i)` and subfields `ds.name`.

**Built-in functions**: `%TRIM`, `%TRIML`, `%TRIMR`, `%SUBST`, `%SCAN`,
`%REPLACE`, `%XLATE`, `%UPPER`, `%LOWER`, `%LEN`, `%CHAR`, `%DEC`, `%DECH`,
`%INT`, `%INTH`, `%ABS`, `%REM`, `%DIV`, `%ELEM`, `%LOOKUP`, `%EOF`, `%FOUND`, `%EQUAL`,
`%PARMS`, `%ERROR` (the message ID of the last error a MONITOR caught),
`%CHECK`, `%CHECKR`, `%SCANRPL`, `%MAX`, `%MIN`, `%SIZE`, `%EDITC` and
`%EDITW`.

**%EDITC(number : code)** lays a number out for a report, always the same
width for one variable: codes `1`-`4` have no sign, `J`-`M` a minus after
the number, `A`-`D` `CR` after it, `N`-`Q` a minus in front; `1`, `3`, `J`,
`L`, `A`, `C`, `N` and `P` print a zero value and the others leave it blank;
`1`, `2`, `J`, `K`, `A`, `B`, `N` and `O` put commas between thousands. `X`
gives every digit with no point and `Z` the digits without leading zeros.
Leading zeros become blanks, also before the decimal point (`.50`).

**%EDITW(number : 'edit word')** lays a number out after a picture in
quotes. The word's digit part runs up to its first letter or `-`; in it
every blank is a digit position, and so are a `*` in the first place
(which also makes `*` the fill character) and the first `0`. The number's
digits, decimal places included, fill the positions from the right; the
word's `.` is only a constant, so it must sit where the decimals start.
Leading zeros become the fill character (a blank, or `*`) up to the first
nonzero digit or up to the `0`, which ends that; a constant such as `,` or
`/` in the zeros becomes fill too. `&` is always a blank. After the digit
part, `CR` or `-` shows only for a negative number; the rest of the word
shows as written. rpgc refuses a word with fewer positions than the
variable has digits. Examples: `'  ,   .  '` gives ` 1,234.56`,
`'    /  /  '` gives `2026/12/07` for 20261207, `'*  ,  0.  '` gives
`*****12.30` and `'  ,  0.  CR'` gives ` 1,234.56CR` for -1234.56.

**Numbers.** Every number is a 64-bit integer with a fixed number of
decimal places that rpgc works out from the declarations. Addition and
subtraction keep the larger number of decimals; a product keeps the sum of
both (at most 12); a quotient keeps at least 8. Results wider than 18 digits
stop the program, and so does storing a value that does not fit its
variable. Assignment cuts extra decimal places off; `EVAL(H)`, `%DECH` and
`%INTH` round half away from zero.

**Dates.** A `DATE` variable holds a date as `yyyy-mm-dd` (`DATE(*ISO)`
is the same; other formats are for `%CHAR` and `%DATE`), starts as
0001-01-01 unless it has an `INZ`, and is a value of its own: it takes only
dates. `D'2026-12-07'` is a date literal (checked by rpgc), `*SYS` and
`%DATE()` today's date (UTC, from the system clock). `%DATE(text [:
format])` and `%DATE(number [: format])` turn characters or a number into a
date; the formats are `*ISO` and `*JIS` (`2026-12-07`, `20261207`), `*USA`
(`12/07/2026`), `*EUR` (`07.12.2026`), `*YMD`, `*MDY` and `*DMY` (two-digit
years: 40-99 are 1940-1999, 00-39 are 2000-2039). `%CHAR(date [:
format])` and `%DEC(date [: format])` go the other way. `date + %DAYS(n)`,
`%MONTHS(n)` and `%YEARS(n)` (or `-`) move a date; adding months keeps the
day or, when the month is shorter, uses its last day (2026-01-31 plus one
month is 2026-02-28). `%DIFF(later : earlier : *DAYS|*MONTHS|*YEARS)`
counts whole units between two dates and `%SUBDT(date : *YEARS|*MONTHS|
*DAYS)` takes a part out. Dates compare in time order. A record-file field
of type `L` is a DATE variable. A value that is not a date stops with
RPG0112, a date outside 0001-9999 with RPG0113.

**Calling programs.** A `DCL-PR ... EXTPGM` prototype lists the called
program's parameters (at most 4: `CHAR` or `VARCHAR` of up to 32
characters, numbers or `DATE`), and `name(a : b);` or `CALLP name(a : b);`
calls it (a statement of its own, not part of an expression). The program
is the stream file NAME.PGM made by CRTBNDRPG; it runs in the same job and
the caller goes on when it ends. Parameters are passed by reference: the
values the called program's own parameters have when it ends come back into
the variables passed, which must be of exactly the parameter's type.
`VALUE` or `CONST` parameters take any expression and nothing comes back.
Each value travels as text of at most 32 characters (a number as its
digits), the way `CALL name PARM(...)` passes them. A called program that
ends with an error raises RPG0202 in the caller, a missing program RPG0211;
MONITOR catches both. At most 4 programs are active at once.

**Run-time errors** have IDs of the form RPGnnnn (RPG0102 division by zero,
RPG0103 a value too large, RPG0112 not a date, RPG0113 a date out of
range, RPG0202 a called program ended with an error, RPG0211 a program to
call that does not exist, RPG0100 a substring outside its value, RPG0105
characters that are not a number, RPG0121 an array index out of range, RPG0107 a
number subfield whose bytes are not a number,
RPG1021 a duplicate key, RPG1211 another record-file error, RPG1221 UPDATE
or DELETE before a read). Inside MONITOR the ON-ERROR part runs; elsewhere
the program prints the message with the line of the statement and ends
with exit status 2.

**Record files.** A file's key is the fields named by KEYFLD in CRTPF or
CRTLF, in that order (up to 8, any of the record's fields, ascending or
descending); a key value list gives them in the same order, and a shorter
list is a partial key (examples/orders.rpgle).

- READ reads the next record (in key order for a keyed file, in record
  number order otherwise, skipping deleted records) and READP the one
  before; both set `%EOF` at either end.
- READE and READPE do the same but only while the record's key starts with
  the key given (or, without one, the key of the last SETLL or SETGT, or of
  the record read last); otherwise `%EOF` is set. A loop
  `SETLL 'ADA' orders; READE 'ADA' orders; DOW NOT %EOF(orders); ...`
  reads every record of one customer.
- CHAIN reads the first record with the key (a partial key: the first that
  starts with it) and sets `%FOUND`.
- SETLL places the file before the first record with the key or a higher
  one, SETGT after the last record with the key or a lower one; the next
  READ or READP starts there. SETLL sets `%EQUAL` when a record has that
  very key and `%FOUND` when there is any record from there on.
  `*START`/`*LOVAL` and `*END`/`*HIVAL` go to either end.
- WRITE adds a record from the field variables; UPDATE and DELETE work on
  the record read last, `DELETE key` on the first record with the key.
  Every write checks the physical file's key and those of its unique
  logical files, so a duplicate ends in RPG1021 even through a logical
  file.
- A file without a key is read by record number: `CHAIN 2 notes;`,
  `SETLL 2` (READ starts at record 2) and `SETGT 2` (at record 3).
- After `%EOF` the next READ stays at the end (and READP after the
  beginning stays there) until SETLL or SETGT places the file again.

Embedded SQL (`exec sql ...;`, compiled with `CRTSQLRPG`) is described in
[languages/sql](../sql/README.md).

## Finding mistakes

`DUMP;` (or `DUMP(A);`) prints the program's variables with their values:
the global variables and program parameters, the first 10 elements of an
array, data structures as their characters, and the indicators that are on.
An error that no `MONITOR` catches prints the same list after its message,
so the values that led to it are on the screen (or in the spooled file with
`CALL ... OUTPUT(*PRINT)`). examples/dump.rpgle; variables local to a
procedure are not shown.

## Not there (yet)

The RPG cycle (a program runs its main part once; `*INLR` is accepted and
ignored), fixed-form specifications, pointers, edit code `Y`, `TIME` and
`TIMESTAMP` as types of their own, calling procedures in other programs
(`EXTPROC`), printer files, and display files beyond one screen per
`EXFMT` (no record formats, input-capable subfiles or field indicators).

## How it works

`rpgc` keeps the whole source as tokens, builds a tree of declarations and
statements, and then writes C, checking names and types as it goes. A
number becomes a C `long long` and its decimal places stay a compile-time
fact: `a + b` with 2 and 4 decimals becomes `rpg_add(rpg_up(a, 2), b)`.
Products and quotients use 128-bit intermediate values in `rpg_mul` and
`rpg_div`. Character variables are C `char` arrays filled with blanks;
`VARCHAR(n)` is a length and an array. A data structure is a C struct holding
one byte array; a number subfield is read and written through
`rpg_get_num` and `rpg_put_num` at its offset. In an expression a character value
is an `RpgStr` (pointer and length) that points into a variable or into a
temporary area; each statement releases the temporary values of the
statement before. MONITOR uses `setjmp`/`longjmp`. Each record-file
operation is one Open400i system call (RECORD_READ, RECORD_POSITION for
everything in key order, RECORD_ADD, RECORD_UPDATE, RECORD_DELETE), so no
file stays open in the kernel: the program keeps the place it has reached
(the record number and key of the record read last, or the key of a SETLL
or SETGT not yet followed by a read); a field moves
between its variable and the record buffer in the generated `f_NAME_in` and
`f_NAME_out` functions. A date is a day number (days since 1970-01-01) in
expressions and ten characters in its variable. A program call is the
CALL_PROGRAM system call: the kernel copies the caller's memory aside, runs
the called program and copies it back; the called program's `rpg_end`
hands its parameters' final values back with SET_PARAMETER.

On a development machine `rpgrt.c` keeps record files as text files
(`LIB.FILE.pf` in `$RPG_HOST_FILES`, described in `rpghost.h`: the fields,
the key (`key=CUST,ID`, `-` after a field for descending, or a length for
leading bytes) and `unique=no` on the first line, then one line per
record; a logical file's line is only `over=LIB/FILE key=...`) so that
`make check-rpg-model` needs no QEMU. On the host a write through a
logical file checks the physical file's key but not other logical files'. There a program call runs the called program's host executable
from `$RPG_HOST_PROGRAMS`, which writes its parameters back to a file.
