/*
 * sqlpre: the Open400i SQL precompiler (2026-12-07).
 *
 *   sqlpre -l cobol|rpg -o OUT SOURCE
 *
 * Reads a COBOL (fixed form) or free-form RPG source with embedded SQL and
 * writes the same program with each EXEC SQL statement turned into a call
 * of the SQL run-time: CALL "O4SQL" in COBOL, the O4SQL statement of rpgc
 * in RPG. CRTSQLCBL and CRTSQLRPG run it as the first of three steps; the
 * second is cobc or rpgc on OUT, the third occ. README.md next to this file
 * describes the SQL a program can use.
 *
 * Each statement becomes one header text and a list of host variables:
 *
 *   op:nout:cursor:statement
 *
 * op is X (run the statement), O (open a cursor: run its SELECT and keep
 * the rows), F (fetch the next row of a cursor) or C (close it); nout is how
 * many of the host variables receive values (they come first); statement is
 * the SQL with each host variable replaced by ?. The SQLCODE, SQLSTATE,
 * SQLERRMC and SQLROWS variables come before the host variables; sqlpre
 * declares them. This file is Open400i's own code (MIT License).
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_VARS 64
#define MAX_CURSORS 16
#define MAX_TEXT 4096

enum { LANG_COBOL, LANG_RPG };

typedef struct {
    char op;              /* X, O, F, C; 0: nothing to run */
    int nout;
    char cursor[32];
    char text[MAX_TEXT];  /* the statement with ? for host variables */
    char vars[MAX_VARS][64];
    int nvars;
} Stmt;

typedef struct {
    char name[32];
    char text[MAX_TEXT];
    char vars[MAX_VARS][64];
    int nvars;
} Cursor;

static int lang;
static const char *source_name;
static Cursor cursors[MAX_CURSORS];
static int ncursors;
static int errors;

static void error_at(int line, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    printf("%s:%d: error: ", source_name, line);
    vprintf(format, ap);
    printf("\n");
    va_end(ap);
    ++errors;
}

static char *read_file(const char *path, long *length)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    long size = 0, cap = 4096;
    char *data = malloc((size_t)cap + 1);
    int c;
    while (data && (c = fgetc(f)) != EOF) {
        if (size == cap) {
            cap *= 2;
            data = realloc(data, (size_t)cap + 1);
            if (!data) break;
        }
        data[size++] = (char)c;
    }
    fclose(f);
    if (!data) return 0;
    data[size] = 0;
    *length = size;
    return data;
}

static int name_char(char c)
{
    if (isalnum((unsigned char)c) || c == '_' || c == '#' || c == '@' || c == '$') return 1;
    return lang == LANG_COBOL ? c == '-' : c == '.';
}

/* Whether `s` starts with the word `w` (case ignored, then not a name char). */
static int word_at(const char *s, const char *w)
{
    size_t n = strlen(w);
    for (size_t i = 0; i < n; ++i)
        if (toupper((unsigned char)s[i]) != w[i]) return 0;
    return !name_char(s[n]) && s[n] != '-';
}

/* The statement's words in upper case outside quotes, for finding keywords. */
static void upper_outside_quotes(const char *in, char *out)
{
    int quoted = 0;
    for (; *in; ++in, ++out) {
        if (*in == '\'') quoted = !quoted;
        *out = quoted ? *in : (char)toupper((unsigned char)*in);
    }
    *out = 0;
}

/* Position of the keyword (a whole word) outside quotes, or -1. */
static int find_word(const char *upper, const char *w, int from)
{
    int quoted = 0;
    size_t n = strlen(w);
    for (int i = 0; upper[i]; ++i) {
        if (upper[i] == '\'') quoted = !quoted;
        if (quoted || i < from) continue;
        if ((i == 0 || upper[i - 1] == ' ' || upper[i - 1] == ',' || upper[i - 1] == '(') &&
            strncmp(upper + i, w, n) == 0 && !name_char(upper[i + n]))
            return i;
    }
    return -1;
}

static int read_name(const char *s, char *out, int cap)
{
    int n = 0;
    while (name_char(s[n]) && n < cap - 1) {
        out[n] = (char)toupper((unsigned char)s[n]);
        ++n;
    }
    while (n > 0 && (out[n - 1] == '-' || out[n - 1] == '.')) --n;
    out[n] = 0;
    return n;
}

