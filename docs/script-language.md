# Open400i command scripts

Updated: 2026-12-05

Command scripts are Open400i's batch language: an object holding console
commands, queued with `SBMJOB SCRIPT library/name` and run by `RUNJOB` as the
submitting profile. The statement names borrow familiar CL words so that
learners recognise the ideas, but this is Open400i's own small interpreter.
It is **not** IBM i CL, and scripts written for it are not claimed to run on
IBM i, or the other way round. The differences that matter most are listed at
the end.

`HELP SCRIPT` at the console prints a one-screen summary.

## Steps

- A script is one object of up to 1024 bytes. Steps are separated by `;` or
  line ends; each step is up to 95 characters after trimming.
- Write a script with `CRTOBJ library/name first line` and then
  `ADDLINE library/name next line` for each further line (console lines are
  up to 191 characters), and check it with `DSPOBJ`.
- A step may begin with a label: `NAME:` (1-10 characters, a letter first,
  then letters, digits, or `_`), alone or followed by a command.
- Every step is echoed into the job log as `> step`. When variables changed
  it, the expanded form follows as `  = step`.
- A job stops after 256 steps (exit status 5).

## Commands allowed in a script

`CALL program` (a catalog program, or a compiled program, the stream file
`NAME.PGM`), the compile commands `CRTBNDC`, `CRTBNDCBL`, `CRTBNDRPG`,
`CRTSQLCBL` and `CRTSQLRPG` (each runs all its steps inside the job; a
failed compile stops the job like a failed CALL, and `MONMSG` can catch it,
so `SBMJOB SCRIPT` compiles in batch), `SNDMSG text` (writes the text to the job log),
`SNDMSG TOUSR(profile|*ALL) text`, `CRTLIB`, `CRTOBJ`, `ADDLINE`, `DSPOBJ`, `DLTOBJ`,
`DLTLIB`, `CHGOBJOWN`, `WRKOBJ`, `WRKLIB`, `SBMJOB SCRIPT library/name`,
`SBMJOB program` (catalog name only), either one optionally followed by
`TIMLMT(seconds)` (see the time-limit notes in the documentation on the website), and the statements
below. A
submitted job is queued for the same profile and runs at a later `RUNJOB`,
never inside the current job; a failed submit can be caught with
`MONMSG`. Anything
else (including commands that would prompt, such as `CHGPWD`) stops the job
with exit status 1. Object commands report their own errors (for example
"Library not found") and the script continues.

## Statements

