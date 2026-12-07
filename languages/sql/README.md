# Embedded SQL for COBOL and RPG

A COBOL or RPG program can hold SQL statements between `EXEC SQL` and
`END-EXEC` (COBOL) or `EXEC SQL` and `;` (RPG), with program variables in
them written as `:name`. Two commands compile such a program inside
Open400i:

```text
Open400i> CRTSQLCBL PGM(CUSTSQL) SRCSTMF(custsql.cob)
Compiling custsql.cob into program CUSTSQL, step 1 of 3: sqlpre turns the embedded SQL into calls in CUSTSQL-sql.cob.
...
Step 2 of 3: cobc translates CUSTSQL-sql.cob into CUSTSQL.c.
...
Step 3 of 3: occ compiles CUSTSQL.c into CUSTSQL.PGM.
Open400i> CALL CUSTSQL
```

`CRTSQLRPG PGM(name) SRCSTMF(file.rpgle)` does the same for RPG, with rpgc
in step 2. The statements are those of the `SQL` command (README, "SQL"):
tables are record files, so the same data is open to `DSPPFM`, the RPG and
COBOL file operations and SQL alike.

| File | Part |
|---|---|
| `sqlpre.c` | The precompiler (`SQLPRE.PGM`, built by `make sql` with occ) |
| `o4sql.h` | The run-time, compiled into librpg.a and libcob.a |
| `build_sql.py` | Builds `SQLPRE.PGM` for an Open400i disk |
| `examples/` | `custsql.cob` (COBOL) and `ordsql.rpgle` (RPG) |
| `tests/` | `whenever.rpgle`, which the precompiler must refuse |

## In a program

```cobol
           MOVE 2 TO WS-ID
           EXEC SQL
               SELECT NAME, BAL INTO :WS-NAME, :WS-BAL
                 FROM SQLDEMO/CUSTOMER WHERE ID = :WS-ID
           END-EXEC
           IF SQLCODE = 0
               DISPLAY WS-NAME
           END-IF
```

```rpgle
exec sql DECLARE ADAS CURSOR FOR
           SELECT ID, AMOUNT FROM SQLDEMO/ORDERS WHERE CUST = :cust;
exec sql OPEN ADAS;
exec sql FETCH ADAS INTO :id, :amount;
dow SQLCODE = 0;
  dsply %char(id) + ': ' + %char(amount);
  exec sql FETCH ADAS INTO :id, :amount;
enddo;
exec sql CLOSE ADAS;
```

- Any statement of the SQL subset can be embedded: `INSERT`, `UPDATE`,
  `DELETE`, `CREATE TABLE`, `CREATE INDEX`, `DROP`, `BEGIN`, `COMMIT`,
  `ROLLBACK`. A host variable (`:name`) stands for a value; a character
  variable becomes a quoted text (trailing blanks dropped), a number its
  digits.
- `SELECT ... INTO :a, :b FROM ...` reads one row. No row gives
  SQLCODE 100; more than one is an error (use a cursor).
- `DECLARE name CURSOR FOR SELECT ...`, then `OPEN name`, `FETCH [NEXT]
  [FROM] name INTO :a, :b` until SQLCODE is 100, and `CLOSE name`. OPEN
  runs the SELECT with the host variables' values at that moment and
  keeps all its rows in the program (at most 32 KiB of values; use WHERE
  or `FETCH FIRST n ROWS ONLY` for more), so the cursor reads only
  forward and does not see later changes. At most 8 cursors open at once
  and 16 declared per program.
- `INCLUDE SQLCA` and `BEGIN`/`END DECLARE SECTION` are accepted and
  change nothing. `WHENEVER` is not supported: test SQLCODE.

After each statement four variables, which the precompiler declares, tell
what happened:

| Variable | COBOL | RPG | Value |
|---|---|---|---|
| `SQLCODE` | `PIC S9(9)` | `INT(10)` | 0 it worked; 100 no row (SELECT INTO, FETCH at the end, UPDATE or DELETE that changed nothing); below 0 it failed: minus the Open400i message number (-17 a duplicate key, -2 no such table or column, -22 a statement or value that is not valid) |
| `SQLSTATE` | `PIC X(5)` | `CHAR(5)` | The standard SQL class: `00000`, `02000` no data, `23505` duplicate key, `42704` undefined name, `42601` syntax, `21000` more than one row, `24501` cursor not open |
| `SQLERRMC` | `PIC X(70)` | `CHAR(70)` | The system's message when it failed |
| `SQLROWS` | `PIC 9(9)` | `INT(10)` | Rows read (SELECT, FETCH) or changed (INSERT, UPDATE, DELETE) |

A program's statements belong to one SQL session: a transaction started
with `BEGIN` covers its later statements until `COMMIT` or `ROLLBACK`, and
is rolled back if the program ends with it still open. `CREATE TABLE` and
the like print the system's own messages, as the commands they run do.

## How it works

`sqlpre` replaces each statement by a call that the compiler already
understands, and keeps the original as comments (COBOL) or keeps the
line count (RPG):

- COBOL: `CALL "O4SQL" USING SQLCODE SQLSTATE SQLERRMC SQLROWS O4SQL-Snnn
  vars...`, where `O4SQL-Snnn` is a constant added to WORKING-STORAGE
  with the statement's header (below). libcob's resolver finds `O4SQL` in
  `languages/cobol/open400i_sql.c`, which reads the fields' types and
  calls `o4sql.h`.
- RPG: `O4SQL 'header' : SQLCODE : SQLSTATE : SQLERRMC : SQLROWS : vars;`,
  a statement of rpgc's own that calls the run-time in `rpgrt.c`. The
  declarations of the four variables are added after `**FREE`, so rpgc's
  messages count one line more than the source has.

The header is `op:nout:cursor:statement`: op `X` runs the statement,
`O` opens a cursor, `F` fetches, `C` closes; the first `nout` variables
take values (INTO), the rest stand for the `?` marks in the statement, in
order. The run-time puts the values into the statement and runs it with
the SQL system call (31, docs/mi-abi-v1.md), which runs it in the kernel's
SQL code without writing to the console and hands back the rows as text.

All of this is Open400i's own code (MIT License).