/* Turns one statement (blanks already folded) into s; 0 on an error. */
static int analyze(const char *sql, int line, Stmt *s)
{
    memset(s, 0, sizeof(*s));
    /* Host variables: :name outside quotes becomes ?. */
    char text[MAX_TEXT];
    int n = 0, quoted = 0;
    for (const char *p = sql; *p; ++p) {
        if (n >= MAX_TEXT - 2) {
            error_at(line, "the SQL statement is longer than %d characters", MAX_TEXT - 2);
            return 0;
        }
        if (*p == '\'') quoted = !quoted;
        if (!quoted && *p == ':' && (isalpha((unsigned char)p[1]) || p[1] == '_' || p[1] == '#' ||
                                     p[1] == '@' || p[1] == '$')) {
            if (s->nvars == MAX_VARS) {
                error_at(line, "more than %d host variables in one statement", MAX_VARS);
                return 0;
            }
            p += read_name(p + 1, s->vars[s->nvars++], 64);
            text[n++] = '?';
            continue;
        }
        text[n++] = *p;
    }
    text[n] = 0;
    while (n > 0 && (text[n - 1] == ' ' || text[n - 1] == ';')) text[--n] = 0;
    char upper[MAX_TEXT];
    upper_outside_quotes(text, upper);
    const char *t = upper;
    if (word_at(t, "INCLUDE") || word_at(t, "BEGIN DECLARE") || word_at(t, "END DECLARE")) return 1;
    if (word_at(t, "WHENEVER")) {
        error_at(line, "WHENEVER is not supported; test SQLCODE after the statement");
        return 0;
    }
    if (word_at(t, "DECLARE")) {
        char name[32];
        int at = 8;
        at += read_name(text + at, name, sizeof(name));
        int cur = find_word(upper, "CURSOR", 0), forw = find_word(upper, "FOR", 0);
        int sel = find_word(upper, "SELECT", 0);
        if (!name[0] || cur < 0 || forw < 0 || sel < 0 || sel < forw) {
            error_at(line, "DECLARE needs: DECLARE name CURSOR FOR SELECT ...");
            return 0;
        }
        if (find_word(upper, "INTO", sel) >= 0) {
            error_at(line, "a cursor's SELECT has no INTO; FETCH name INTO gets each row");
            return 0;
        }
        if (ncursors == MAX_CURSORS) {
            error_at(line, "more than %d cursors", MAX_CURSORS);
            return 0;
        }
        Cursor *c = &cursors[ncursors++];
        strcpy(c->name, name);
        strcpy(c->text, text + sel);
        memcpy(c->vars, s->vars, sizeof(c->vars));
        c->nvars = s->nvars;
        return 1;
    }
    if (word_at(t, "OPEN") || word_at(t, "CLOSE") || word_at(t, "FETCH")) {
        int open = word_at(t, "OPEN"), close = word_at(t, "CLOSE");
        int at = open ? 5 : close ? 6 : 6;
        if (!open && !close) {
            if (word_at(upper + at, "NEXT")) at += 5;
            if (word_at(upper + at, "FROM")) at += 5;
        }
        char name[32];
        read_name(text + at, name, sizeof(name));
        Cursor *c = 0;
        for (int i = 0; i < ncursors; ++i)
            if (strcmp(cursors[i].name, name) == 0) c = &cursors[i];
        if (!c) {
            error_at(line, "cursor %s is not declared (DECLARE %s CURSOR FOR ... comes first)",
                     name[0] ? name : "?", name[0] ? name : "name");
            return 0;
        }
        strcpy(s->cursor, c->name);
        if (open) {
            if (s->nvars) {
                error_at(line, "OPEN takes no host variables; the cursor's SELECT has them");
                return 0;
            }
            s->op = 'O';
            strcpy(s->text, c->text);
            memcpy(s->vars, c->vars, sizeof(s->vars));
            s->nvars = c->nvars;
        } else if (close) {
            s->op = 'C';
        } else {
            if (find_word(upper, "INTO", 0) < 0 || s->nvars == 0) {
                error_at(line, "FETCH needs INTO :variable, ...");
                return 0;
            }
            s->op = 'F';
            s->nout = s->nvars;
        }
        return 1;
    }
    s->op = 'X';
    if (word_at(t, "SELECT")) {
        int into = find_word(upper, "INTO", 0), from = find_word(upper, "FROM", 0);
        if (into < 0 || from < 0 || from < into) {
            error_at(line, "SELECT in a program needs INTO :variable, ... (one row) or a cursor");
            return 0;
        }
        for (int i = 0; i < into; ++i)
            if (text[i] == '?') {
                error_at(line, "host variables in the SELECT list are not supported");
                return 0;
            }
        for (int i = into; i < from; ++i)
            if (text[i] == '?') ++s->nout;
        if (s->nout == 0) {
            error_at(line, "INTO needs host variables (:name)");
            return 0;
        }
        /* The statement without its INTO clause. */
        memmove(text + into, text + from, strlen(text + from) + 1);
    }
    strcpy(s->text, text);
    return 1;
}