| Statement | Meaning |
| --- | --- |
| `DCL VAR(&n) [TYPE(*CHAR)] [LEN(1-32)] [VALUE(text)]` | Text variable, default length 32, default value empty. |
| `DCL VAR(&n) TYPE(*DEC) [LEN(1-9)] [VALUE(v)]` | Integer of up to LEN digits, default 9 digits and value 0. |
| `DCL VAR(&n) TYPE(*DEC) LEN(digits places) [VALUE(v)]` | Number of up to 15 digits with `places` of them after the point (2026-12-06); results are cut, not rounded, to that many places. |
| `DCL VAR(&n) TYPE(*LGL) [VALUE(v)]` | Logical: `'0'` (default) or `'1'`. A `VALUE` (in `DCL` or `CHGVAR`) may also be a condition, such as `&A *EQ abc`, stored as `'1'` or `'0'`. |
| `CHGVAR VAR(&n) VALUE(v)` | Set a variable. For `*DEC`, `v` is an integer or `a op b` with `op` one of `+ - * /` (division truncates toward zero; dividing by zero is status 4). |
| `CHGVAR VAR(&n) VALUE(a *CAT b ...)` | `*CHAR` only: join values. `*BCAT` trims the left side's trailing blanks and adds one blank; `*TCAT` only trims. Quoted operands are literal; word operands have variables substituted. |
| `&n` anywhere in a later step | Replaced by the value before the step runs. |
| `%LEN(&n)` / `%TRIM(&n)` anywhere in a step or value | The number of characters in the current value / the value without leading and trailing blanks. |
| `SQL statement` | Runs a statement of the SQL subset (website documentation, "SQL"). A transaction begun in a job belongs to it and is rolled back when the job ends without `SQL COMMIT`; while another job or the console has one open, statements fail with "Another job has an SQL transaction open". A failed statement is a command failure (`MONMSG` can monitor it). |
| `SNDRCVF DSPF(lib/name) [FKEY(&k)] [MODE(*BLOCK)]` / `SNDF DSPF(lib/name)` | Show a display file (see the documentation on the website, "Screens") and read its input fields into their variables, one at a time or, with `MODE(*BLOCK)`, all at once (Tab / Shift-Tab move, Enter submits); `&k` gets `ENTER`, `F3` or `F12`; F7/F8 page an `SFL` list. With `SFL row rows lib/file SELECT opt key`, each list row has an option field; Enter puts the first option typed in `&opt` and that record's first field in `&key` (both empty when none was typed; on the serial console this needs `MODE(*BLOCK)`). `SNDF` only draws. A bad display file stops the job (status 4). |
| `CHGJOB INQMSGRPY(*RQD|*DFT|*SYSRPYL)` | Who answers this job's inquiries: the operator, the inquiry's `DFT()`, or the system reply list first. |
| `CHGJOB ENDSEV(n|*NONE)` | End the job (status 5) when a command failure that no `MONMSG` catches has severity `n` or more (since 2026-12-14); `*NONE`, the start of every job, lets it go on. |
| `%DAYS(d1 d2)` / `%ADDDAYS(d n)` anywhere in a step or value | Days from date `d1` to `d2` (negative if earlier) / the date `n` days after `d`. Dates are `YYYY-MM-DD`; each argument is a variable or a literal. A bad date stops the job (status 4). |
| `%SECS(t1 t2)` / `%ADDSECS(t n)` anywhere in a step or value | Seconds from timestamp `t1` to `t2` / the timestamp `n` seconds after `t`. Timestamps are `YYYY-MM-DD-HH.MM.SS`; a bad one stops the job (status 4). |
| `%SCAN('text' &n)` or `%SCAN(&p &n)` anywhere in a step or value | Position (from 1) of the first `text` (or `&p`'s value) in `&n`'s value, or 0. |
| `%SST(&n start length)` anywhere in a step or value | Replaced by `length` characters of `&n` starting at `start` (counted from 1). Outside the value: exit status 4. |
| `GOTO CMDLBL(label)` or `GOTO label` | Continue at the first step with that label. |
| `IF COND(c) THEN(step)` | Run one step when `c` holds. |
| `IF COND(c) THEN(DO)` ... `ENDDO` | Run the block when `c` holds. |
| `ELSE CMD(step)` / `ELSE CMD(DO)` ... `ENDDO` | Right after an `IF` step or its `ENDDO`: the other branch. |
| `DOWHILE COND(c)` ... `ENDDO` | Repeat the block while `c` holds (tested before each pass). |
| `DOUNTIL COND(c)` ... `ENDDO` | Run the block, then again until `c` holds (tested after each pass). |
| `DOFOR VAR(&n) FROM(a) TO(b) [BY(c)]` ... `ENDDO` | `&n` (`*DEC`) starts at `a` and changes by `c` (default 1, not 0) after each pass; the block runs while `&n` <= `b` (>= `b` when `c` is negative). |
| `LEAVE` / `ITERATE` | Inside a loop (also as `THEN(LEAVE)`): jump past its `ENDDO` / on to its next pass. |
| `SELECT` ... `ENDSELECT` | Holds `WHEN COND(c) THEN(step\|DO)` steps and an optional `OTHERWISE CMD(step\|DO)`. The first `WHEN` that holds runs (later ones are not evaluated); `OTHERWISE` runs if none did. |
| `RTVJOBA [USER(&u)] [NBR(&n)]` | Copy the job's profile name / job number (plain digits) into declared variables. |
| `DLYJOB DLY(seconds)` | Wait 1-60 seconds before the next step; the console waits with it (under `RUNJOB *ALL MAXACT(n)` the other active jobs run meanwhile). |
| `RTVTIME [DATE(&d)] [TIME(&t)]` | Copy the current UTC date (`YYYY-MM-DD`, 10 characters) and time (`HH:MM:SS`, 8) into declared variables; stops the job if the clock is missing or a variable is too short. |
| `CALL program` then `MONMSG` | A failing CALL followed by `MONMSG` does not stop the job. |
| `RETURN` | End this script now, normally (also as `THEN(RETURN)`). In a called script, control and any `PARM` values go back to the caller; at the top level the job ends with status 0. |
| `CALL SCRIPT library/name [PARM(v ...)]` | Run another script object to its end with its own variables, blocks and 256-step limit, then continue. Up to 4 `PARM` values become `&P1`..`&P4` there: a plain `&name` is passed by reference (same type and length, and its final value comes back if the called script ends normally); quoted text or other words are `*CHAR` copies (up to 32 characters). A called script that stops fails the CALL (`MONMSG` works) and returns nothing. One level only: a called script cannot `CALL SCRIPT`. |
| `MONMSG MSGID(id ...) [EXEC(step)]` | Like `MONMSG`, but only for failures with one of those IDs (see Message IDs). |
| `RCVMSG MSGID(&v)` | The ID of the last monitored failure, or empty. |
| `RTVMSG MSGID(id) MSGF(lib/name) [MSGDTA(words)] [MSG(&t)] [SEV(&s)]` | A message description's text, with `&1`..`&9` filled from the words of `MSGDTA`, and its severity (see Message files). For an `OPNnnnn` ID, `MSGF` may be left out (or be `*SYSTEM`) to get the system's text. |
| `SNDBRKMSG TOUSR(profile\|*ALL) text` | Like `SNDMSG TOUSR`, but a break message: a signed-on profile sees it at its next prompt, others right after their next sign-on. |
| `MONMSG EXEC(step)` | Right after a failing `CALL` or object command (`CRTLIB`, `CRTOBJ`, `ADDLINE`, `DSPOBJ`, `DLTOBJ`, `DLTLIB`, `CHGOBJOWN`, `WRKOBJ`, `WRKLIB`): monitor it and run `step` (which may be a `GOTO`). After a step that worked, nothing happens. |

A condition `c` is made of terms joined by `*AND` and `*OR`, where `*AND`
binds tighter than `*OR` and parentheses group (up to 8 deep). A term is
`a op b`, a lone `'1'` or `'0'` (so `COND(&FLAG)` works for a `*LGL`
variable), `*NOT` before a term, or `( c )`. Example:
`COND((&A *EQ x *OR &B *EQ y) *AND *NOT &DONE)`. Operators: `*EQ *NE *GT *LT *GE *LE` (or `= <> > < >= <=`).
Operands are words or `'quoted text'`; two integers compare as numbers,
anything else as exact, case-sensitive text. A `VALUE('...')` keeps spaces
and parentheses; `''` inside quotes is one quote. A `;` always ends a step,
even inside quotes.

Up to 16 variables per job (8 before 2026-12-06); names are 1-10 characters after `&`. Variables
exist only while their job runs.

## Record files

`RTVRCD FILE(library/file) RRN(n) VAR(&name)` copies record n of a record
file (see the documentation on the website), without trailing blanks, into a `*CHAR` variable.
For a keyed file, `KEY(value)` instead of `RRN(n)` finds the record with
that key (blank-padded to the key length); "Key not found." is a command
failure like a missing RRN. `KEYGT(value)` reads the record with the next
higher key instead, and `KEYGT()` (empty) the lowest; after the last key it
fails with "No higher key.". Passing back the key just read walks the file
in key order:

```
DCL VAR(&K) LEN(4);DCL VAR(&R) LEN(20);DCL VAR(&I) TYPE(*DEC) LEN(2)
DOFOR VAR(&I) FROM(1) TO(9);RTVRCD FILE(DEMO/ITEM) KEYGT(&K) VAR(&R)
MONMSG EXEC(LEAVE);SNDMSG walk=&R;CHGVAR VAR(&K) VALUE(%SST(&R 1 4));ENDDO
```
On a file with fields (`CRTPF ... FIELDS()`), `FIELD(name)` copies just
that field; a number field comes without leading zeros (`-12`, `7`), so a
`*DEC` variable can take it. A field with decimal places (`CRTPF ...
FIELDS(PRICE:S7.2)`) comes with its point and all its places (`12.50`,
`-0.07`); `ADDRCD`/`CHGRCD ... VALUES()` take `12.5` or `12` for it and
refuse more places than the field has. `FIELD()` on a file without fields, or an
unknown field name, stops the job.

Record locks (2026-12-10): in a job, `RTVRCD ... LOCK(*YES)` also holds
the record for the job until it changes it (`CHGRCD`), deletes it
(`DLTRCD`), locks another record of the same file, gives it up with
`RLSRCD FILE(library/file)`, or ends. While it is held, another job's
`CHGRCD` or `DLTRCD` of that record waits up to 10 seconds (giving way to
the other jobs, as `DLYJOB` does), and its `RTVRCD ... LOCK(*YES)` waits
`WAIT(0-60)` seconds (10 if not given); if the record is still held, the
step fails with `OPN0016` ("Record 1 of DEMO/ACCT is locked by job 1.").
SQL `UPDATE` and `DELETE`, `CLRPFM`, and programs' record updates and
deletes do not wait: they are refused while another job holds a record
they would change. A logical file shares the locks of its physical file.
At most 16 records are locked at once; locks live in memory and only
jobs hold them (`make check-record-locks`):
```
DCL VAR(&B) TYPE(*DEC) LEN(7)
RTVRCD FILE(DEMO/ACCT) KEY(0001) FIELD(BAL) VAR(&B) LOCK(*YES)
CHGVAR VAR(&B) VALUE(&B + 10);CHGRCD DEMO/ACCT 1 VALUES(1 &B)
```

Storing into a `*DEC` or `*LGL` variable (with `RTVRCD`, `RTVJOBA` or
`RTVTIME`) now requires a value of that type; text
such as `BOLT` stops the job ("Value is not a whole number, as a *DEC
variable needs."). A `*DEC` variable's `LEN` counts digits, so a leading
`-` does not count.

`FILE` and `RRN` may use variables. A missing or deleted record is a command
failure, so a loop can end with `MONMSG EXEC(LEAVE)`:

```
DCL VAR(&N) TYPE(*DEC) LEN(2) VALUE(1);DCL VAR(&R) LEN(12)
DOWHILE COND(&N *LT 10)
RTVRCD FILE(DEMO/CUST) RRN(&N) VAR(&R);MONMSG EXEC(LEAVE);SNDMSG &R
CHGVAR VAR(&N) VALUE(&N + 1);ENDDO
```

`CRTPF`, `ADDRCD`, `CHGRCD`, `DLTRCD`, `DSPPFM` and `CLRPFM` work as script
steps too, and their failures can be monitored.

## Program parameters

`CALL program PARM(value ...)` passes up to 4 values of up to 32
characters to a program (see `docs/mi-abi-v1.md`, call 18). Variables are
substituted first, and a quoted value may hold blanks. The program gets
copies; `CALL SCRIPT ... PARM()` (above) is different: there the called
script gets the variables back.

`CALL program [PARM(...)] RTNVAL(&var)` stores the text the program set
with MI call 19 in `&var`, a declared `*CHAR` variable (empty if it set
none). It is stored even when the program fails (exit status not 0), so
the next step's `MONMSG` can use it. A value longer than the variable, or
a `*DEC`/`*LGL` variable, stops the job. `&var` inside `RTNVAL()` is not
substituted.

## Asking the operator

`SNDUSRMSG MSG(text) [VALUES(a b ...)] [DFT(v)] [MSGRPY(&var)]`
(2026-12-06) shows `text` on the console. With `MSGRPY` it is an inquiry:
the job waits at the console for a reply, folds it to uppercase, and stores
it in `&var` (a `*DEC` variable needs a number). `VALUES` lists up to 8
allowed replies of up to 10 characters; `DFT` is the reply an empty line
gives, and must be one of `VALUES`. A reply that is not allowed, or does
not fit the variable, is refused and the question asked again. `VALUES` or
`DFT` without `MSGRPY` stops the job, as does a `DFT` missing from
`VALUES`. `MSG`, `VALUES` and `DFT` are substituted; `&var` in `MSGRPY` is
not.

While the job waits, the inquiry has a number (shown under the question),
and another session can answer it (2026-12-14): `WRKINQ` lists the
inquiries waiting for the jobs of the signed-on profile (a security
administrator sees all of them), and `RPYINQ number reply` answers one.
The same `VALUES` check applies, and the job shows the reply with the
profile that gave it.

```
DCL VAR(&R) LEN(1)
SNDUSRMSG MSG('Clear the work file?') VALUES(Y N) DFT(N) MSGRPY(&R)
IF COND(&R *EQ Y) THEN(CLRPFM DEMO/WORK)
```

## Message files

A message file (2026-12-11) keeps message texts under IDs, so a script
names a message instead of spelling it out. Each description has an ID
(three letters and four digits), a severity (0-99, 0 if not given) and a
text of up to 80 characters in which `&1` to `&9` stand for the words of
the message data.

| Command | Does |
| --- | --- |
| `CRTMSGF lib/name` | Create an empty message file in your library. |
| `ADDMSGD MSGID(id) MSGF(lib/name) MSG(text) [SEV(n)] [CHG(*YES)]` | Add a description (up to 100); `CHG(*YES)` replaces one with the same ID. |
| `RMVMSGD MSGID(id) MSGF(lib/name)` | Remove a description. |
| `DSPMSGD MSGF(lib/name) [MSGID(id)]` | List the descriptions (`DSPMSGD` alone lists the system's failure IDs). |
| `DSPMSGD MSGF(*SYSTEM) [MSGID(id)]` | List the texts of the system's own `OPN` IDs (since 2026-12-13); this file cannot be changed. |

In a script, `SNDUSRMSG MSGID(id) MSGF(lib/name) [MSGDTA(words)]` takes the
text from the file instead of `MSG`, shows its severity, and works with
`VALUES`, `DFT`, `MSGRPY` and the reply list as before. A missing
description is an `OPN0061` failure that `MONMSG` can monitor.

```
ADDMSGD MSGID(USR0001) MSGF(DEMO/MSGS) MSG('Ship order &1 to &2?') SEV(40)
```
```
DCL VAR(&R) LEN(1)
SNDUSRMSG MSGID(USR0001) MSGF(DEMO/MSGS) MSGDTA(42 ACME) VALUES(Y N) MSGRPY(&R)
```

The data is words, not typed fields; there is no second-level text, and
the reply values and default stay in the `SNDUSRMSG` step.

## Message IDs

Since 2026-12-06 every failure message a command prints belongs to a class
with an ID, `OPN` and four digits. `DSPMSGD` lists them:

| ID | Failure |
| --- | --- |
| `OPN0001` | Command failed (no closer class) |
| `OPN0002` | Object, library, file, queue, profile or program not found |
| `OPN0003` | A called program or script failed |
| `OPN0005` | Storage error |
| `OPN0013` | Not authorized |
| `OPN0016` | Record locked by another job |
| `OPN0017` | Already exists |
| `OPN0022` | Command input not valid |
| `OPN0028` | File, queue, table or list is full |
| `OPN0039` | Library is not empty |
| `OPN0061` | No such record, entry, key or list member |
| `OPN0074` | Damaged, or not that kind of object |
| `OPN0090` | Value too long for its target |

The numbers follow the error codes the MI calls return where one fits. Where
a command only says "read failed or access denied", the ID follows the code
the store gave (so `DSPOBJ` of a missing object is `OPN0002`).

`MONMSG MSGID(id ...)` (up to 8 IDs) monitors only those failures, and
`OPN0000` stands for all of them. Several `MONMSG` steps may follow a
failing step: the first whose list holds the ID (or that has no `MSGID`)
monitors it, its `EXEC` step runs, and the rest are skipped. When none
matches, the job prints `Message OPNnnnn not monitored.` and acts as if no
`MONMSG` were there: a command failure goes on, a `CALL` failure stops the
job. `RCVMSG MSGID(&v)` copies the ID of the last failure a `MONMSG`
monitored in this script into `&v` (empty if none):

```text
DSPOBJ DEMO/CFG;MONMSG MSGID(OPN0002) EXEC(CRTOBJ DEMO/CFG default)
RTVRCD FILE(DEMO/CUST) RRN(&N) VAR(&R);MONMSG MSGID(OPN0061) EXEC(LEAVE)
CALL nosuch;MONMSG MSGID(OPN0000);RCVMSG MSGID(&M);SNDMSG why=&M
```

Differences from IBM i: there is no message file, no message text or data
behind an ID, no `CPF` IDs, no generic IDs other than `OPN0000`, and
`RCVMSG` has no queue, type or text. One ID covers a whole class of
failures, and the console shows only the text, not the ID.

## Data queues

`RCVDTAQ DTAQ(library/name) VAR(&name)` removes the oldest entry of a data
queue (see the documentation on the website) and stores it in a `*CHAR` variable. An empty queue
is a command failure ("Data queue is empty."). `WAIT(seconds)` (1-60,
2026-12-06) looks again every 50 ms first; under `RUNJOB *ALL MAXACT(n)`
the other active jobs run while it waits, so a job started with it can
send the entry. `CRTDTAQ`,
`SNDDTAQ`, `DSPDTAQ` and `CLRDTAQ` work as script steps, so one job can
leave work for a later one:

```
DCL VAR(&E) LEN(20)
RCVDTAQ DTAQ(DEMO/WORK) VAR(&E);MONMSG EXEC(RETURN)
SNDMSG working on &E
```

On a keyed queue (`CRTDTAQ ... KEYLEN(k)`), `KEY(k)` picks the oldest entry
whose first k characters compare to the key as `ORDER(*EQ|*NE|*GT|*GE|*LT|
*LE)` says (default `*EQ`; the key is padded with blanks). `KEY` is
substituted, so `KEY(&K)` works; no match is a command failure ("No entry
with a matching key."), and `ORDER` without `KEY` stops the job.

## Exit status

| Status | Meaning |
| --- | --- |
| 0 | Every step ran (monitored CALL failures included). |
| 1 | A command that is not allowed in scripts. |
| 2 | The script object could not be read (missing, no authority, too long). |
| 3 | A CALL failed and no `MONMSG` followed it. |
| 4 | A variable, label, `IF`, `ELSE`, or `DO` error. |
| 5 | More than 256 steps. |

The submitter also gets a `*SYSTEM` message with the job ID and status, and
`DSPJOB id` shows the captured log (up to 2 KiB).

## Example

```text
DCL VAR(&I) TYPE(*DEC) LEN(2)
L: CHGVAR VAR(&I) VALUE(&I + 1)
CRTOBJ DEMO/ITEM&I made
IF COND(&I *LT 3) THEN(GOTO L)
IF COND(&I *EQ 3) THEN(SNDMSG three)
ELSE CMD(SNDMSG odd)
```

This creates `DEMO/ITEM1` to `DEMO/ITEM3` and logs `three`. A variable name
ends at the first character that cannot be part of a name, so `ITEM&I` works.
`make check-script-numbers` runs exactly these steps (joined with `;` in one
`CRTOBJ`; `ADDLINE` per line works as well).

## Differences from IBM i CL

These are the differences known to matter; the list is not exhaustive, and
nothing here has been checked against a real IBM i system.

- **Not compiled, not a program object.** A CL program is source that is
  compiled into a program object and called; an Open400i script is an
  ordinary object interpreted line by line inside a batch job. There is no
  `PGM`/`ENDPGM`. `CALL SCRIPT ... PARM(...)` passes up to 4 values,
  which always arrive as `&P1`..`&P4` (the called script declares no
  `PARM` list of its own). A `&name` argument is copied in and copied back
  when the called script ends normally, rather than shared while it runs.
  Calls cannot nest more than one level. `RETURN` ends the called
  script, or ends the job if used at the top level.
- **Statement syntax.** Steps are split at `;` and line ends, with no
  continuation characters and a 95-character limit. Keywords such as `VAR(`,
  `VALUE(`, `COND(`, `THEN(`, `CMD(` and `CMDLBL(` are recognised, but
  positional parameters, prompting, and most other keywords are not.
- **Data types.** Only text (`*CHAR`, up to 32), `*DEC` (integers of up to
  9 digits, or `LEN(digits places)` up to 15 digits with decimal places,
  kept as decimal text) and `*LGL` (`'0'`/`'1'`). No `*INT`, `*UINT`,
  packed BCD storage, or based/defined variables.
- **Expressions.** `*CAT`, `*BCAT` and `*TCAT` exist only in a `*CHAR`
  `CHGVAR` (or `DCL`) value, and `+ - * /` only for one pair of `*DEC`
  operands. The only built-in functions are `%SST`, `%LEN`, `%TRIM`,
  `%SCAN`, `%DAYS`, `%ADDDAYS`, `%SECS` and `%ADDSECS` (dates as
  `YYYY-MM-DD` and timestamps as `YYYY-MM-DD-HH.MM.SS` only); they take variables (`%SST` also two plain integers, `%SCAN` a
  quoted pattern without `''`), not expressions, and `%SCAN` has no start
  position argument.
  `%SST` cannot be assigned to as `CHGVAR VAR(%SST(...))` can in CL,
  `%LEN` counts the current value rather than the declared `LEN` (values are
  not padded with blanks), and `%TRIM` takes no list of characters. Only one operator per `*DEC` value (no precedence
  or parentheses there). Conditions do have parentheses and the usual
  `*NOT`, `*AND`, `*OR` order, but no `*XOR` and no arithmetic inside a
  comparison.
- **Control flow.** `IF`/`ELSE`/`DO`/`ENDDO`, `DOWHILE` with `LEAVE` and
  `ITERATE` (innermost loop only; no `CMDLBL` on them),
  `SELECT`/`WHEN`/`OTHERWISE`/`ENDSELECT`, `DOUNTIL`, `DOFOR`, and
  `GOTO`. `DOFOR` reads `TO` and `BY` again on every pass and takes plain
  integers or variables only. `WHEN` and `OTHERWISE` take only `THEN(...)` / `CMD(...)` in the
  forms shown, and an `IF` cannot be their step. Blocks nest at most 8
  deep. A `GOTO` into or out of a block is accepted rather than rejected: it
  forgets every open block, so a `DOWHILE` that a `GOTO` jumps into the
  middle of is not repeated at its `ENDDO`.
- **Error handling.** `MONMSG` takes no message identifiers (`MSGID`,
  `CMPDTA`), only an optional `EXEC(step)`, and applies only to the step
  just before it; there are no message IDs, escape messages, or
  program-level monitors. Object commands report errors as text and do not
  stop the job, monitored or not, unless `CHGJOB ENDSEV(n)` asks for it;
  `SNDMSG` never counts as failing.
- **RTVJOBA** returns only `USER` and `NBR`; `NBR` is plain digits (no
  leading zeros, any type that holds them), and there is no `JOB`, `TYPE`,
  or other job attribute.
- **DLYJOB** takes only `DLY`, from 1 to 60 seconds (no `RSMTIME`).
  A delay holds the console; only jobs started together by
  `RUNJOB *ALL MAXACT(n)` run meanwhile (one step at a time, in turn).
- **RTVTIME** is Open400i's own step, not a CL command. CL reads the date
  and time through system values and job attributes, in job-defined
  formats and the local time zone. Here there is one fixed format, always
  UTC, and no system values.
- **Commands.** The commands are Open400i's own (see the documentation on the website); they only
  share names with IBM i commands and do not accept their parameters or
  behave like them.
- **Variables in messages.** `&name` is replaced everywhere in a step,
  including in message text, and cannot be escaped.

Making useful source portable to a real IBM i remains a long-term goal (see
[language compatibility](language-compatibility.md)); a script that uses only
`DCL`, `CHGVAR`, `IF`, `GOTO`, and `CALL` would still need rewriting into a
CL source member, which has not been tried.
