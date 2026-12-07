/*
 * o4sql.h: the run-time side of embedded SQL (2026-12-07), shared by the
 * COBOL glue (languages/cobol/open400i_sql.c) and the RPG run-time
 * (languages/rpg/rpgrt.c). Each language turns its host variables into
 * O4SqlIn values, calls o4sql_run with the header that sqlpre wrote, and
 * moves the values of the result back into its variables.
 *
 * The header is op:nout:cursor:statement (see sqlpre.c). The statement
 * runs in the kernel with the SQL system call (31), which returns the
 * rows of a SELECT as text: [items u16][rows u32] then, row by row, each
 * value as a length byte and its characters. A cursor keeps all its rows
 * in the program, read by FETCH one at a time.
 *
 * Status, as in standard SQL: SQLCODE 0 and SQLSTATE 00000 when the
 * statement worked; 100 and 02000 when there was no row (SELECT INTO,
 * FETCH at the end, UPDATE or DELETE that changed nothing); a negative
 * SQLCODE (the Open400i message number) and a class other than 00 or 02
 * when it failed, with the system's message in SQLERRMC. SQLROWS is the
 * number of rows the statement read or changed.
 *
 * This file is Open400i's own code (MIT License).
 */
#ifndef O4SQL_H
#define O4SQL_H

#include <stdlib.h>
#include <string.h>

#define O4SQL_SYSCALL 31
#define O4SQL_TEXT_MAX 4000
#define O4SQL_RESULT_MAX 32768
#define O4SQL_VALUE_MAX 130
#define O4SQL_OUT_MAX 64
#define O4SQL_CURSORS 8

typedef struct {
    const char *text; /* the value as text: a number's digits, or characters */
    int length;
    int quote;        /* 1: a character value, written as '...' */
} O4SqlIn;

typedef struct {
    int code;                     /* SQLCODE */
    char state[6];                /* SQLSTATE */
    char message[71];             /* SQLERRMC */
    long rows;                    /* SQLROWS */
    int nvalues;                  /* values of the row read, for the INTO variables */
    char values[O4SQL_OUT_MAX][O4SQL_VALUE_MAX + 1];
    int lengths[O4SQL_OUT_MAX];
} O4SqlResult;

typedef struct {
    char name[32];
    unsigned char *rows;  /* the kernel's result */
    int items;
    long count, next;
    long at;              /* where the next row starts */
} O4SqlCursor;

static O4SqlCursor o4sql_cursors[O4SQL_CURSORS];

static void o4sql_status(O4SqlResult *r, int code, const char *state, const char *message)
{
    r->code = code;
    memcpy(r->state, state, 5);
    r->state[5] = 0;
    size_t n = 0;
    while (message[n] && message[n] != '\n' && n < sizeof(r->message) - 1) {
        r->message[n] = message[n];
        ++n;
    }
    r->message[n] = 0;
}

/* SQLSTATE for an Open400i message number. */
static const char *o4sql_state_of(int id)
{
    switch (id) {
    case 2: return "42704";  /* no such table or column */
    case 13: return "42501"; /* not authorized */
    case 17: return "23505"; /* duplicate key */
    case 22: return "42601"; /* not a valid statement or value */
    case 28: return "57011"; /* file full */
    case 61: return "25000"; /* no transaction */
    case 90: return "54001"; /* too long */
    default: return "58004";
    }
}

static long o4sql_kernel(const char *text, int length, unsigned char *out, long capacity)
{
#ifdef __OPEN400I__
    return __syscall(O4SQL_SYSCALL, (long)text, (long)length, (long)out, capacity);
#else
    (void)text;
    (void)length;
    (void)capacity;
    strcpy((char *)out, "Embedded SQL runs only on Open400i.");
    return -22;
#endif
}

/* The values of one row, from `at` in a result, into r. */
static long o4sql_take_row(const unsigned char *rows, long at, int items, O4SqlResult *r)
{
    r->nvalues = items;
    for (int i = 0; i < items; ++i) {
        int n = rows[at++];
        int keep = n < O4SQL_VALUE_MAX ? n : O4SQL_VALUE_MAX;
        if (i < O4SQL_OUT_MAX) {
            memcpy(r->values[i], rows + at, (size_t)keep);
            r->values[i][keep] = 0;
            r->lengths[i] = keep;
        }
        at += n;
    }
    return at;
}

static int o4sql_upper_word(const char *s, const char *w)
{
    while (*s == ' ') ++s;
    for (; *w; ++w, ++s)
        if ((*s >= 'a' && *s <= 'z' ? *s - 32 : *s) != *w) return 0;
    return 1;
}

static O4SqlCursor *o4sql_cursor(const char *name, int length)
{
    for (int i = 0; i < O4SQL_CURSORS; ++i)
        if (o4sql_cursors[i].rows && (int)strlen(o4sql_cursors[i].name) == length &&
            memcmp(o4sql_cursors[i].name, name, (size_t)length) == 0)
            return &o4sql_cursors[i];
    return 0;
}

/*
 * Runs one statement. header/length: op:nout:cursor:statement (trailing
 * blanks ignored); in: the input values, one per ? in the statement, in
 * order; nout: how many values the caller's INTO variables take.
 */