/* The header text: op:nout:cursor:statement. */
static void header(const Stmt *s, char *out, size_t cap)
{
    snprintf(out, cap, "%c:%d:%s:%s", s->op, s->nout, s->cursor, s->text);
}

/* Folds runs of blanks (and line ends) into one blank, outside quotes. */
static void fold(char *s)
{
    char *o = s;
    int quoted = 0, blank = 0;
    for (char *p = s; *p; ++p) {
        char c = *p == '\n' || *p == '\r' || *p == '\t' ? ' ' : *p;
        if (c == '\'') quoted = !quoted;
        if (!quoted && c == ' ') {
            blank = 1;
            continue;
        }
        if (blank && o != s) *o++ = ' ';
        blank = 0;
        *o++ = c;
    }
    *o = 0;
}

/* ---- COBOL --------------------------------------------------------- */

typedef struct {
    int first, last;      /* lines (from 0) the EXEC SQL ... END-EXEC covers */
    char prefix[80];      /* code before EXEC SQL on its line */
    char tail[80];        /* code after END-EXEC (such as the period) */
    int in_procedure;
    Stmt stmt;
} Block;

static void cobol_put(FILE *out, const char *line)
{
    fprintf(out, "%s\n", line);
}

/* Words from column 12, wrapped before column 73. */
static void cobol_words(FILE *out, const char *words[], int count)
{
    char line[128];
    int n = sprintf(line, "           ");
    for (int i = 0; i < count; ++i) {
        int w = (int)strlen(words[i]);
        if (n + 1 + w > 72 && n > 11) {
            line[n] = 0;
            cobol_put(out, line);
            n = sprintf(line, "               ");
        }
        if (n > 11 && line[n - 1] != ' ') line[n++] = ' ';
        memcpy(line + n, words[i], (size_t)w);
        n += w;
    }
    line[n] = 0;
    cobol_put(out, line);
}

/* A constant holding `text`, as quoted pieces joined with &. */
static void cobol_constant(FILE *out, int number, const char *text)
{
    char line[128];
    size_t length = strlen(text);
    sprintf(line, "       01  O4SQL-S%03d PIC X(%u) VALUE", number, (unsigned)(length ? length : 1));
    cobol_put(out, line);
    size_t at = 0;
    int first = 1;
    do {
        int n = sprintf(line, first ? "           \"" : "         & \"");
        int used = 0;
        while (at < length && used < 48) {
            if (text[at] == '"') line[n++] = '"';
            line[n++] = text[at++];
            ++used;
        }
        line[n++] = '"';
        if (at >= length) line[n++] = '.';
        line[n] = 0;
        cobol_put(out, line);
        first = 0;
    } while (at < length);
}

static void cobol_sqlca(FILE *out)
{
    cobol_put(out, "      * SQL status, declared by sqlpre (README: languages/sql)");
    cobol_put(out, "       01  SQLCODE            PIC S9(9).");
    cobol_put(out, "       01  SQLSTATE           PIC X(5).");
    cobol_put(out, "       01  SQLERRMC           PIC X(70).");
    cobol_put(out, "       01  SQLROWS            PIC 9(9).");
}

/* The content of a fixed-form line: columns 8-72 (empty for comments). */
static void cobol_area(const char *line, int length, char *out)
{
    int n = 0;
    if (length >= 7 && (line[6] == '*' || line[6] == '/')) {
        out[0] = 0;
        return;
    }
    for (int i = 7; i < length && i < 72; ++i) out[n++] = line[i];
    out[n] = 0;
}

static int find_upper(const char *s, const char *w)
{
    size_t n = strlen(w);
    for (int i = 0; s[i]; ++i) {
        size_t k = 0;
        while (k < n && toupper((unsigned char)s[i + k]) == w[k]) ++k;
        if (k == n) return i;
    }
    return -1;
}

static int precompile_cobol(char *src, FILE *out)
{
    /* Split into lines. */
    int nlines = 0, cap = 256;
    char **lines = malloc(sizeof(char *) * (size_t)cap);
    for (char *p = src; *p;) {
        if (nlines == cap) lines = realloc(lines, sizeof(char *) * (size_t)(cap *= 2));
        lines[nlines++] = p;
        char *e = strchr(p, '\n');
        if (!e) break;
        *e = 0;
        if (e > p && e[-1] == '\r') e[-1] = 0;
        p = e + 1;
    }
    Block *blocks = calloc((size_t)nlines + 1, sizeof(Block));
    int nblocks = 0, ws_line = -1, in_procedure = 0;
    char area[128], text[MAX_TEXT];
    for (int i = 0; i < nlines; ++i) {
        cobol_area(lines[i], (int)strlen(lines[i]), area);
        if (ws_line < 0 && find_upper(area, "WORKING-STORAGE SECTION") >= 0) ws_line = i;
        if (find_upper(area, "PROCEDURE DIVISION") >= 0) in_procedure = 1;
        int at = find_upper(area, "EXEC SQL");
        if (at < 0) continue;
        Block *b = &blocks[nblocks];
        b->first = i;
        b->in_procedure = in_procedure;
        snprintf(b->prefix, sizeof(b->prefix), "%.*s", at, area);
        text[0] = 0;
        const char *from = area + at + 8;
        int j = i, ended = 0;
        for (;;) {
            int end = find_upper(from, "END-EXEC");
            size_t have = strlen(text);
            if (end >= 0) {
                snprintf(text + have, sizeof(text) - have, " %.*s", end, from);
                snprintf(b->tail, sizeof(b->tail), "%s", from + end + 8);
                ended = 1;
                break;
            }
            snprintf(text + have, sizeof(text) - have, " %s", from);
            if (++j >= nlines) break;
            cobol_area(lines[j], (int)strlen(lines[j]), area);
            from = area;
        }
        if (!ended) {
            error_at(i + 1, "EXEC SQL without END-EXEC");
            break;
        }
        b->last = j;
        fold(text);
        if (analyze(text, i + 1, &b->stmt)) ++nblocks;
        i = j;
    }
    if (nblocks && ws_line < 0) error_at(1, "the program needs a WORKING-STORAGE SECTION for SQLCODE and the statements");
    if (errors) return 1;
    int next_block = 0, constant = 0;
    char head[MAX_TEXT + 64];
    for (int i = 0; i < nlines; ++i) {
        if (next_block < nblocks && blocks[next_block].first == i) {
            Block *b = &blocks[next_block++];
            for (int k = b->first; k <= b->last; ++k) {
                char comment[160];
                cobol_area(lines[k], (int)strlen(lines[k]), area);
                snprintf(comment, sizeof(comment), "      *%s", area);
                cobol_put(out, comment);
            }
            int blank_prefix = 1;
            for (const char *p = b->prefix; *p; ++p)
                if (*p != ' ') blank_prefix = 0;
            if (!blank_prefix) {
                char line[128];
                snprintf(line, sizeof(line), "       %s", b->prefix);
                cobol_put(out, line);
            }
            int period = strchr(b->tail, '.') != 0;
            if (b->stmt.op) {
                const char *words[MAX_VARS + 12];
                char name[32];
                int w = 0;
                sprintf(name, "O4SQL-S%03d", ++constant);
                words[w++] = "CALL \"O4SQL\" USING";
                words[w++] = "SQLCODE";
                words[w++] = "SQLSTATE";
                words[w++] = "SQLERRMC";
                words[w++] = "SQLROWS";
                words[w++] = name;
                for (int v = 0; v < b->stmt.nvars; ++v) words[w++] = b->stmt.vars[v];
                cobol_words(out, words, w);
                cobol_put(out, period ? "           END-CALL." : "           END-CALL");
            } else if (period && b->in_procedure) {
                cobol_put(out, "           CONTINUE.");
            }
            i = b->last;
            continue;
        }
        cobol_put(out, lines[i]);
        if (i == ws_line) {
            cobol_sqlca(out);
            int k = 0;
            for (int bi = 0; bi < nblocks; ++bi) {
                if (!blocks[bi].stmt.op) continue;
                header(&blocks[bi].stmt, head, sizeof(head));
                cobol_constant(out, ++k, head);
            }
        }
    }
    return 0;
}