static void o4sql_run(const char *header, int length, const O4SqlIn *in, int nin, O4SqlResult *r)
{
    static char text[O4SQL_TEXT_MAX + 1];
    static unsigned char result[O4SQL_RESULT_MAX];
    memset(r, 0, sizeof(*r));
    o4sql_status(r, 0, "00000", "");
    while (length > 0 && header[length - 1] == ' ') --length;
    if (length < 5 || header[1] != ':') {
        o4sql_status(r, -22, "42601", "The SQL call is damaged; precompile the program again.");
        return;
    }
    char op = header[0];
    int at = 2, nout = 0;
    while (at < length && header[at] >= '0' && header[at] <= '9') nout = nout * 10 + header[at++] - '0';
    if (at >= length || header[at] != ':') {
        o4sql_status(r, -22, "42601", "The SQL call is damaged; precompile the program again.");
        return;
    }
    int cursor_start = ++at;
    while (at < length && header[at] != ':') ++at;
    int cursor_length = at - cursor_start;
    const char *statement = header + at + 1;
    int statement_length = length - at - 1;
    if (statement_length < 0) statement_length = 0;

    if (op == 'F' || op == 'C') {
        O4SqlCursor *c = o4sql_cursor(header + cursor_start, cursor_length);
        if (!c) {
            o4sql_status(r, -22, "24501", "The cursor is not open.");
            return;
        }
        if (op == 'C') {
            free(c->rows);
            memset(c, 0, sizeof(*c));
            return;
        }
        if (c->next >= c->count) {
            o4sql_status(r, 100, "02000", "No more rows.");
            return;
        }
        if (c->items != nout) {
            o4sql_status(r, -22, "07001", "FETCH INTO names a different number of variables than the SELECT has columns.");
            return;
        }
        c->at = o4sql_take_row(c->rows, c->at, c->items, r);
        ++c->next;
        r->rows = 1;
        return;
    }
    if (op != 'X' && op != 'O') {
        o4sql_status(r, -22, "42601", "The SQL call is damaged; precompile the program again.");
        return;
    }
    if (op == 'O' && o4sql_cursor(header + cursor_start, cursor_length)) {
        o4sql_status(r, -22, "24502", "The cursor is already open.");
        return;
    }
    /* The statement with each ? replaced by its value. */
    int n = 0, used = 0, quoted = 0;
    for (int i = 0; i < statement_length; ++i) {
        char ch = statement[i];
        if (ch == '\'') quoted = !quoted;
        if (ch != '?' || quoted) {
            if (n < O4SQL_TEXT_MAX) text[n++] = ch;
            continue;
        }
        if (used >= nin) {
            o4sql_status(r, -22, "07001", "The statement needs more host variables than it was given.");
            return;
        }
        const O4SqlIn *v = &in[used++];
        if (v->quote && n < O4SQL_TEXT_MAX) text[n++] = '\'';
        int last = v->length;
        if (v->quote)
            while (last > 0 && v->text[last - 1] == ' ') --last;
        for (int k = 0; k < last; ++k) {
            if (v->quote && v->text[k] == '\'' && n < O4SQL_TEXT_MAX) text[n++] = '\'';
            if (n < O4SQL_TEXT_MAX) text[n++] = v->text[k];
        }
        if (v->quote && n < O4SQL_TEXT_MAX) text[n++] = '\'';
    }
    if (n >= O4SQL_TEXT_MAX) {
        o4sql_status(r, -90, "54001", "The statement with its values is too long.");
        return;
    }
    text[n] = 0;
    long got = o4sql_kernel(text, n, result, (long)sizeof(result));
    if (got < 0) {
        result[sizeof(result) - 1] = 0;
        o4sql_status(r, (int)got, o4sql_state_of((int)-got), (const char *)result);
        return;
    }
    int items = (result[0] << 8) | result[1];
    long count = ((long)result[2] << 24) | ((long)result[3] << 16) | ((long)result[4] << 8) | result[5];
    int select = o4sql_upper_word(text, "SELECT");
    r->rows = select ? count : got;
    if (op == 'O') {
        O4SqlCursor *c = 0;
        for (int i = 0; i < O4SQL_CURSORS && !c; ++i)
            if (!o4sql_cursors[i].rows) c = &o4sql_cursors[i];
        if (!c || cursor_length >= (int)sizeof(c->name)) {
            o4sql_status(r, -28, "57011", "Too many cursors are open.");
            return;
        }
        size_t size = 6;
        long at_row = 6;
        for (long row = 0; row < count; ++row)
            for (int i = 0; i < items; ++i) at_row += 1 + result[at_row];
        size = (size_t)at_row;
        c->rows = malloc(size);
        if (!c->rows) {
            o4sql_status(r, -28, "57011", "No memory for the cursor's rows.");
            return;
        }
        memcpy(c->rows, result, size);
        memcpy(c->name, header + cursor_start, (size_t)cursor_length);
        c->name[cursor_length] = 0;
        c->items = items;
        c->count = count;
        c->next = 0;
        c->at = 6;
        return;
    }
    if (select && nout > 0) {
        if (count == 0) {
            o4sql_status(r, 100, "02000", "No row was found.");
            return;
        }
        if (count > 1) {
            o4sql_status(r, -22, "21000", "SELECT INTO found more than one row; use a cursor.");
            return;
        }
        if (items != nout) {
            o4sql_status(r, -22, "07001", "INTO names a different number of variables than the SELECT has columns.");
            return;
        }
        o4sql_take_row(result, 6, items, r);
        return;
    }
    if ((o4sql_upper_word(text, "UPDATE") || o4sql_upper_word(text, "DELETE")) && got == 0)
        o4sql_status(r, 100, "02000", "No row was changed.");
}

#endif