/* ---- RPG ----------------------------------------------------------- */

static int precompile_rpg(const char *src, FILE *out)
{
    const char *p = src;
    int line = 1, at_statement = 1, declared = 0;
    char text[MAX_TEXT], head[MAX_TEXT + 64];
    /* **FREE stays the first line; the SQL status variables follow it. */
    if (strncmp(p, "**", 2) == 0) {
        while (*p && *p != '\n') fputc(*p++, out);
        if (*p == '\n') fputc(*p++, out);
        ++line;
    }
    fprintf(out, "dcl-s SQLCODE int(10); dcl-s SQLSTATE char(5); dcl-s SQLERRMC char(70); dcl-s SQLROWS int(10);\n");
    declared = 1;
    (void)declared;
    while (*p) {
        if (*p == '/' && p[1] == '/') {
            while (*p && *p != '\n') fputc(*p++, out);
            continue;
        }
        if (*p == '\'') {
            fputc(*p++, out);
            while (*p && *p != '\'' && *p != '\n') fputc(*p++, out);
            if (*p == '\'') fputc(*p++, out);
            continue;
        }
        if (*p == '\n') {
            ++line;
            fputc(*p++, out);
            continue;
        }
        if (at_statement && word_at(p, "EXEC")) {
            const char *q = p + 4;
            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') ++q;
            if (word_at(q, "SQL")) {
                int start_line = line, newlines = 0, n = 0, quoted = 0;
                q += 3;
                while (*q && (quoted || *q != ';')) {
                    if (*q == '\'') quoted = !quoted;
                    if (*q == '\n') ++newlines;
                    if (n < MAX_TEXT - 1) text[n++] = *q;
                    ++q;
                }
                text[n] = 0;
                if (*q != ';') {
                    error_at(start_line, "EXEC SQL without the ; that ends it");
                    return 1;
                }
                p = q + 1;
                fold(text);
                Stmt s;
                if (analyze(text, start_line, &s) && s.op) {
                    header(&s, head, sizeof(head));
                    fputs("O4SQL '", out);
                    for (const char *h = head; *h; ++h) {
                        if (*h == '\'') fputc('\'', out);
                        fputc(*h, out);
                    }
                    fputs("' : SQLCODE : SQLSTATE : SQLERRMC : SQLROWS", out);
                    for (int v = 0; v < s.nvars; ++v) fprintf(out, " : %s", s.vars[v]);
                    fputc(';', out);
                }
                for (int k = 0; k < newlines; ++k) fputc('\n', out);
                line += newlines;
                continue;
            }
        }
        if (*p == ';') at_statement = 1;
        else if (*p != ' ' && *p != '\t' && *p != '\r') at_statement = 0;
        fputc(*p++, out);
    }
    return errors ? 1 : 0;
}

int main(int argc, char **argv)
{
    const char *output = 0, *language = 0;
    source_name = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) language = argv[++i];
        else if (strncmp(argv[i], "-l", 2) == 0 && argv[i][2]) language = argv[i] + 2;
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) output = argv[++i];
        else source_name = argv[i];
    }
    if (!output || !language || !source_name ||
        (strcmp(language, "cobol") != 0 && strcmp(language, "rpg") != 0)) {
        printf("usage: sqlpre -l cobol|rpg (or -lcobol|-lrpg) -o OUT SOURCE\n");
        return 2;
    }
    lang = strcmp(language, "rpg") == 0 ? LANG_RPG : LANG_COBOL;
    long length = 0;
    char *src = read_file(source_name, &length);
    if (!src) {
        printf("sqlpre: cannot read %s\n", source_name);
        return 1;
    }
    FILE *out = fopen(output, "wb");
    if (!out) {
        printf("sqlpre: cannot write %s\n", output);
        return 1;
    }
    int status = lang == LANG_RPG ? precompile_rpg(src, out) : precompile_cobol(src, out);
    fclose(out);
    if (status == 0) printf("sqlpre: %s written\n", output);
    return status;
}
