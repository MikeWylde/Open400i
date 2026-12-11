/*
 * rpgc: the Open400i RPG compiler. It reads free-form RPG (**FREE) and
 * writes one C file that occ compiles and links with rpg/librpg.a
 * (rpgrt.c). The language is described in README.md next to this file; it is
 * an original subset written for Open400i, not a copy of any vendor's
 * compiler.
 *
 *   rpgc [-o OUT.c] [-n PROGRAM] SOURCE.rpgle
 *
 * Steps: tokens (lex), a tree of declarations and statements (parse), then
 * C (gen*). Every name is resolved and every expression typed while the C
 * is written. Numbers are scaled 64-bit integers (at most 18 digits);
 * character values are RpgStr views.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __OPEN400I__
#define SYS_RECORD_DESCRIBE 20
#endif

/* ------------------------------------------------------------------ */
/* Utilities                                                           */
/* ------------------------------------------------------------------ */

static const char *source_name = "source";
static int error_line;

static void fail(int line, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    printf("%s:%d: error: ", source_name, line ? line : error_line);
    vprintf(format, ap);
    printf("\n");
    va_end(ap);
    printf("rpgc: no program written.\n");
    exit(1);
}

static void *zalloc(size_t size)
{
    void *p = calloc(1, size);
    if (!p) {
        printf("rpgc: out of memory\n");
        exit(1);
    }
    return p;
}

static char *fmt(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(0, 0, format, ap);
    va_end(ap);
    char *s = zalloc((size_t)n + 1);
    va_start(ap, format);
    vsnprintf(s, (size_t)n + 1, format, ap);
    va_end(ap);
    return s;
}

static char *dup_n(const char *s, int n)
{
    char *d = zalloc((size_t)n + 1);
    memcpy(d, s, (size_t)n);
    return d;
}

typedef struct {
    char *data;
    int len, cap;
} Buf;

static void buf_put(Buf *b, const char *s)
{
    int n = (int)strlen(s);
    if (b->len + n + 1 > b->cap) {
        int cap = b->cap ? b->cap * 2 : 4096;
        while (cap < b->len + n + 1) cap *= 2;
        b->data = realloc(b->data, (size_t)cap);
        if (!b->data) fail(0, "out of memory");
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, (size_t)n + 1);
    b->len += n;
}

static void bprintf(Buf *b, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(0, 0, format, ap);
    va_end(ap);
    char *s = zalloc((size_t)n + 1);
    va_start(ap, format);
    vsnprintf(s, (size_t)n + 1, format, ap);
    va_end(ap);
    buf_put(b, s);
    free(s);
}

static int same(const char *a, const char *b)
{
    return strcmp(a, b) == 0;
}

/* ------------------------------------------------------------------ */
/* Tokens                                                              */
/* ------------------------------------------------------------------ */

enum { T_EOF, T_ID, T_SPEC, T_BIF, T_NUM, T_STR, T_OP, T_DATE };

typedef struct {
    int kind;
    char *s;   /* upper-cased name, number text, operator, or string bytes */
    int len;   /* string length */
    int line;
} Tok;

static Tok *toks;
static int ntoks, captoks;

static void add_tok(int kind, char *s, int len, int line)
{
    if (ntoks == captoks) {
        captoks = captoks ? captoks * 2 : 1024;
        toks = realloc(toks, sizeof(Tok) * (size_t)captoks);
        if (!toks) fail(line, "out of memory");
    }
    toks[ntoks].kind = kind;
    toks[ntoks].s = s;
    toks[ntoks].len = len;
    toks[ntoks].line = line;
    ++ntoks;
}

static int is_id_char(int c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '#' || c == '@' || c == '$';
}

static char *upper_n(const char *s, int n)
{
    char *d = dup_n(s, n);
    for (int i = 0; i < n; ++i)
        if (d[i] >= 'a' && d[i] <= 'z') d[i] = (char)(d[i] - 'a' + 'A');
    return d;
}

static const char *hyphen_words[] = {
    "DCL-S", "DCL-C", "DCL-DS", "END-DS", "DCL-F", "DCL-PROC", "END-PROC", "DCL-PI",
    "END-PI", "DCL-PR", "END-PR", "CTL-OPT", "ON-ERROR", "DCL-SUBF", "DCL-PARM", 0};

static const char *specials[] = {
    "ON", "OFF", "BLANK", "BLANKS", "ZERO", "ZEROS", "INLR", "N", "LOVAL", "HIVAL",
    "START", "END", "NULL", "OMIT", "INPUT", "OUTPUT", "UPDATE", "DELETE", "FREE",
    "SYS", "ISO", "JIS", "USA", "EUR", "YMD", "MDY", "DMY", "DAYS", "MONTHS", "YEARS", 0};

static int is_special(const char *name)
{
    for (int i = 0; specials[i]; ++i)
        if (same(name, specials[i])) return 1;
    if (name[0] == 'I' && name[1] == 'N' && name[2] >= '0' && name[2] <= '9' && name[3] >= '0' &&
        name[3] <= '9' && name[4] == 0)
        return 1;
    return 0;
}

static void lex(const char *src, int n)
{
    int line = 1, i = 0;
    /* **FREE on the first line is optional. */
    if (n >= 6 && src[0] == '*' && src[1] == '*') {
        char *w = upper_n(src + 2, 4);
        if (same(w, "FREE"))
            while (i < n && src[i] != '\n') ++i;
    }
    while (i < n) {
        char c = src[i];
        if (c == '\n') {
            ++line;
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f') {
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
            while (i < n && src[i] != '\n') ++i;
            continue;
        }
        if (c == '\'') {
            Buf b = {0};
            int quote = i;
            ++i;
            int len = 0;
            char one[2] = {0, 0};
            for (;;) {
                if (i >= n || src[i] == '\n') fail(line, "a character literal is not closed");
                if (src[i] == '\'') {
                    if (i + 1 < n && src[i + 1] == '\'') {
                        one[0] = '\'';
                        buf_put(&b, one);
                        ++len;
                        i += 2;
                        continue;
                    }
                    ++i;
                    break;
                }
                one[0] = src[i++];
                buf_put(&b, one);
                ++len;
            }
            /* D'yyyy-mm-dd': the D just before the quote makes a date literal */
            if (ntoks > 0 && toks[ntoks - 1].kind == T_ID && same(toks[ntoks - 1].s, "D") &&
                quote > 0 && (src[quote - 1] == 'D' || src[quote - 1] == 'd') &&
                (quote < 2 || !is_id_char(src[quote - 2]))) {
                --ntoks;
                add_tok(T_DATE, b.data ? b.data : dup_n("", 0), len, line);
                continue;
            }
            add_tok(T_STR, b.data ? b.data : dup_n("", 0), len, line);
            continue;
        }
        int prev_id = ntoks > 0 && (toks[ntoks - 1].kind == T_ID ||
                                    (toks[ntoks - 1].kind == T_OP && same(toks[ntoks - 1].s, ")")));
        if ((c >= '0' && c <= '9') ||
            (c == '.' && i + 1 < n && src[i + 1] >= '0' && src[i + 1] <= '9' && !prev_id)) {
            int start = i;
            while (i < n && src[i] >= '0' && src[i] <= '9') ++i;
            if (i < n && src[i] == '.' && i + 1 < n && src[i + 1] >= '0' && src[i + 1] <= '9') {
                ++i;
                while (i < n && src[i] >= '0' && src[i] <= '9') ++i;
            } else if (i < n && src[i] == '.' && !(i + 1 < n && is_id_char(src[i + 1]))) {
                ++i;
            }
            add_tok(T_NUM, dup_n(src + start, i - start), 0, line);
            continue;
        }
        if (is_id_char(c)) {
            int start = i;
            while (i < n && is_id_char(src[i])) ++i;
            /* dcl-s, end-proc and the other words with a hyphen */
            if (i < n && src[i] == '-' && i + 1 < n && is_id_char(src[i + 1])) {
                int j = i + 1;
                while (j < n && is_id_char(src[j])) ++j;
                char *w = upper_n(src + start, j - start);
                for (int k = 0; hyphen_words[k]; ++k)
                    if (same(w, hyphen_words[k])) {
                        i = j;
                        break;
                    }
            }
            add_tok(T_ID, upper_n(src + start, i - start), 0, line);
            continue;
        }
        if ((c == '*' || c == '%') && i + 1 < n &&
            ((src[i + 1] >= 'A' && src[i + 1] <= 'Z') || (src[i + 1] >= 'a' && src[i + 1] <= 'z'))) {
            int j = i + 1;
            while (j < n && is_id_char(src[j])) ++j;
            char *w = upper_n(src + i + 1, j - i - 1);
            if (c == '%') {
                add_tok(T_BIF, w, 0, line);
                i = j;
                continue;
            }
            if (is_special(w)) {
                add_tok(T_SPEC, w, 0, line);
                i = j;
                continue;
            }
        }
        static const char *two[] = {"**", "<=", ">=", "<>", "+=", "-=", "*=", "/=", 0};
        int matched = 0;
        for (int k = 0; two[k]; ++k)
            if (i + 1 < n && src[i] == two[k][0] && src[i + 1] == two[k][1]) {
                add_tok(T_OP, dup_n(two[k], 2), 0, line);
                i += 2;
                matched = 1;
                break;
            }
        if (matched) continue;
        if (strchr("+-*/=<>():;,.", c)) {
            add_tok(T_OP, dup_n(&src[i], 1), 0, line);
            ++i;
            continue;
        }
        fail(line, "unexpected character '%c'", c);
    }
    add_tok(T_EOF, "end of source", 0, line);
}

/* ------------------------------------------------------------------ */
/* Tree                                                                */
/* ------------------------------------------------------------------ */

enum { TY_NONE, TY_CHAR, TY_VARCHAR, TY_NUM, TY_IND, TY_DS };

typedef struct Ds Ds;
typedef struct Sym Sym;
typedef struct Proc Proc;
typedef struct File File;
typedef struct Expr Expr;
typedef struct Stmt Stmt;

typedef struct {
    int kind;
    int len;    /* characters, or digits */
    int scale;  /* decimal places */
    int dim;    /* array elements, 0 for a single value */
    Ds *ds;
    char store; /* numbers: 'P' packed, 'Z' zoned, 'I' binary (bytes in a data structure) */
    int ibytes; /* 'I': 1, 2, 4 or 8 */
    int inds;   /* a subfield: lives in its data structure's bytes */
    int date;   /* TY_CHAR(10) holding a DATE as yyyy-mm-dd */
} Type;

enum { SY_VAR, SY_CONST, SY_PROC, SY_FILE, SY_SUBR };

struct Sym {
    char *name;
    int kind;
    Type t;
    char *c;        /* C lvalue */
    Expr *inz;      /* INZ() value or the constant's value */
    int line;
    int byref;      /* parameter passed by reference */
    int isparam;
    int inz_set;
    Proc *proc;
    File *file;
    Stmt *body;     /* subroutine */
    int off;        /* subfield: byte offset in the data structure */
    Sym *dsfield;   /* unqualified subfield name: the subfield ... */
    char *dsbase;   /* ... and the data structure's C name */
    Sym *next;
};

struct Ds {
    char *name;
    char *cname;    /* C type name */
    Sym *fields;
    int qualified;
    int size;       /* bytes */
};

struct Proc {
    char *name;
    char *cname;
    char *extpgm;   /* DCL-PR ... EXTPGM: the program it calls */
    Type ret;
    Sym *params;    /* in order, linked by next */
    int nparams;
    Sym *locals;
    Stmt *body;
    int line;
};

#define MAX_FIELDS 16
struct File {
    char *name;
    char *ext;
    char *cname;
    int rcdlen, keylen, nfields;
    int nparts, part[8]; /* key fields (indexes into fname), in key order */
    char fname[MAX_FIELDS][11];
    char ftype[MAX_FIELDS];
    int flen[MAX_FIELDS], foff[MAX_FIELDS];
    Sym *fsym[MAX_FIELDS];
    int workstn; /* a display file (WORKSTN): EXFMT only */
};

enum { E_NUM, E_STR, E_NAME, E_FIELD, E_BIN, E_NOT, E_NEG, E_SPEC, E_BIF, E_DATE };

struct Expr {
    int kind;
    int line;
    char *s;        /* name, number text, string bytes, operator */
    int len;
    Expr *a, *b;
    Expr **args;
    int nargs;
    int paren;      /* name(...) written with parentheses */
};

enum {
    S_ASSIGN, S_IF, S_DOW, S_DOU, S_FOR, S_SELECT, S_ITER, S_LEAVE, S_RETURN, S_DSPLY,
    S_CALL, S_CLEAR, S_MONITOR, S_FILE, S_EXSR, S_LEAVESR, S_SQL, S_DUMP
};

struct Stmt {
    int kind;
    int line;
    Expr *a, *b, *c, *d;  /* target/condition/value; FOR: var, from, to, by */
    Expr **keys;
    int nkeys;
    int flag;             /* EVAL(H); FOR DOWNTO */
    char *op;             /* file operation or subroutine */
    char *file;
    Stmt *body, *els;     /* IF: els is the ELSEIF/ELSE part; SELECT: body is WHENs */
    Stmt *next;
};

static Sym *globals;
static Proc **procs;
static int nprocs;
static File **files;
static int nfiles;
static Stmt *main_body;
static Sym *main_params;
static int main_nparams;
static Sym *subrs;

/* ------------------------------------------------------------------ */
/* Parser                                                              */
/* ------------------------------------------------------------------ */

static int pos;

static Tok *peek(void)
{
    return &toks[pos];
}

static Tok *peek_at(int k)
{
    return pos + k < ntoks ? &toks[pos + k] : &toks[ntoks - 1];
}

static Tok *next_tok(void)
{
    Tok *t = &toks[pos];
    if (t->kind != T_EOF) ++pos;
    error_line = t->line;
    return t;
}

static int is_op(Tok *t, const char *op)
{
    return t->kind == T_OP && same(t->s, op);
}

static int is_word(Tok *t, const char *w)
{
    return t->kind == T_ID && same(t->s, w);
}

static int accept_op(const char *op)
{
    if (is_op(peek(), op)) {
        next_tok();
        return 1;
    }
    return 0;
}

static int accept_word(const char *w)
{
    if (is_word(peek(), w)) {
        next_tok();
        return 1;
    }
    return 0;
}

static const char *tok_text(Tok *t)
{
    if (t->kind == T_STR) return fmt("'%s'", t->s);
    if (t->kind == T_SPEC) return fmt("*%s", t->s);
    if (t->kind == T_BIF) return fmt("%%%s", t->s);
    return t->s;
}

static void expect_op(const char *op)
{
    if (!accept_op(op)) fail(peek()->line, "expected '%s' but found %s", op, tok_text(peek()));
}

static void expect_end(void)
{
    if (!accept_op(";")) fail(peek()->line, "expected ';' but found %s", tok_text(peek()));
}

static char *expect_name(void)
{
    Tok *t = peek();
    if (t->kind != T_ID) fail(t->line, "expected a name but found %s", tok_text(t));
    next_tok();
    return t->s;
}

static Expr *new_expr(int kind, int line)
{
    Expr *e = zalloc(sizeof(Expr));
    e->kind = kind;
    e->line = line;
    return e;
}

static Expr *parse_expr(void);

static void parse_args(Expr *e)
{
    /* after '(' : arguments separated by ':' until ')' */
    Expr *list[64];
    int n = 0;
    if (!is_op(peek(), ")")) {
        for (;;) {
            if (n == 64) fail(e->line, "too many arguments");
            list[n++] = parse_expr();
            if (!accept_op(":")) break;
        }
    }
    expect_op(")");
    e->args = zalloc(sizeof(Expr *) * (size_t)(n ? n : 1));
    memcpy(e->args, list, sizeof(Expr *) * (size_t)n);
    e->nargs = n;
    e->paren = 1;
}

static Expr *parse_primary(void)
{
    Tok *t = next_tok();
    Expr *e;
    switch (t->kind) {
    case T_NUM:
        e = new_expr(E_NUM, t->line);
        e->s = t->s;
        return e;
    case T_STR:
        e = new_expr(E_STR, t->line);
        e->s = t->s;
        e->len = t->len;
        return e;
    case T_DATE:
        e = new_expr(E_DATE, t->line);
        e->s = t->s;
        e->len = t->len;
        return e;
    case T_SPEC:
        e = new_expr(E_SPEC, t->line);
        e->s = t->s;
        return e;
    case T_BIF:
        e = new_expr(E_BIF, t->line);
        e->s = t->s;
        if (accept_op("(")) parse_args(e);
        return e;
    case T_ID:
        e = new_expr(E_NAME, t->line);
        e->s = t->s;
        if (accept_op("(")) parse_args(e);
        while (accept_op(".")) {
            Expr *f = new_expr(E_FIELD, t->line);
            f->a = e;
            f->s = expect_name();
            e = f;
            if (accept_op("(")) parse_args(e);
        }
        return e;
    case T_OP:
        if (same(t->s, "(")) {
            e = parse_expr();
            expect_op(")");
            return e;
        }
        break;
    }
    fail(t->line, "expected a value but found %s", tok_text(t));
    return 0;
}

static Expr *parse_unary(void)
{
    if (is_op(peek(), "-") || is_op(peek(), "+")) {
        Tok *t = next_tok();
        Expr *a = parse_unary();
        if (same(t->s, "+")) return a;
        Expr *e = new_expr(E_NEG, t->line);
        e->a = a;
        return e;
    }
    return parse_primary();
}

static Expr *binary(const char *op, Expr *a, Expr *b, int line)
{
    Expr *e = new_expr(E_BIN, line);
    e->s = (char *)op;
    e->a = a;
    e->b = b;
    return e;
}

static Expr *parse_power(void)
{
    Expr *a = parse_unary();
    if (is_op(peek(), "**")) {
        Tok *t = next_tok();
        return binary("**", a, parse_power(), t->line);
    }
    return a;
}

static Expr *parse_mul(void)
{
    Expr *a = parse_power();
    while (is_op(peek(), "*") || is_op(peek(), "/")) {
        Tok *t = next_tok();
        a = binary(t->s, a, parse_power(), t->line);
    }
    return a;
}

static Expr *parse_add(void)
{
    Expr *a = parse_mul();
    while (is_op(peek(), "+") || is_op(peek(), "-")) {
        Tok *t = next_tok();
        a = binary(t->s, a, parse_mul(), t->line);
    }
    return a;
}

static Expr *parse_cmp(void)
{
    Expr *a = parse_add();
    static const char *ops[] = {"=", "<>", "<", ">", "<=", ">=", 0};
    for (int k = 0; ops[k]; ++k)
        if (is_op(peek(), ops[k])) {
            Tok *t = next_tok();
            return binary(t->s, a, parse_add(), t->line);
        }
    return a;
}

static Expr *parse_not(void)
{
    if (is_word(peek(), "NOT")) {
        Tok *t = next_tok();
        Expr *e = new_expr(E_NOT, t->line);
        e->a = parse_not();
        return e;
    }
    return parse_cmp();
}

static Expr *parse_and(void)
{
    Expr *a = parse_not();
    while (is_word(peek(), "AND")) {
        Tok *t = next_tok();
        a = binary("AND", a, parse_not(), t->line);
    }
    return a;
}

static Expr *parse_expr(void)
{
    Expr *a = parse_and();
    while (is_word(peek(), "OR")) {
        Tok *t = next_tok();
        a = binary("OR", a, parse_and(), t->line);
    }
    return a;
}

/* ---- declarations ---- */

static Sym *find_in(Sym *list, const char *name)
{
    for (Sym *s = list; s; s = s->next)
        if (same(s->name, name)) return s;
    return 0;
}

static Sym *current_locals;  /* while parsing a procedure */
static Proc *current_proc;

static Sym *lookup(const char *name)
{
    Sym *s = 0;
    if (current_proc) {
        s = find_in(current_proc->params, name);
        if (!s) s = find_in(current_locals, name);
    }
    if (!s) s = find_in(globals, name);
    return s;
}

static long const_int(Expr *e)
{
    if (e->kind == E_NUM) return strtol(e->s, 0, 10);
    if (e->kind == E_NAME && !e->paren) {
        Sym *s = lookup(e->s);
        if (s && s->kind == SY_CONST) return const_int(s->inz);
    }
    fail(e->line, "a whole number is needed here");
    return 0;
}

static int paren_int(void)
{
    expect_op("(");
    int v = (int)const_int(parse_expr());
    expect_op(")");
    return v;
}

static Ds *find_ds(const char *name, int line)
{
    Sym *s = lookup(name);
    if (!s || s->kind != SY_VAR || s->t.kind != TY_DS) fail(line, "%s is not a data structure", name);
    return s->t.ds;
}

/* The type part of a declaration: CHAR(10), PACKED(7:2), ... */
static int parse_type(Type *t)
{
    Tok *k = peek();
    if (k->kind != T_ID) return 0;
    const char *w = k->s;
    memset(t, 0, sizeof(*t));
    if (same(w, "CHAR") || same(w, "VARCHAR")) {
        next_tok();
        t->kind = same(w, "CHAR") ? TY_CHAR : TY_VARCHAR;
        t->len = paren_int();
        if (t->len < 1 || t->len > 32767) fail(k->line, "length %d is not between 1 and 32767", t->len);
        return 1;
    }
    if (same(w, "PACKED") || same(w, "ZONED") || same(w, "BINDEC")) {
        next_tok();
        expect_op("(");
        t->kind = TY_NUM;
        t->len = (int)const_int(parse_expr());
        if (accept_op(":")) t->scale = (int)const_int(parse_expr());
        expect_op(")");
        if (t->len < 1 || t->len > 18)
            fail(k->line, "Open400i RPG numbers have 1 to 18 digits, not %d", t->len);
        if (t->scale < 0 || t->scale > t->len)
            fail(k->line, "%d decimal places do not fit in %d digits", t->scale, t->len);
        t->store = same(w, "PACKED") ? 'P' : 'Z';
        return 1;
    }
    if (same(w, "INT") || same(w, "UNS")) {
        next_tok();
        int bits = paren_int();
        t->kind = TY_NUM;
        if (bits == 3) t->len = 3;
        else if (bits == 5) t->len = 5;
        else if (bits == 10) t->len = 10;
        else if (bits == 20) t->len = 19;
        else fail(k->line, "INT and UNS take 3, 5, 10 or 20");
        t->store = 'I';
        t->ibytes = bits == 3 ? 1 : bits == 5 ? 2 : bits == 10 ? 4 : 8;
        return 1;
    }
    if (same(w, "IND")) {
        next_tok();
        t->kind = TY_IND;
        return 1;
    }
    if (same(w, "DATE")) {
        next_tok();
        if (accept_op("(")) {
            Tok *f = next_tok();
            if (f->kind != T_SPEC || !same(f->s, "ISO"))
                fail(k->line, "a DATE is kept as *ISO (yyyy-mm-dd); give other formats to %%CHAR and %%DATE");
            expect_op(")");
        }
        t->kind = TY_CHAR;
        t->len = 10;
        t->date = 1;
        return 1;
    }
    if (same(w, "TIME") || same(w, "TIMESTAMP")) {
        next_tok();
        t->kind = TY_CHAR;
        t->len = same(w, "DATE") ? 10 : same(w, "TIME") ? 8 : 19;
        return 1;
    }
    if (same(w, "LIKE")) {
        next_tok();
        expect_op("(");
        Tok *n = next_tok();
        Sym *s = n->kind == T_ID ? lookup(n->s) : 0;
        if (!s || s->kind != SY_VAR) fail(n->line, "LIKE needs a variable declared earlier");
        *t = s->t;
        t->dim = 0;
        expect_op(")");
        return 1;
    }
    if (same(w, "LIKEDS")) {
        next_tok();
        expect_op("(");
        char *n = expect_name();
        t->kind = TY_DS;
        t->ds = find_ds(n, k->line);
        expect_op(")");
        return 1;
    }
    return 0;
}

typedef struct {
    Expr *inz;
    int inz_set;
    int dim;
    int byref_off;   /* VALUE or CONST */
    int qualified;
    char *extfile;
    int keyed;
    int workstn;
    Type likeds;
    int has_likeds;
    int pos;          /* POS(n) */
    char *overlay;    /* OVERLAY(name[:pos]) */
    int overlay_pos;
    int len;          /* LEN(n) of a data structure */
    char *extpgm;     /* EXTPGM('NAME'), or "" for EXTPGM alone */
} Keywords;

static void skip_parens(void)
{
    if (!accept_op("(")) return;
    int depth = 1;
    while (depth > 0) {
        Tok *t = next_tok();
        if (t->kind == T_EOF) fail(t->line, "missing ')'");
        if (is_op(t, "(")) ++depth;
        if (is_op(t, ")")) --depth;
    }
}

static void parse_keywords(Keywords *kw, int line)
{
    memset(kw, 0, sizeof(*kw));
    while (!is_op(peek(), ";")) {
        Tok *t = next_tok();
        if (t->kind != T_ID) fail(t->line, "unexpected %s in a declaration", tok_text(t));
        const char *w = t->s;
        if (same(w, "INZ")) {
            kw->inz_set = 1;
            if (accept_op("(")) {
                kw->inz = parse_expr();
                expect_op(")");
            }
        } else if (same(w, "DIM")) {
            kw->dim = paren_int();
            if (kw->dim < 1 || kw->dim > 32767) fail(t->line, "DIM must be 1 to 32767");
        } else if (same(w, "VALUE") || same(w, "CONST")) {
            kw->byref_off = 1;
        } else if (same(w, "POS")) {
            kw->pos = paren_int();
            if (kw->pos < 1) fail(t->line, "POS starts at 1");
        } else if (same(w, "LEN")) {
            kw->len = paren_int();
            if (kw->len < 1 || kw->len > 65535) fail(t->line, "LEN must be 1 to 65535");
        } else if (same(w, "OVERLAY")) {
            expect_op("(");
            kw->overlay = expect_name();
            kw->overlay_pos = 1;
            if (accept_op(":")) {
                if (peek()->kind == T_SPEC) fail(t->line, "OVERLAY(name:*NEXT) is not supported; give a position");
                kw->overlay_pos = (int)const_int(parse_expr());
                if (kw->overlay_pos < 1) fail(t->line, "an OVERLAY position starts at 1");
            }
            expect_op(")");
        } else if (same(w, "EXTPGM")) {
            kw->extpgm = "";
            if (accept_op("(")) {
                Tok *s = next_tok();
                if (s->kind != T_STR || s->len < 1 || s->len > 10)
                    fail(s->line, "EXTPGM needs a program name of 1 to 10 characters in quotes");
                kw->extpgm = upper_n(s->s, s->len);
                expect_op(")");
            }
        } else if (same(w, "QUALIFIED")) {
            kw->qualified = 1;
        } else if (same(w, "KEYED")) {
            kw->keyed = 1;
        } else if (same(w, "WORKSTN")) {
            kw->workstn = 1;
        } else if (same(w, "DISK")) {
            /* the default */
        } else if (same(w, "EXTFILE")) {
            expect_op("(");
            Tok *s = next_tok();
            if (s->kind != T_STR) fail(s->line, "EXTFILE needs a name in quotes, such as 'DEMO/ITEMS'");
            kw->extfile = upper_n(s->s, s->len);
            expect_op(")");
        } else if (same(w, "LIKEDS")) {
            expect_op("(");
            char *n = expect_name();
            kw->likeds.kind = TY_DS;
            kw->likeds.ds = find_ds(n, t->line);
            kw->has_likeds = 1;
            expect_op(")");
        } else if (same(w, "STATIC") || same(w, "TEMPLATE") || same(w, "EXPORT") ||
                   same(w, "USAGE") || same(w, "EXTPROC") ||
                   same(w, "OPTIONS") || same(w, "RENAME") || same(w, "PREFIX")) {
            if (same(w, "OPTIONS") || same(w, "RENAME") || same(w, "PREFIX"))
                fail(t->line, "keyword %s is not supported by Open400i RPG", w);
            skip_parens();
        } else {
            fail(t->line, "keyword %s is not supported by Open400i RPG", w);
        }
    }
    (void)line;
}

static Sym *new_sym(const char *name, int kind, int line)
{
    Sym *s = zalloc(sizeof(Sym));
    s->name = (char *)name;
    s->kind = kind;
    s->line = line;
    return s;
}

static void check_new(const char *name, int line)
{
    Sym *s = 0;
    if (current_proc) {
        s = find_in(current_proc->params, name);
        if (!s) s = find_in(current_locals, name);
    } else {
        s = find_in(globals, name);
    }
    if (s) fail(line, "%s is already declared (line %d)", name, s->line);
}

static void add_sym(Sym *s)
{
    check_new(s->name, s->line);
    Sym **list = current_proc ? &current_locals : &globals;
    /* keep declaration order */
    while (*list) list = &(*list)->next;
    *list = s;
}

static char *mangle(const char *prefix, const char *name)
{
    Buf b = {0};
    buf_put(&b, prefix);
    char one[2] = {0, 0};
    for (const char *p = name; *p; ++p) {
        if (*p == '#') buf_put(&b, "_N");
        else if (*p == '@') buf_put(&b, "_A");
        else if (*p == '$') buf_put(&b, "_D");
        else {
            one[0] = *p;
            buf_put(&b, one);
        }
    }
    return b.data;
}

static void parse_dcl_s(void)
{
    Tok *n = next_tok();
    if (n->kind != T_ID) fail(n->line, "DCL-S needs a name");
    Sym *s = new_sym(n->s, SY_VAR, n->line);
    if (!parse_type(&s->t)) fail(n->line, "DCL-S %s needs a type such as CHAR(10) or PACKED(7:2)", n->s);
    Keywords kw;
    parse_keywords(&kw, n->line);
    s->t.dim = kw.dim;
    s->inz = kw.inz;
    s->inz_set = kw.inz_set;
    s->c = mangle("v_", s->name);
    expect_end();
    add_sym(s);
}

static void parse_dcl_c(void)
{
    Tok *n = next_tok();
    if (n->kind != T_ID) fail(n->line, "DCL-C needs a name");
    Sym *s = new_sym(n->s, SY_CONST, n->line);
    if (accept_word("CONST")) {
        expect_op("(");
        s->inz = parse_expr();
        expect_op(")");
    } else {
        s->inz = parse_expr();
    }
    expect_end();
    add_sym(s);
}

/* Bytes one element of a subfield takes in its data structure. */
static int field_bytes(Type t)
{
    switch (t.kind) {
    case TY_CHAR: return t.len;
    case TY_IND: return 1;
    case TY_NUM: return t.store == 'P' ? t.len / 2 + 1 : t.store == 'I' ? t.ibytes : t.len;
    }
    return 0;
}

static void parse_dcl_ds(void)
{
    Tok *n = next_tok();
    if (n->kind != T_ID) fail(n->line, "DCL-DS needs a name");
    Sym *s = new_sym(n->s, SY_VAR, n->line);
    Keywords kw;
    parse_keywords(&kw, n->line);
    expect_end();
    s->t.kind = TY_DS;
    s->t.dim = kw.dim;
    s->c = mangle("v_", s->name);
    s->inz_set = kw.inz_set;
    if (kw.has_likeds) {
        s->t.ds = kw.likeds.ds;
        add_sym(s);
        return;
    }
    Ds *ds = zalloc(sizeof(Ds));
    ds->name = s->name;
    ds->cname = mangle(current_proc ? fmt("ds_%s_", current_proc->name) : "ds_", s->name);
    ds->qualified = kw.qualified || kw.dim > 0;
    s->t.ds = ds;
    Sym **tail = &ds->fields;
    int next_off = 0;
    while (!is_word(peek(), "END-DS")) {
        if (peek()->kind == T_EOF) fail(n->line, "DCL-DS %s has no END-DS", s->name);
        accept_word("DCL-SUBF");
        Tok *f = next_tok();
        if (f->kind != T_ID) fail(f->line, "expected a subfield name, found %s", tok_text(f));
        Sym *fs = new_sym(f->s, SY_VAR, f->line);
        if (!parse_type(&fs->t)) fail(f->line, "subfield %s needs a type", f->s);
        if (fs->t.kind == TY_DS) fail(f->line, "a data structure inside a data structure is not supported");
        if (fs->t.kind == TY_VARCHAR) fail(f->line, "VARCHAR subfields are not supported; use CHAR");
        Keywords fk;
        parse_keywords(&fk, f->line);
        fs->t.dim = fk.dim;
        fs->t.inds = 1;
        fs->inz = fk.inz;
        fs->inz_set = fk.inz_set;
        fs->c = mangle("v_", fs->name);
        if (find_in(ds->fields, fs->name)) fail(f->line, "subfield %s appears twice", fs->name);
        int bytes = field_bytes(fs->t) * (fs->t.dim ? fs->t.dim : 1);
        if (fk.overlay) {
            if (fk.pos) fail(f->line, "a subfield takes POS or OVERLAY, not both");
            if (same(fk.overlay, s->name)) {
                fs->off = fk.overlay_pos - 1;
            } else {
                Sym *under = find_in(ds->fields, fk.overlay);
                if (!under) fail(f->line, "OVERLAY(%s): no earlier subfield of that name", fk.overlay);
                fs->off = under->off + fk.overlay_pos - 1;
                int under_bytes = field_bytes(under->t) * (under->t.dim ? under->t.dim : 1);
                if (fk.overlay_pos - 1 + bytes > under_bytes)
                    fail(f->line, "%s does not fit inside %s", fs->name, under->name);
            }
        } else if (fk.pos) {
            fs->off = fk.pos - 1;
            next_off = fs->off + bytes;
        } else {
            fs->off = next_off;
            next_off += bytes;
        }
        if (fs->off + bytes > ds->size) ds->size = fs->off + bytes;
        expect_end();
        *tail = fs;
        tail = &fs->next;
    }
    next_tok();
    accept_op(";");
    if (kw.len) {
        if (kw.len < ds->size) fail(n->line, "LEN(%d) is shorter than the subfields (%d bytes)", kw.len, ds->size);
        ds->size = kw.len;
    }
    if (ds->size == 0) fail(n->line, "data structure %s has no subfields", s->name);
    add_sym(s);
    if (!ds->qualified) {
        /* subfields of an unqualified data structure are plain names too */
        for (Sym *f = ds->fields; f; f = f->next) {
            Sym *alias = new_sym(f->name, SY_VAR, f->line);
            alias->t = f->t;
            alias->c = f->c;
            alias->dsfield = f;
            alias->dsbase = s->c;
            alias->inz_set = -1; /* initialized with the data structure */
            add_sym(alias);
        }
    }
}

static int describe_file(const char *name, unsigned char *out, int capacity);
static int display_file_text(const char *name, char *out, int capacity);

/*
 * DCL-F name WORKSTN EXTFILE('LIB/NAME') (2026-12-09): an Open400i display
 * file (the screen objects SNDRCVF shows). Its IN and OUT fields become
 * variables, CHAR(n) for An and a whole number of n digits for Sn, as the
 * fields of a record file do. EXFMT name shows it (MI call 32).
 */
static void parse_workstn(File *f, Tok *n)
{
    static char text[2048];
    int length = display_file_text(f->ext, text, (int)sizeof(text) - 1);
    if (length == -2) fail(n->line, "display file %s does not exist", f->ext);
    if (length == -13) fail(n->line, "not authorized to display file %s", f->ext);
    if (length < 0) fail(n->line, "cannot read display file %s (code %d)", f->ext, length);
    text[length] = 0;
    for (char *line = text; *line;) {
        char *end = line;
        while (*end && *end != ';' && *end != '\n') ++end;
        char saved = *end;
        *end = 0;
        /* The first words: kind, name, row, col, An|Sn (IN, OUT), or
         * SFL row rows lib/file SELECT opt key. */
        char words[7][16];
        int count = 0;
        for (char *p = line; *p && count < 7;) {
            while (*p == ' ') ++p;
            if (!*p) break;
            int w = 0;
            while (*p && *p != ' ') {
                if (w < 15) words[count][w++] = *p;
                ++p;
            }
            words[count++][w] = 0;
        }
        /* Up to two variables to declare from this line. */
        char *names[2] = {0, 0};
        char types[2] = {0, 0};
        int widths[2] = {0, 0};
        if (count >= 5 && (same(words[0], "IN") || same(words[0], "OUT"))) {
            names[0] = upper_n(words[1], (int)strlen(words[1]));
            widths[0] = atoi(words[4] + 1);
            types[0] = words[4][0] == 'a' ? 'A' : words[4][0] == 's' ? 'S' : words[4][0];
        } else if (count == 7 && same(words[0], "SFL") && same(words[4], "SELECT")) {
            /* The option (CHAR(1)) and the key: the list file's first field. */
            names[0] = upper_n(words[5], (int)strlen(words[5]));
            types[0] = 'A';
            widths[0] = 1;
            unsigned char desc[8 + 16 * MAX_FIELDS];
            char *list = upper_n(words[3], (int)strlen(words[3]));
            int got = describe_file(list, desc, (int)sizeof(desc));
            if (got < 0) fail(n->line, "the list file %s of display file %s cannot be described (code %d)", list, f->ext, got);
            names[1] = upper_n(words[6], (int)strlen(words[6]));
            if (got > 0) {
                types[1] = desc[8 + 10] == 'S' ? 'S' : 'A';
                widths[1] = desc[8 + 11];
            } else {
                types[1] = 'A';
                widths[1] = ((desc[0] << 8) | desc[1]) < 32 ? ((desc[0] << 8) | desc[1]) : 32;
            }
            if (types[1] == 'A' && widths[1] > 32) widths[1] = 32;
        }
        for (int v = 0; v < 2 && names[v]; ++v) {
            char *uname = names[v];
            int width = widths[v];
            char ftype = types[v];
            int known = 0;
            for (int i = 0; i < f->nfields; ++i)
                if (same(f->fname[i], uname)) known = 1;
            if (!known) {
                if (f->nfields == MAX_FIELDS) fail(n->line, "display file %s has more than %d fields", f->ext, MAX_FIELDS);
                if (strlen(uname) > 10 || (ftype != 'A' && ftype != 'S') || width < 1)
                    fail(n->line, "display file %s has a field this compiler cannot use: %s", f->ext, line);
                int i = f->nfields++;
                strcpy(f->fname[i], uname);
                f->ftype[i] = ftype;
                f->flen[i] = width;
                Sym *s = new_sym(f->fname[i], SY_VAR, n->line);
                s->t.kind = ftype == 'S' ? TY_NUM : TY_CHAR;
                s->t.len = width;
                s->c = mangle("v_", s->name);
                Sym *old = find_in(globals, s->name);
                if (old) {
                    if (old->kind != SY_VAR || old->t.kind != s->t.kind || old->t.len != s->t.len ||
                        old->t.scale != 0 || old->t.dim)
                        fail(n->line, "field %s of %s does not match the earlier declaration (line %d)",
                             s->name, f->ext, old->line);
                    f->fsym[i] = old;
                } else {
                    add_sym(s);
                    f->fsym[i] = s;
                }
            }
        }
        *end = saved;
        line = *end ? end + 1 : end;
    }
    if (f->nfields == 0) fail(n->line, "display file %s has no IN or OUT fields", f->ext);
}

static void parse_dcl_f(void)
{
    Tok *n = next_tok();
    if (n->kind != T_ID) fail(n->line, "DCL-F needs a name");
    if (current_proc) fail(n->line, "DCL-F inside a procedure is not supported");
    Keywords kw;
    parse_keywords(&kw, n->line);
    expect_end();
    File *f = zalloc(sizeof(File));
    f->name = n->s;
    f->cname = mangle("f_", n->s);
    if (!kw.extfile || !strchr(kw.extfile, '/'))
        fail(n->line, kw.workstn ? "DCL-F %s WORKSTN needs EXTFILE('LIBRARY/NAME') naming a display file"
                                 : "DCL-F %s needs EXTFILE('LIBRARY/FILE') naming an Open400i record file", n->s);
    f->ext = kw.extfile;
    if (kw.workstn) {
        f->workstn = 1;
        parse_workstn(f, n);
        Sym *fs = new_sym(n->s, SY_FILE, n->line);
        fs->file = f;
        fs->name = fmt("%s", n->s);
        files = realloc(files, sizeof(File *) * (size_t)(nfiles + 1));
        files[nfiles++] = f;
        return;
    }
    unsigned char desc[8 + 16 * MAX_FIELDS];
    int count = describe_file(f->ext, desc, (int)sizeof(desc));
    if (count == -2) fail(n->line, "record file %s does not exist", f->ext);
    if (count == -13) fail(n->line, "not authorized to record file %s", f->ext);
    if (count < 0) fail(n->line, "cannot describe %s (code %d); is it a record file?", f->ext, count);
    if (count == 0)
        fail(n->line, "record file %s has no fields; create it with CRTPF ... FIELDS()", f->ext);
    f->rcdlen = (desc[0] << 8) | desc[1];
    int keylen = (desc[2] << 8) | desc[3];
    f->nfields = count;
    for (int i = 0; i < count; ++i) {
        unsigned char *e = desc + 8 + 16 * i;
        int len = 10;
        while (len > 0 && e[len - 1] == ' ') --len;
        memcpy(f->fname[i], e, (size_t)len);
        f->fname[i][len] = 0;
        f->ftype[i] = (char)e[10];
        f->flen[i] = e[11];
        f->foff[i] = (e[12] << 8) | e[13];
        Sym *s = new_sym(dup_n(f->fname[i], len), SY_VAR, n->line);
        if (f->ftype[i] == 'S') {
            s->t.kind = TY_NUM;
            s->t.len = f->flen[i];
            s->t.scale = e[14] <= f->flen[i] ? e[14] : 0; /* decimal places (2026-12-10) */
        } else {
            s->t.kind = TY_CHAR;
            s->t.len = f->flen[i];
            s->t.date = f->ftype[i] == 'L' && f->flen[i] == 10;
        }
        s->c = mangle("v_", s->name);
        Sym *old = find_in(globals, s->name);
        if (old) {
            if (old->kind != SY_VAR || old->t.kind != s->t.kind || old->t.len != s->t.len ||
                old->t.date != s->t.date ||
                old->t.scale != s->t.scale || old->t.dim)
                fail(n->line, "field %s of %s does not match the earlier declaration (line %d)",
                     s->name, f->ext, old->line);
            f->fsym[i] = old;
        } else {
            add_sym(s);
            f->fsym[i] = s;
        }
    }
    /* The key: the fields' places in it (flags bit 1 or 2), or else the
     * fields within the leading key-length bytes (older files). */
    if (desc[4] & 6) {
        for (int place = 1; place <= 8; ++place)
            for (int i = 0; i < count; ++i)
                if ((desc[8 + 16 * i + 15] & 0x7F) == place) f->part[f->nparts++] = i;
    } else {
        for (int i = 0; i < count && f->foff[i] < keylen && f->nparts < 8; ++i) f->part[f->nparts++] = i;
    }
    for (int k = 0; k < f->nparts; ++k) f->keylen += f->flen[f->part[k]];
    if (kw.keyed && f->keylen == 0) fail(n->line, "KEYED, but %s has no key field", f->ext);
    Sym *fs = new_sym(n->s, SY_FILE, n->line);
    fs->file = f;
    fs->name = fmt("%s", n->s);
    /* files have their own name space for %EOF/%FOUND and file operations */
    files = realloc(files, sizeof(File *) * (size_t)(nfiles + 1));
    files[nfiles++] = f;
}

static File *find_file(const char *name)
{
    for (int i = 0; i < nfiles; ++i)
        if (same(files[i]->name, name)) return files[i];
    return 0;
}

/* DCL-PI: the parameters of the program (outside a procedure) or of a procedure. */
static void parse_dcl_pi(Proc *p)
{
    Tok *n = next_tok();
    if (n->kind != T_ID && !(n->kind == T_SPEC && same(n->s, "N")))
        fail(n->line, "DCL-PI needs *N or a name");
    Type ret;
    memset(&ret, 0, sizeof(ret));
    if (parse_type(&ret)) {
        if (!p) fail(n->line, "the program's DCL-PI cannot have a return type");
        if (ret.kind == TY_DS) fail(n->line, "returning a data structure is not supported");
        p->ret = ret;
    }
    Keywords kw;
    parse_keywords(&kw, n->line);
    expect_end();
    Sym *list = 0, **tail = &list;
    int count = 0;
    while (!is_word(peek(), "END-PI")) {
        if (peek()->kind == T_EOF) fail(n->line, "DCL-PI has no END-PI");
        accept_word("DCL-PARM");
        Tok *pn = next_tok();
        if (pn->kind != T_ID) fail(pn->line, "expected a parameter name, found %s", tok_text(pn));
        Sym *s = new_sym(pn->s, SY_VAR, pn->line);
        if (!parse_type(&s->t)) fail(pn->line, "parameter %s needs a type", pn->s);
        Keywords pk;
        parse_keywords(&pk, pn->line);
        if (pk.dim) fail(pn->line, "array parameters are not supported");
        s->isparam = 1;
        s->byref = p ? !pk.byref_off : 0;
        if (s->t.kind == TY_DS && !s->byref) fail(pn->line, "a data structure parameter must be passed by reference");
        if (find_in(list, s->name)) fail(pn->line, "parameter %s appears twice", s->name);
        s->c = mangle("v_", s->name);
        if (s->byref && s->t.kind != TY_CHAR) s->c = fmt("(*%s)", s->c);
        expect_end();
        *tail = s;
        tail = &s->next;
        ++count;
    }
    next_tok();
    accept_op(";");
    if (p) {
        if (p->params) fail(n->line, "procedure %s has two DCL-PI", p->name);
        p->params = list;
        p->nparams = count;
    } else {
        if (main_params) fail(n->line, "the program has two DCL-PI");
        if (count > 4) fail(n->line, "a program takes at most 4 parameters");
        for (Sym *s = list; s; s = s->next) {
            if (s->t.kind == TY_DS || s->t.kind == TY_IND)
                fail(s->line, "program parameters are CHAR, VARCHAR or numbers");
        }
        main_params = list;
        main_nparams = count;
        /* they are global variables of the program */
        Sym *copy = list;
        while (copy) {
            Sym *nextp = copy->next;
            Sym *g = new_sym(copy->name, SY_VAR, copy->line);
            g->t = copy->t;
            g->c = copy->c;
            g->inz_set = -1;
            add_sym(g);
            copy = nextp;
        }
    }
}

static void skip_dcl_pr(void)
{
    Tok *n = next_tok();
    int save = pos;
    Keywords kw;
    if (n->kind == T_ID) {
        int ok = 1;
        while (!is_op(peek(), ";") && peek()->kind != T_EOF) {
            if (is_word(peek(), "EXTPGM")) {
                ok = 2;
                break;
            }
            next_tok();
        }
        pos = save;
        if (ok == 2) {
            /* a prototype for calling a program: its parameters, as in DCL-PI */
            Type ret;
            if (parse_type(&ret)) fail(n->line, "a program returns no value; give its parameters only");
            parse_keywords(&kw, n->line);
            expect_end();
            Proc *p = zalloc(sizeof(Proc));
            p->name = n->s;
            p->cname = mangle("x_", n->s);
            p->line = n->line;
            p->extpgm = kw.extpgm[0] ? kw.extpgm : n->s;
            if (strlen(p->extpgm) > 10) fail(n->line, "a program name has at most 10 characters");
            Sym *list = 0, **tail = &list;
            while (!is_word(peek(), "END-PR")) {
                if (peek()->kind == T_EOF) fail(n->line, "DCL-PR has no END-PR");
                accept_word("DCL-PARM");
                Tok *pn = next_tok();
                if (pn->kind != T_ID) fail(pn->line, "expected a parameter name, found %s", tok_text(pn));
                Sym *s = new_sym(pn->s, SY_VAR, pn->line);
                if (!parse_type(&s->t)) fail(pn->line, "parameter %s needs a type", pn->s);
                Keywords pk;
                parse_keywords(&pk, pn->line);
                if (pk.dim) fail(pn->line, "array parameters are not supported");
                if (s->t.kind == TY_DS || s->t.kind == TY_IND)
                    fail(pn->line, "a program parameter is CHAR, VARCHAR, DATE or a number");
                if ((s->t.kind == TY_CHAR || s->t.kind == TY_VARCHAR) && s->t.len > 32)
                    fail(pn->line, "a program parameter holds at most 32 characters");
                s->byref = !pk.byref_off;
                expect_end();
                *tail = s;
                tail = &s->next;
                if (++p->nparams > 4) fail(pn->line, "a program takes at most 4 parameters");
            }
            next_tok();
            accept_op(";");
            p->params = list;
            Sym *old = find_in(globals, p->name);
            if (old) fail(n->line, "%s is already declared (line %d)", p->name, old->line);
            Sym *s = new_sym(p->name, SY_PROC, n->line);
            s->proc = p;
            add_sym(s);
            return;
        }
    }
    (void)kw;
    while (!is_op(peek(), ";")) next_tok();
    next_tok();
    while (!is_word(peek(), "END-PR")) {
        if (peek()->kind == T_EOF) fail(n->line, "DCL-PR has no END-PR");
        next_tok();
    }
    next_tok();
    accept_op(";");
}

/* ---- statements ---- */

static Stmt *new_stmt(int kind, int line)
{
    Stmt *s = zalloc(sizeof(Stmt));
    s->kind = kind;
    s->line = line;
    return s;
}

static int is_decl_word(Tok *t)
{
    return is_word(t, "DCL-S") || is_word(t, "DCL-C") || is_word(t, "DCL-DS") ||
           is_word(t, "DCL-F") || is_word(t, "DCL-PR") || is_word(t, "DCL-PI") ||
           is_word(t, "CTL-OPT");
}

static int parse_decl(Proc *p)
{
    Tok *t = peek();
    if (is_word(t, "DCL-S")) { next_tok(); parse_dcl_s(); return 1; }
    if (is_word(t, "DCL-C")) { next_tok(); parse_dcl_c(); return 1; }
    if (is_word(t, "DCL-DS")) { next_tok(); parse_dcl_ds(); return 1; }
    if (is_word(t, "DCL-F")) { next_tok(); parse_dcl_f(); return 1; }
    if (is_word(t, "DCL-PR")) { next_tok(); skip_dcl_pr(); return 1; }
    if (is_word(t, "DCL-PI")) { next_tok(); parse_dcl_pi(p); return 1; }
    if (is_word(t, "CTL-OPT")) {
        next_tok();
        while (!is_op(peek(), ";") && peek()->kind != T_EOF) next_tok();
        expect_end();
        return 1;
    }
    return 0;
}

static Stmt *parse_block(const char **ends, Proc *p);

static const char *END_IF[] = {"ELSEIF", "ELSE", "ENDIF", 0};
static const char *END_DO[] = {"ENDDO", 0};
static const char *END_FOR[] = {"ENDFOR", 0};
static const char *END_WHEN[] = {"WHEN", "OTHER", "ENDSL", 0};
static const char *END_MON[] = {"ON-ERROR", "ENDMON", 0};
static const char *END_SR[] = {"ENDSR", 0};

static void expect_word(const char *w)
{
    if (!accept_word(w)) fail(peek()->line, "expected %s but found %s", w, tok_text(peek()));
}

static Stmt *parse_if_rest(int line, Proc *p)
{
    Stmt *s = new_stmt(S_IF, line);
    s->a = parse_expr();
    expect_end();
    s->body = parse_block(END_IF, p);
    Tok *t = peek();
    if (accept_word("ELSEIF")) {
        s->els = parse_if_rest(t->line, p);
        return s;
    }
    if (accept_word("ELSE")) {
        expect_end();
        s->els = parse_block(END_IF + 2, p);
    }
    expect_word("ENDIF");
    expect_end();
    return s;
}

static const char *FILE_OPS[] = {"READE", "READPE", "READP", "READ", "CHAIN", "SETLL", "SETGT",
                                  "WRITE", "UPDATE", "DELETE", "OPEN", "CLOSE", "EXFMT", 0};

/* After a file operation's name: "(a : b) FILE;", a key list, rather than
 * the arguments of a procedure call of that name. */
static int key_list_then_file(void)
{
    int depth = 0, k = 1;
    for (;; ++k) {
        Tok *t = peek_at(k);
        if (t->kind == T_EOF || is_op(t, ";")) return 0;
        if (is_op(t, "(")) ++depth;
        if (is_op(t, ")") && --depth == 0) break;
    }
    return peek_at(k + 1)->kind == T_ID && is_op(peek_at(k + 2), ";");
}

static int is_assign_op(Tok *t)
{
    return is_op(t, "=") || is_op(t, "+=") || is_op(t, "-=") || is_op(t, "*=") || is_op(t, "/=");
}

static Stmt *parse_assignment(int line, int half)
{
    Stmt *s = new_stmt(S_ASSIGN, line);
    s->flag = half;
    s->a = parse_primary();
    Tok *op = next_tok();
    if (!is_assign_op(op)) fail(op->line, "expected '=' but found %s", tok_text(op));
    Expr *value = parse_expr();
    if (!same(op->s, "=")) {
        char *bop = dup_n(op->s, 1);
        value = binary(bop, s->a, value, op->line);
    }
    s->b = value;
    expect_end();
    return s;
}

static Stmt *parse_statement(Proc *p)
{
    Tok *t = peek();
    int line = t->line;
    error_line = line;
    if (t->kind == T_SPEC || t->kind == T_BIF) return parse_assignment(line, 0);
    if (t->kind != T_ID) fail(line, "expected a statement but found %s", tok_text(t));
    /* a name followed by '=' is always an assignment */
    if (is_assign_op(peek_at(1))) return parse_assignment(line, 0);
    const char *w = t->s;
    if (same(w, "EVAL")) {
        next_tok();
        int half = 0;
        if (is_op(peek(), "(")) {
            next_tok();
            Tok *h = next_tok();
            if (!(h->kind == T_ID && same(h->s, "H"))) fail(h->line, "EVAL takes only (H)");
            expect_op(")");
            half = 1;
        }
        return parse_assignment(line, half);
    }
    if (same(w, "IF")) {
        next_tok();
        return parse_if_rest(line, p);
    }
    if (same(w, "DOW") || same(w, "DOU")) {
        next_tok();
        Stmt *s = new_stmt(same(w, "DOW") ? S_DOW : S_DOU, line);
        s->a = parse_expr();
        expect_end();
        s->body = parse_block(END_DO, p);
        expect_word("ENDDO");
        expect_end();
        return s;
    }
    if (same(w, "FOR")) {
        next_tok();
        Stmt *s = new_stmt(S_FOR, line);
        s->a = parse_primary();
        expect_op("=");
        s->b = parse_expr();
        if (accept_word("DOWNTO")) s->flag = 1;
        else expect_word("TO");
        s->c = parse_expr();
        if (accept_word("BY")) s->d = parse_expr();
        expect_end();
        s->body = parse_block(END_FOR, p);
        expect_word("ENDFOR");
        expect_end();
        return s;
    }
    if (same(w, "SELECT")) {
        next_tok();
        expect_end();
        Stmt *s = new_stmt(S_SELECT, line);
        Stmt **tail = &s->body;
        while (is_word(peek(), "WHEN")) {
            Tok *wt = next_tok();
            Stmt *when = new_stmt(S_IF, wt->line);
            when->a = parse_expr();
            expect_end();
            when->body = parse_block(END_WHEN, p);
            *tail = when;
            tail = &when->next;
        }
        if (accept_word("OTHER")) {
            expect_end();
            s->els = parse_block(END_WHEN + 2, p);
        }
        expect_word("ENDSL");
        expect_end();
        return s;
    }
    if (same(w, "MONITOR")) {
        next_tok();
        expect_end();
        Stmt *s = new_stmt(S_MONITOR, line);
        s->body = parse_block(END_MON, p);
        if (!is_word(peek(), "ON-ERROR")) fail(line, "MONITOR needs ON-ERROR");
        int first = 1;
        while (accept_word("ON-ERROR")) {
            while (!is_op(peek(), ";")) next_tok(); /* status codes: any error */
            expect_end();
            Stmt *handler = parse_block(END_MON, p);
            if (first) s->els = handler;
            first = 0;
        }
        expect_word("ENDMON");
        expect_end();
        return s;
    }
    if (same(w, "ITER") || same(w, "LEAVE") || same(w, "LEAVESR")) {
        next_tok();
        expect_end();
        return new_stmt(same(w, "ITER") ? S_ITER : same(w, "LEAVE") ? S_LEAVE : S_LEAVESR, line);
    }
    if (same(w, "RETURN")) {
        next_tok();
        Stmt *s = new_stmt(S_RETURN, line);
        if (!is_op(peek(), ";")) s->a = parse_expr();
        expect_end();
        return s;
    }
    /* DUMP or DUMP(A): the program's variables on the console (2026-12-09). */
    if (same(w, "DUMP") && (is_op(peek_at(1), ";") || is_op(peek_at(1), "("))) {
        next_tok();
        if (accept_op("(")) {
            Tok *a = next_tok();
            if (!(a->kind == T_ID && same(a->s, "A"))) fail(a->line, "DUMP takes only (A)");
            expect_op(")");
        }
        expect_end();
        return new_stmt(S_DUMP, line);
    }
    if (same(w, "DSPLY")) {
        next_tok();
        Stmt *s = new_stmt(S_DSPLY, line);
        s->a = parse_expr();
        if (!is_op(peek(), ";")) {
            s->b = parse_expr();       /* message queue: not used */
            s->c = parse_primary();    /* response variable */
        }
        expect_end();
        return s;
    }
    /* O4SQL 'header' : SQLCODE : SQLSTATE : SQLERRMC : SQLROWS : vars...;
     * what the SQL precompiler (languages/sql/sqlpre.c) makes of EXEC SQL. */
    if (same(w, "O4SQL") && peek_at(1)->kind == T_STR) {
        next_tok();
        Stmt *s = new_stmt(S_SQL, line);
        Tok *h = next_tok();
        s->op = dup_n(h->s, h->len);
        s->flag = h->len;
        Expr *list[80];
        int n = 0;
        while (accept_op(":")) {
            if (n == 80) fail(line, "too many SQL host variables");
            list[n++] = parse_primary();
        }
        expect_end();
        s->keys = zalloc(sizeof(Expr *) * (size_t)(n ? n : 1));
        memcpy(s->keys, list, sizeof(Expr *) * (size_t)n);
        s->nkeys = n;
        return s;
    }
    if (same(w, "CLEAR") || same(w, "RESET")) {
        next_tok();
        Stmt *s = new_stmt(S_CLEAR, line);
        s->a = parse_primary();
        expect_end();
        return s;
    }
    if (same(w, "EXSR")) {
        next_tok();
        Stmt *s = new_stmt(S_EXSR, line);
        s->op = expect_name();
        expect_end();
        return s;
    }
    if (same(w, "CALLP")) {
        next_tok();
        Stmt *s = new_stmt(S_CALL, line);
        s->a = parse_primary();
        expect_end();
        return s;
    }
    for (int k = 0; FILE_OPS[k]; ++k)
        if (same(w, FILE_OPS[k]) && (!is_op(peek_at(1), "(") || key_list_then_file())) {
            next_tok();
            Stmt *s = new_stmt(S_FILE, line);
            s->op = (char *)FILE_OPS[k];
            /* [key or (key:key...) or *LOVAL...] FILE */
            if (!(peek()->kind == T_ID && is_op(peek_at(1), ";"))) {
                Expr *list[16];
                int n = 0;
                if (accept_op("(")) {
                    for (;;) {
                        if (n == 16) fail(line, "too many key values");
                        list[n++] = parse_expr();
                        if (!accept_op(":")) break;
                    }
                    expect_op(")");
                } else {
                    list[n++] = parse_add();
                }
                s->keys = zalloc(sizeof(Expr *) * (size_t)n);
                memcpy(s->keys, list, sizeof(Expr *) * (size_t)n);
                s->nkeys = n;
            }
            s->file = expect_name();
            expect_end();
            return s;
        }
    /* a procedure call written as a statement: name(...); */
    int save = pos;
    Expr *target = parse_primary();
    if (is_assign_op(peek())) {
        pos = save;
        return parse_assignment(line, 0);
    }
    Stmt *s = new_stmt(S_CALL, line);
    s->a = target;
    expect_end();
    return s;
}

static int at_end(const char **ends)
{
    for (int k = 0; ends && ends[k]; ++k)
        if (is_word(peek(), ends[k])) return 1;
    return 0;
}

static Stmt *parse_block(const char **ends, Proc *p)
{
    Stmt *first = 0, **tail = &first;
    while (!at_end(ends)) {
        Tok *t = peek();
        if (t->kind == T_EOF) {
            if (ends) {
                int last = 0;
                while (ends[last + 1]) ++last;
                fail(t->line, "the source ends before %s", ends[last]);
            }
            break;
        }
        if (is_word(t, "DCL-PROC") || is_word(t, "BEGSR") || is_word(t, "END-PROC")) {
            if (ends) fail(t->line, "%s is not allowed here (missing %s?)", t->s, ends[0]);
            break;
        }
        if (is_decl_word(t)) {
            parse_decl(p);
            continue;
        }
        Stmt *s = parse_statement(p);
        *tail = s;
        tail = &s->next;
    }
    return first;
}

static void parse_proc(void)
{
    Tok *n = next_tok();
    if (n->kind != T_ID) fail(n->line, "DCL-PROC needs a name");
    Proc *p = zalloc(sizeof(Proc));
    p->name = n->s;
    p->cname = mangle("p_", n->s);
    p->line = n->line;
    Keywords kw;
    parse_keywords(&kw, n->line);
    expect_end();
    Sym *old = find_in(globals, p->name);
    if (old) fail(n->line, "%s is already declared (line %d)", p->name, old->line);
    Sym *s = new_sym(p->name, SY_PROC, n->line);
    s->proc = p;
    add_sym(s);
    procs = realloc(procs, sizeof(Proc *) * (size_t)(nprocs + 1));
    procs[nprocs++] = p;
    current_proc = p;
    current_locals = 0;
    static const char *END_PROC[] = {"END-PROC", 0};
    p->body = parse_block(END_PROC, p);
    expect_word("END-PROC");
    if (peek()->kind == T_ID && !is_op(peek(), ";") && is_op(peek_at(1), ";")) next_tok();
    expect_end();
    p->locals = current_locals;
    current_proc = 0;
    current_locals = 0;
}

static void parse_subroutine(void)
{
    Tok *n = next_tok();
    char *name = expect_name();
    expect_end();
    if (find_in(subrs, name)) fail(n->line, "subroutine %s is defined twice", name);
    Sym *s = new_sym(name, SY_SUBR, n->line);
    s->c = mangle("sr_", name);
    s->body = parse_block(END_SR, 0);
    expect_word("ENDSR");
    expect_end();
    s->next = subrs;
    subrs = s;
}

static void parse_program(void)
{
    Stmt **tail = &main_body;
    for (;;) {
        Stmt *part = parse_block(0, 0);
        *tail = part;
        while (*tail) tail = &(*tail)->next;
        Tok *t = peek();
        if (t->kind == T_EOF) break;
        if (is_word(t, "DCL-PROC")) {
            next_tok();
            parse_proc();
        } else if (is_word(t, "BEGSR")) {
            parse_subroutine();
        } else {
            fail(t->line, "unexpected %s", tok_text(t));
        }
    }
}

/* ------------------------------------------------------------------ */
/* Record file descriptions at compile time                            */
/* ------------------------------------------------------------------ */

#ifdef __OPEN400I__
static int describe_file(const char *name, unsigned char *out, int capacity)
{
    return (int)__syscall(SYS_RECORD_DESCRIBE, (long)name, (long)strlen(name), (long)out,
                          (long)capacity);
}

/* A display file is an object: MI call 4 reads it. */
static int display_file_text(const char *name, char *out, int capacity)
{
    return (int)__syscall(4, (long)name, (long)strlen(name), (long)out, (long)capacity);
}
#else
/* Host: the same LIB.FILE.pf text files the host run-time uses (rpghost.h). */
#include "rpghost.h"
/* Host: LIB.NAME.dspf beside the record files, the display file's text. */
static int display_file_text(const char *name, char *out, int capacity)
{
    const char *dir = getenv("RPG_HOST_FILES");
    char path[512];
    snprintf(path, sizeof(path), "%s/", dir ? dir : ".");
    size_t at = strlen(path);
    for (const char *p = name; *p && at + 6 < sizeof(path); ++p) path[at++] = *p == '/' ? '.' : *p;
    strcpy(path + at, ".dspf");
    FILE *in = fopen(path, "r");
    if (!in) return -2;
    int length = (int)fread(out, 1, (size_t)capacity, in);
    fclose(in);
    return length;
}

static int describe_file(const char *name, unsigned char *out, int capacity)
{
    RpgHostFile h;
    int r = rpg_host_open(name, &h);
    return r ? r : rpg_host_describe(&h, 0, out, capacity);
}
#endif

/* ------------------------------------------------------------------ */
/* Code generation                                                     */
/* ------------------------------------------------------------------ */

enum { V_NUM, V_STR, V_BOOL, V_NONE, V_DATE, V_DUR };

typedef struct {
    int k;
    int scale;
    char *c;
} Val;

static Buf out_types, out_data, out_proto, out_code;
static Buf *code;
static int indent;
static int unique;
static Proc *gen_proc;     /* procedure being written, 0 for the main part */
static int mon_depth;      /* MONITOR blocks open in this procedure */
static int loop_mon[64];   /* mon_depth when each enclosing loop started */
static int loop_depth;
static int in_subr;

static void line_out(const char *format, ...)
{
    for (int i = 0; i < indent; ++i) buf_put(code, "    ");
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(0, 0, format, ap);
    va_end(ap);
    char *s = zalloc((size_t)n + 1);
    va_start(ap, format);
    vsnprintf(s, (size_t)n + 1, format, ap);
    va_end(ap);
    buf_put(code, s);
    buf_put(code, "\n");
    free(s);
}

static Val val(int k, int scale, char *c)
{
    Val v;
    v.k = k;
    v.scale = scale;
    v.c = c;
    return v;
}

static const char *kind_name(int k)
{
    return k == V_NUM ? "a number" : k == V_STR ? "a character value" : k == V_BOOL ? "an indicator" :
           k == V_DATE ? "a date" : k == V_DUR ? "a duration (%DAYS, %MONTHS, %YEARS)" : "nothing";
}

static char *c_string(const char *s, int len)
{
    Buf b = {0};
    buf_put(&b, "\"");
    for (int i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') bprintf(&b, "\\%c", c);
        else if (c < 32 || c > 126) bprintf(&b, "\\%03o", c);
        else bprintf(&b, "%c", c);
    }
    buf_put(&b, "\"");
    return b.data;
}

static char *rescale(Val v, int scale, int half)
{
    if (v.scale == scale) return v.c;
    if (v.scale < scale) return fmt("rpg_up(%s, %d)", v.c, scale - v.scale);
    return fmt("%s(%s, %d)", half ? "rpg_round" : "rpg_down", v.c, v.scale - scale);
}

static Val gen_expr(Expr *e);

static Val need(Expr *e, int k)
{
    Val v = gen_expr(e);
    if (v.k != k) fail(e->line, "expected %s here, not %s", kind_name(k), kind_name(v.k));
    return v;
}

static char *int_value(Expr *e)
{
    Val v = need(e, V_NUM);
    return rescale(v, 0, 0);
}

typedef struct {
    Type t;
    char *c;      /* C lvalue; for a subfield (t.inds) a char pointer to its bytes */
    Sym *sym;
} LV;

/* A subfield of the data structure whose C name is base. */
static void field_lv(LV *lv, const char *base, Sym *f, Expr *e, int allow_array)
{
    memset(lv, 0, sizeof(*lv));
    lv->sym = f;
    lv->t = f->t;
    lv->c = fmt("((%s).b + %d)", base, f->off);
    if (f->t.dim) {
        if (!e->paren) {
            if (!allow_array) fail(e->line, "%s is an array: give an index, as in %s(1)", f->name, f->name);
            return;
        }
        if (e->nargs != 1) fail(e->line, "array %s takes one index", f->name);
        lv->c = fmt("((%s).b + %d + (rpg_ix(%s, %d) - 1) * %d)", base, f->off,
                    int_value(e->args[0]), f->t.dim, field_bytes(f->t));
        lv->t.dim = 0;
    } else if (e->paren) {
        fail(e->line, "%s is not an array", f->name);
    }
}

static char *num_load(LV *lv)
{
    if (lv->t.inds) return fmt("rpg_get_num(%s, '%c', %d, %d)", lv->c, lv->t.store, lv->t.len, lv->t.ibytes);
    return fmt("(%s)", lv->c);
}

static char *num_store(LV *lv, const char *value)
{
    if (lv->t.inds)
        return fmt("rpg_put_num(%s, '%c', %d, %d, %s);", lv->c, lv->t.store, lv->t.len, lv->t.ibytes, value);
    return fmt("%s = %s;", lv->c, value);
}

static char *ind_ref(LV *lv)
{
    return lv->t.inds ? fmt("(%s)[0]", lv->c) : lv->c;
}

/* A variable, an array element or a data structure subfield. */
static int lvalue(Expr *e, LV *lv, int allow_array)
{
    if (e->kind == E_SPEC) {
        if (same(e->s, "INLR")) {
            memset(lv, 0, sizeof(*lv));
            lv->t.kind = TY_IND;
            lv->c = "rpg_inlr";
            return 1;
        }
        if (e->s[0] == 'I' && e->s[1] == 'N' && e->s[2] >= '0' && e->s[2] <= '9') {
            memset(lv, 0, sizeof(*lv));
            lv->t.kind = TY_IND;
            lv->c = fmt("rpg_in[%d]", atoi(e->s + 2));
            return 1;
        }
        return 0;
    }
    if (e->kind == E_NAME) {
        Sym *s = lookup(e->s);
        if (!s || s->kind != SY_VAR) return 0;
        if (s->dsfield) {
            field_lv(lv, s->dsbase, s->dsfield, e, allow_array);
            return 1;
        }
        lv->sym = s;
        lv->t = s->t;
        lv->c = s->c;
        if (s->t.dim) {
            if (!e->paren) {
                if (!allow_array) fail(e->line, "%s is an array: give an index, as in %s(1)", s->name, s->name);
                return 1;
            }
            if (e->nargs != 1) fail(e->line, "array %s takes one index", s->name);
            lv->c = fmt("%s[rpg_ix(%s, %d) - 1]", s->c, int_value(e->args[0]), s->t.dim);
            lv->t.dim = 0;
        } else if (e->paren) {
            fail(e->line, "%s is not an array or a procedure", s->name);
        }
        return 1;
    }
    if (e->kind == E_FIELD) {
        LV base;
        if (!lvalue(e->a, &base, 0) || base.t.kind != TY_DS)
            fail(e->line, "only a data structure has subfields (.%s)", e->s);
        Sym *f = find_in(base.t.ds->fields, e->s);
        if (!f) fail(e->line, "data structure %s has no subfield %s", base.t.ds->name, e->s);
        field_lv(lv, base.c, f, e, allow_array);
        return 1;
    }
    return 0;
}

static Val lv_value(LV *lv, int line)
{
    if (lv->t.dim) fail(line, "an array cannot be used as one value");
    switch (lv->t.kind) {
    case TY_CHAR:
        if (lv->t.date) return val(V_DATE, 0, fmt("rpg_date_get(%s)", lv->c));
        return val(V_STR, 0, fmt("rpg_s(%s, %d)", lv->c, lv->t.len));
    case TY_VARCHAR: return val(V_STR, 0, fmt("rpg_s((%s).d, (%s).len)", lv->c, lv->c));
    case TY_NUM: return val(V_NUM, lv->t.scale, num_load(lv));
    case TY_IND: return val(V_BOOL, 0, fmt("((%s) == '1')", ind_ref(lv)));
    case TY_DS: return val(V_STR, 0, fmt("rpg_s((%s).b, %d)", lv->c, lv->t.ds->size));
    }
    fail(line, "this cannot be used as a value here");
    return val(V_NONE, 0, "");
}

static char *num_literal(Expr *e, int *scale)
{
    const char *s = e->s;
    Buf b = {0};
    int digits = 0, sc = -1;
    char one[2] = {0, 0};
    for (; *s; ++s) {
        if (*s == '.') {
            sc = 0;
            continue;
        }
        if (sc >= 0) ++sc;
        one[0] = *s;
        if (digits > 0 || *s != '0') {
            buf_put(&b, one);
            ++digits;
        }
    }
    if (digits > 18) fail(e->line, "the number %s has more than 18 digits", e->s);
    *scale = sc < 0 ? 0 : sc;
    return digits ? fmt("%sLL", b.data) : "0LL";
}

static Val gen_call(Expr *e, Proc *p);
static Val gen_bif(Expr *e);

/* D'yyyy-mm-dd' as a day number (days since 1970-01-01), checked here. */
static long long date_literal(Expr *e)
{
    const char *p = e->s;
    int ok = e->len == 10 && p[4] == '-' && p[7] == '-';
    for (int i = 0; ok && i < 10; ++i)
        if (i != 4 && i != 7 && (p[i] < '0' || p[i] > '9')) ok = 0;
    if (!ok) fail(e->line, "a date literal is written D'yyyy-mm-dd'");
    long long y = atoi(p), m = atoi(p + 5), d = atoi(p + 8);
    static const int mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int last = m >= 1 && m <= 12 ? mdays[m - 1] : 0;
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) last = 29;
    if (y < 1 || d < 1 || d > last) fail(e->line, "D'%s' is not a valid date", p);
    y -= m <= 2;
    long long era = y / 400, yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

/* *ISO, *USA, ... as the run-time's format letter. */
static int date_format(Expr *e, int line)
{
    if (e && e->kind == E_SPEC) {
        static const char *names[] = {"ISO", "JIS", "USA", "EUR", "YMD", "MDY", "DMY", 0};
        static const char codes[] = "IJUEYMD";
        for (int i = 0; names[i]; ++i)
            if (same(e->s, names[i])) return codes[i];
    }
    fail(line, "give a date format: *ISO, *JIS, *USA, *EUR, *YMD, *MDY or *DMY");
    return 0;
}

static int date_unit(Expr *e, int line)
{
    if (e && e->kind == E_SPEC) {
        const char *w = e->s;
        if (same(w, "DAYS")) return 'D';
        if (same(w, "MONTHS")) return 'M';
        if (same(w, "YEARS")) return 'Y';
    }
    fail(line, "give *DAYS, *MONTHS or *YEARS");
    return 0;
}

static Val gen_expr(Expr *e)
{
    error_line = e->line;
    switch (e->kind) {
    case E_NUM: {
        int scale;
        char *c = num_literal(e, &scale);
        return val(V_NUM, scale, c);
    }
    case E_STR:
        return val(V_STR, 0, fmt("rpg_s(%s, %d)", c_string(e->s, e->len), e->len));
    case E_DATE:
        return val(V_DATE, 0, fmt("%lldLL", date_literal(e)));
    case E_SPEC: {
        const char *w = e->s;
        if (same(w, "SYS")) return val(V_DATE, 0, "rpg_date_today()");
        if (same(w, "ON")) return val(V_BOOL, 0, "1");
        if (same(w, "OFF")) return val(V_BOOL, 0, "0");
        if (same(w, "BLANK") || same(w, "BLANKS")) return val(V_STR, 0, "rpg_s(\"\", 0)");
        if (same(w, "ZERO") || same(w, "ZEROS")) return val(V_NUM, 0, "0LL");
        LV lv;
        if (lvalue(e, &lv, 0)) return lv_value(&lv, e->line);
        fail(e->line, "*%s cannot be used here", w);
        break;
    }
    case E_BIF:
        return gen_bif(e);
    case E_NAME: {
        Sym *s = lookup(e->s);
        if (!s) {
            if (find_file(e->s)) fail(e->line, "%s is a file; use it with READ, CHAIN, %%EOF and the like", e->s);
            fail(e->line, "%s is not declared", e->s);
        }
        if (s->kind == SY_CONST) {
            if (e->paren) fail(e->line, "%s is a constant", e->s);
            return gen_expr(s->inz);
        }
        if (s->kind == SY_PROC) return gen_call(e, s->proc);
        LV lv;
        lvalue(e, &lv, 0);
        return lv_value(&lv, e->line);
    }
    case E_FIELD: {
        LV lv;
        lvalue(e, &lv, 0);
        return lv_value(&lv, e->line);
    }
    case E_NEG: {
        Val a = need(e->a, V_NUM);
        return val(V_NUM, a.scale, fmt("rpg_neg(%s)", a.c));
    }
    case E_NOT: {
        Val a = need(e->a, V_BOOL);
        return val(V_BOOL, 0, fmt("(!%s)", a.c));
    }
    case E_BIN: {
        const char *op = e->s;
        if (same(op, "AND") || same(op, "OR")) {
            Val a = need(e->a, V_BOOL), b = need(e->b, V_BOOL);
            return val(V_BOOL, 0, fmt("(%s %s %s)", a.c, same(op, "AND") ? "&&" : "||", b.c));
        }
        Val a = gen_expr(e->a), b = gen_expr(e->b);
        int compare = same(op, "=") || same(op, "<>") || same(op, "<") || same(op, ">") ||
                      same(op, "<=") || same(op, ">=");
        if (compare) {
            const char *cop = same(op, "=") ? "==" : same(op, "<>") ? "!=" : op;
            if (a.k != b.k) fail(e->line, "cannot compare %s with %s", kind_name(a.k), kind_name(b.k));
            if (a.k == V_NUM) {
                int s = a.scale > b.scale ? a.scale : b.scale;
                return val(V_BOOL, 0, fmt("(%s %s %s)", rescale(a, s, 0), cop, rescale(b, s, 0)));
            }
            if (a.k == V_STR) return val(V_BOOL, 0, fmt("(rpg_cmp(%s, %s) %s 0)", a.c, b.c, cop));
            if (a.k == V_DATE) return val(V_BOOL, 0, fmt("(%s %s %s)", a.c, cop, b.c));
            if (a.k == V_DUR) fail(e->line, "compare dates, or numbers from %%DIFF, not durations");
            if (!same(op, "=") && !same(op, "<>")) fail(e->line, "indicators compare only with = and <>");
            return val(V_BOOL, 0, fmt("(%s %s %s)", a.c, cop, b.c));
        }
        if (same(op, "+") && a.k == V_STR && b.k == V_STR)
            return val(V_STR, 0, fmt("rpg_cat(%s, %s)", a.c, b.c));
        if (a.k == V_DATE || b.k == V_DATE || a.k == V_DUR || b.k == V_DUR) {
            if (same(op, "+") && a.k == V_DATE && b.k == V_DUR)
                return val(V_DATE, 0, fmt("rpg_date_add(%s, %s, '%c')", a.c, b.c, b.scale));
            if (same(op, "+") && a.k == V_DUR && b.k == V_DATE)
                return val(V_DATE, 0, fmt("rpg_date_add(%s, %s, '%c')", b.c, a.c, a.scale));
            if (same(op, "-") && a.k == V_DATE && b.k == V_DUR)
                return val(V_DATE, 0, fmt("rpg_date_add(%s, rpg_neg(%s), '%c')", a.c, b.c, b.scale));
            if (same(op, "-") && a.k == V_DATE && b.k == V_DATE)
                fail(e->line, "use %%DIFF(later : earlier : *DAYS) for the days between two dates");
            if (same(op, "+") && (a.k == V_STR || b.k == V_STR))
                fail(e->line, "'+' joins two character values; use %%CHAR() to turn a date into characters");
            fail(e->line, "a date takes + or - with %%DAYS(n), %%MONTHS(n) or %%YEARS(n)");
        }
        if (a.k != V_NUM || b.k != V_NUM) {
            if (same(op, "+") && (a.k == V_STR || b.k == V_STR))
                fail(e->line, "'+' joins two character values; use %%CHAR() to turn a number into characters");
            fail(e->line, "'%s' needs numbers", op);
        }
        if (same(op, "+") || same(op, "-")) {
            int s = a.scale > b.scale ? a.scale : b.scale;
            return val(V_NUM, s, fmt("%s(%s, %s)", same(op, "+") ? "rpg_add" : "rpg_sub",
                                     rescale(a, s, 0), rescale(b, s, 0)));
        }
        if (same(op, "*")) {
            int s = a.scale + b.scale, keep = s > 12 ? 12 : s;
            return val(V_NUM, keep, fmt("rpg_mul(%s, %s, %d)", a.c, b.c, s - keep));
        }
        if (same(op, "/")) {
            int s = a.scale > b.scale ? a.scale : b.scale;
            if (s < 8) s = 8;
            return val(V_NUM, s, fmt("rpg_div(%s, %s, %d)", a.c, b.c, s - a.scale + b.scale));
        }
        if (same(op, "**")) {
            /* whole-number powers only: written as repeated multiplication */
            if (e->b->kind != E_NUM || strchr(e->b->s, '.'))
                fail(e->line, "'**' needs a whole number literal as the power");
            int n = atoi(e->b->s);
            if (n < 0 || n > 18) fail(e->line, "the power must be 0 to 18");
            if (n == 0) return val(V_NUM, 0, "1LL");
            Val r = a;
            for (int i = 1; i < n; ++i) {
                int s = r.scale + a.scale, keep = s > 12 ? 12 : s;
                r = val(V_NUM, keep, fmt("rpg_mul(%s, %s, %d)", r.c, a.c, s - keep));
            }
            return r;
        }
        fail(e->line, "unknown operator %s", op);
    }
    }
    fail(e->line, "unexpected value");
    return val(V_NONE, 0, "");
}

/* Arguments for a procedure call. */
static Val gen_call(Expr *e, Proc *p)
{
    if (p->extpgm) fail(e->line, "calling program %s is a statement of its own", p->extpgm);
    if (e->nargs != p->nparams)
        fail(e->line, "%s takes %d parameter%s, not %d", p->name, p->nparams,
             p->nparams == 1 ? "" : "s", e->nargs);
    Buf args = {0};
    int i = 0;
    for (Sym *prm = p->params; prm; prm = prm->next, ++i) {
        Expr *arg = e->args[i];
        if (i) buf_put(&args, ", ");
        if (prm->byref) {
            LV lv;
            if (!lvalue(arg, &lv, 0))
                fail(arg->line, "parameter %d of %s is passed by reference: give a variable (or declare it VALUE or CONST)",
                     i + 1, p->name);
            if (lv.t.kind != prm->t.kind || lv.t.len != prm->t.len || lv.t.scale != prm->t.scale ||
                lv.t.date != prm->t.date ||
                (lv.t.kind == TY_DS && lv.t.ds != prm->t.ds))
                fail(arg->line, "parameter %d of %s needs a variable of exactly its type", i + 1, p->name);
            if (lv.t.inds && lv.t.kind != TY_CHAR)
                fail(arg->line, "a number or indicator subfield cannot be passed by reference; pass a copy (VALUE or CONST)");
            if (lv.t.kind == TY_CHAR) buf_put(&args, lv.c);
            else bprintf(&args, "&%s", lv.c);
            continue;
        }
        Val v = gen_expr(arg);
        switch (prm->t.kind) {
        case TY_NUM:
            if (v.k != V_NUM) fail(arg->line, "parameter %d of %s is a number", i + 1, p->name);
            bprintf(&args, "rpg_fit(%s, %d, \"%s\")", rescale(v, prm->t.scale, 0), prm->t.len, prm->name);
            break;
        case TY_CHAR:
            if (prm->t.date) {
                if (v.k != V_DATE) fail(arg->line, "parameter %d of %s is a date", i + 1, p->name);
                bprintf(&args, "rpg_date_fmt(%s, 'I')", v.c);
                break;
            }
            /* fall through */
        case TY_VARCHAR:
            if (v.k != V_STR) fail(arg->line, "parameter %d of %s is a character value", i + 1, p->name);
            buf_put(&args, v.c);
            break;
        case TY_IND:
            if (v.k != V_BOOL) fail(arg->line, "parameter %d of %s is an indicator", i + 1, p->name);
            bprintf(&args, "(%s ? '1' : '0')", v.c);
            break;
        }
    }
    char *call = fmt("%s(%s)", p->cname, args.data ? args.data : "");
    switch (p->ret.kind) {
    case TY_NUM: return val(V_NUM, p->ret.scale, call);
    case TY_CHAR:
        if (p->ret.date) return val(V_DATE, 0, fmt("rpg_date_str(%s, 'I')", call));
        return val(V_STR, 0, call);
    case TY_VARCHAR: return val(V_STR, 0, call);
    case TY_IND: return val(V_BOOL, 0, call);
    }
    return val(V_NONE, 0, call);
}

static void bif_args(Expr *e, int min, int max)
{
    if (e->nargs < min || e->nargs > max) {
        if (min == max) fail(e->line, "%%%s takes %d argument%s", e->s, min, min == 1 ? "" : "s");
        fail(e->line, "%%%s takes %d to %d arguments", e->s, min, max);
    }
}

static File *bif_file(Expr *e)
{
    if (e->nargs == 0) return 0;
    if (e->nargs != 1 || e->args[0]->kind != E_NAME) fail(e->line, "%%%s takes a file name", e->s);
    File *f = find_file(e->args[0]->s);
    if (!f) fail(e->line, "%s is not a file declared with DCL-F", e->args[0]->s);
    return f;
}

static Val gen_bif(Expr *e)
{
    const char *w = e->s;
    if (same(w, "TRIM") || same(w, "TRIML") || same(w, "TRIMR") || same(w, "UPPER") || same(w, "LOWER")) {
        bif_args(e, 1, 1);
        Val a = need(e->args[0], V_STR);
        return val(V_STR, 0, fmt("rpg_%s(%s)", same(w, "TRIM") ? "trim" : same(w, "TRIML") ? "triml" :
                                 same(w, "TRIMR") ? "trimr" : same(w, "UPPER") ? "upper" : "lower", a.c));
    }
    if (same(w, "SUBST")) {
        bif_args(e, 2, 3);
        Val a = need(e->args[0], V_STR);
        char *start = int_value(e->args[1]);
        if (e->nargs == 3)
            return val(V_STR, 0, fmt("rpg_subst(%s, %s, %s, 1)", a.c, start, int_value(e->args[2])));
        return val(V_STR, 0, fmt("rpg_subst(%s, %s, 0, 0)", a.c, start));
    }
    if (same(w, "SCAN")) {
        bif_args(e, 2, 3);
        Val n = need(e->args[0], V_STR), h = need(e->args[1], V_STR);
        return val(V_NUM, 0, fmt("rpg_scan(%s, %s, %s)", n.c, h.c,
                                 e->nargs == 3 ? int_value(e->args[2]) : "1"));
    }
    if (same(w, "REPLACE")) {
        bif_args(e, 2, 4);
        Val r = need(e->args[0], V_STR), s = need(e->args[1], V_STR);
        char *start = e->nargs >= 3 ? int_value(e->args[2]) : "1";
        if (e->nargs == 4)
            return val(V_STR, 0, fmt("rpg_replace(%s, %s, %s, %s, 1)", r.c, s.c, start, int_value(e->args[3])));
        return val(V_STR, 0, fmt("rpg_replace(%s, %s, %s, 0, 0)", r.c, s.c, start));
    }
    if (same(w, "XLATE")) {
        bif_args(e, 3, 3);
        Val f = need(e->args[0], V_STR), t = need(e->args[1], V_STR), s = need(e->args[2], V_STR);
        return val(V_STR, 0, fmt("rpg_xlate(%s, %s, %s)", f.c, t.c, s.c));
    }
    if (same(w, "CHAR")) {
        bif_args(e, 1, 2);
        Val a = gen_expr(e->args[0]);
        if (a.k == V_DATE)
            return val(V_STR, 0, fmt("rpg_date_fmt(%s, '%c')", a.c,
                                     e->nargs == 2 ? date_format(e->args[1], e->line) : 'I'));
        if (e->nargs == 2) fail(e->line, "%%CHAR takes a format only for a date");
        if (a.k == V_NUM) return val(V_STR, 0, fmt("rpg_char_num(%s, %d)", a.c, a.scale));
        if (a.k == V_BOOL) return val(V_STR, 0, fmt("rpg_char_ind(%s)", a.c));
        return a;
    }
    if (same(w, "DEC") && e->nargs >= 1 && e->nargs <= 2) {
        Val a = need(e->args[0], V_DATE);
        int f = e->nargs == 2 ? date_format(e->args[1], e->line) : 'I';
        return val(V_NUM, 0, fmt("rpg_date_tonum(%s, '%c')", a.c, f));
    }
    if (same(w, "DATE")) {
        bif_args(e, 0, 2);
        if (e->nargs == 0) return val(V_DATE, 0, "rpg_date_today()");
        Val a = gen_expr(e->args[0]);
        int f = e->nargs == 2 ? date_format(e->args[1], e->line) : 'I';
        if (a.k == V_STR) return val(V_DATE, 0, fmt("rpg_date_str(%s, '%c')", a.c, f));
        if (a.k == V_NUM) return val(V_DATE, 0, fmt("rpg_date_num(%s, '%c')", rescale(a, 0, 0), f));
        if (a.k == V_DATE && e->nargs == 1) return a;
        fail(e->line, "%%DATE takes characters or a number (and a format such as *USA)");
    }
    if (same(w, "DAYS") || same(w, "MONTHS") || same(w, "YEARS")) {
        bif_args(e, 1, 1);
        return val(V_DUR, w[0], int_value(e->args[0]));
    }
    if (same(w, "DIFF")) {
        bif_args(e, 3, 3);
        Val a = need(e->args[0], V_DATE), b = need(e->args[1], V_DATE);
        return val(V_NUM, 0, fmt("rpg_date_diff(%s, %s, '%c')", a.c, b.c, date_unit(e->args[2], e->line)));
    }
    if (same(w, "SUBDT")) {
        bif_args(e, 2, 2);
        Val a = need(e->args[0], V_DATE);
        return val(V_NUM, 0, fmt("rpg_date_part(%s, '%c')", a.c, date_unit(e->args[1], e->line)));
    }
    if (same(w, "DEC") || same(w, "DECH")) {
        bif_args(e, 3, 3);
        int digits = (int)const_int(e->args[1]), scale = (int)const_int(e->args[2]);
        if (digits < 1 || digits > 18 || scale < 0 || scale > digits)
            fail(e->line, "%%DEC needs 1 to 18 digits and no more decimal places than digits");
        Val a = gen_expr(e->args[0]);
        char *c;
        if (a.k == V_STR) c = fmt("rpg_num_str(%s, %d)", a.c, scale);
        else if (a.k == V_NUM) c = rescale(a, scale, same(w, "DECH"));
        else fail(e->line, "%%DEC needs a number or a character value");
        return val(V_NUM, scale, fmt("rpg_fit(%s, %d, \"%%DEC\")", c, digits));
    }
    if (same(w, "INT") || same(w, "INTH")) {
        bif_args(e, 1, 1);
        Val a = gen_expr(e->args[0]);
        if (a.k == V_STR) return val(V_NUM, 0, fmt("rpg_num_str(%s, 0)", a.c));
        if (a.k != V_NUM) fail(e->line, "%%INT needs a number or a character value");
        return val(V_NUM, 0, rescale(a, 0, same(w, "INTH")));
    }
    if (same(w, "ABS")) {
        bif_args(e, 1, 1);
        Val a = need(e->args[0], V_NUM);
        return val(V_NUM, a.scale, fmt("rpg_abs(%s)", a.c));
    }
    if (same(w, "REM") || same(w, "DIV")) {
        bif_args(e, 2, 2);
        return val(V_NUM, 0, fmt("rpg_%s(%s, %s)", same(w, "REM") ? "rem" : "idiv",
                                 int_value(e->args[0]), int_value(e->args[1])));
    }
    if (same(w, "LEN")) {
        bif_args(e, 1, 1);
        LV lv;
        if (lvalue(e->args[0], &lv, 0)) {
            if (lv.t.kind == TY_CHAR) return val(V_NUM, 0, fmt("%dLL", lv.t.len));
            if (lv.t.kind == TY_VARCHAR) return val(V_NUM, 0, fmt("(long long)(%s).len", lv.c));
            if (lv.t.kind == TY_NUM) return val(V_NUM, 0, fmt("%dLL", lv.t.len));
        }
        Val a = need(e->args[0], V_STR);
        return val(V_NUM, 0, fmt("(long long)(%s).len", a.c));
    }
    if (same(w, "ELEM")) {
        bif_args(e, 1, 1);
        LV lv;
        if (!lvalue(e->args[0], &lv, 1) || !lv.t.dim) fail(e->line, "%%ELEM needs an array");
        return val(V_NUM, 0, fmt("%dLL", lv.t.dim));
    }
    if (same(w, "LOOKUP")) {
        bif_args(e, 2, 3);
        LV lv;
        if (!lvalue(e->args[1], &lv, 1) || !lv.t.dim) fail(e->line, "%%LOOKUP needs an array as its second argument");
        if (lv.t.inds) fail(e->line, "%%LOOKUP of a subfield array is not supported");
        Val want = gen_expr(e->args[0]);
        int id = ++unique;
        char *start = e->nargs == 3 ? int_value(e->args[2]) : "1";
        LV one = lv;
        one.t.dim = 0;
        one.c = fmt("%s[__i%d]", lv.c, id);
        Val item = lv_value(&one, e->line);
        char *test;
        if (want.k != item.k) fail(e->line, "%%LOOKUP: the value and the array differ in type");
        if (want.k == V_NUM) {
            int s = want.scale > item.scale ? want.scale : item.scale;
            test = fmt("%s == %s", rescale(item, s, 0), rescale(want, s, 0));
        } else if (want.k == V_STR) {
            test = fmt("rpg_cmp(%s, __w%d) == 0", item.c, id);
        } else {
            test = fmt("%s == %s", item.c, want.c);
        }
        if (want.k == V_STR)
            return val(V_NUM, 0, fmt("({ RpgStr __w%d = %s; long long __r%d = 0; for (int __i%d = (int)%s - 1; __i%d < %d; ++__i%d) if (__i%d >= 0 && %s) { __r%d = __i%d + 1; break; } __r%d; })",
                                     id, want.c, id, id, start, id, lv.t.dim, id, id, test, id, id, id));
        return val(V_NUM, 0, fmt("({ long long __r%d = 0; for (int __i%d = (int)%s - 1; __i%d < %d; ++__i%d) if (__i%d >= 0 && %s) { __r%d = __i%d + 1; break; } __r%d; })",
                                 id, id, start, id, lv.t.dim, id, id, test, id, id, id));
    }
    if (same(w, "EOF") || same(w, "FOUND") || same(w, "EQUAL")) {
        bif_args(e, 0, 1);
        File *f = bif_file(e);
        const char *field = same(w, "EOF") ? "eof" : same(w, "FOUND") ? "found" : "equal";
        if (f) return val(V_BOOL, 0, fmt("(%s.%s != 0)", f->cname, field));
        return val(V_BOOL, 0, fmt("(rpg_last_file && rpg_last_file->%s)", field));
    }
    if (same(w, "EDITC")) {
        bif_args(e, 2, 2);
        LV lv;
        int digits, scale;
        Val v = need(e->args[0], V_NUM);
        if (lvalue(e->args[0], &lv, 0) && lv.t.kind == TY_NUM) {
            digits = lv.t.len;
            scale = lv.t.scale;
        } else {
            digits = 18;
            scale = v.scale;
        }
        Expr *c = e->args[1];
        if (c->kind != E_STR || c->len != 1)
            fail(e->line, "%%EDITC needs an edit code in quotes, such as '1' or 'J'");
        char code = c->s[0];
        if (code >= 'a' && code <= 'z') code = (char)(code - 'a' + 'A');
        if (!strchr("1234JKLMABCDNOPQXZ", code))
            fail(e->line, "edit code '%c' is not one of 1-4, A-D, J-Q, X, Z", c->s[0]);
        return val(V_STR, 0, fmt("rpg_editc(%s, %d, %d, '%c')", v.c, digits, scale, code));
    }
    if (same(w, "EDITW")) {
        bif_args(e, 2, 2);
        LV lv;
        int digits;
        Val v = need(e->args[0], V_NUM);
        if (lvalue(e->args[0], &lv, 0) && lv.t.kind == TY_NUM) digits = lv.t.len;
        else digits = 18;
        Expr *c = e->args[1];
        if (c->kind != E_STR || c->len == 0)
            fail(e->line, "%%EDITW needs an edit word in quotes, such as '   ,  0.  '");
        int positions = 0, zero = 0;
        for (int i = 0; i < c->len; ++i) {
            char ch = c->s[i];
            if (ch == '-' || ((ch | 0x20) >= 'a' && (ch | 0x20) <= 'z')) break;
            if (ch == ' ' || (i == 0 && ch == '*')) ++positions;
            else if (ch == '0' && !zero) zero = 1, ++positions;
        }
        if (positions == 0) fail(e->line, "the edit word has no digit positions (blanks)");
        if (positions < digits && digits != 18)
            fail(e->line, "the edit word has %d digit positions; the number has %d digits",
                 positions, digits);
        return val(V_STR, 0, fmt("rpg_editw(%s, %s, %d)", v.c, c_string(c->s, c->len), c->len));
    }
    if (same(w, "CHECK") || same(w, "CHECKR")) {
        bif_args(e, 2, 3);
        Val a = need(e->args[0], V_STR), b = need(e->args[1], V_STR);
        char *start = e->nargs == 3 ? int_value(e->args[2]) : same(w, "CHECK") ? "1" : "0";
        return val(V_NUM, 0, fmt("rpg_%s(%s, %s, %s)", same(w, "CHECK") ? "check" : "checkr", a.c, b.c, start));
    }
    if (same(w, "SCANRPL")) {
        bif_args(e, 3, 3);
        Val f = need(e->args[0], V_STR), t = need(e->args[1], V_STR), x = need(e->args[2], V_STR);
        return val(V_STR, 0, fmt("rpg_scanrpl(%s, %s, %s)", f.c, t.c, x.c));
    }
    if (same(w, "MAX") || same(w, "MIN")) {
        if (e->nargs < 2) fail(e->line, "%%%s takes two or more numbers", w);
        Val r = need(e->args[0], V_NUM);
        for (int i = 1; i < e->nargs; ++i) {
            Val b = need(e->args[i], V_NUM);
            int sc = r.scale > b.scale ? r.scale : b.scale;
            int id = ++unique;
            r = val(V_NUM, sc, fmt("({ long long __a%d = %s, __b%d = %s; __a%d %s __b%d ? __a%d : __b%d; })",
                                   id, rescale(r, sc, 0), id, rescale(b, sc, 0), id,
                                   same(w, "MAX") ? ">=" : "<=", id, id, id));
        }
        return r;
    }
    if (same(w, "SIZE")) {
        bif_args(e, 1, 1);
        LV lv;
        if (!lvalue(e->args[0], &lv, 1)) fail(e->line, "%%SIZE needs a variable");
        int one = lv.t.kind == TY_CHAR ? lv.t.len : lv.t.kind == TY_VARCHAR ? lv.t.len + 2 :
                  lv.t.kind == TY_NUM ? lv.t.len / 2 + 1 : lv.t.kind == TY_IND ? 1 : 0;
        if (lv.t.kind == TY_DS) return val(V_NUM, 0, fmt("(long long)sizeof(%s)", lv.c));
        return val(V_NUM, 0, fmt("%dLL", one * (lv.t.dim ? lv.t.dim : 1)));
    }
    if (same(w, "PARMS")) {
        bif_args(e, 0, 0);
        return val(V_NUM, 0, "(long long)rpg_parms()");
    }
    if (same(w, "ERROR")) {
        bif_args(e, 0, 0);
        return val(V_STR, 0, "rpg_lit(rpg_last_error())");
    }
    fail(e->line, "%%%s is not a built-in function of Open400i RPG", w);
    return val(V_NONE, 0, "");
}

/* ---- statements ---- */

static void gen_block(Stmt *s);

static void gen_store(LV *lv, Expr *value, int half, int line);
static void gen_ds_fill(const char *base, Ds *ds, int with_inz);

static void gen_clear(const char *c, Type t)
{
    if (t.dim) {
        int id = ++unique;
        line_out("for (int __c%d = 0; __c%d < %d; ++__c%d) {", id, id, t.dim, id);
        ++indent;
        Type one = t;
        one.dim = 0;
        gen_clear(t.inds ? fmt("(%s + __c%d * %d)", c, id, field_bytes(t)) : fmt("%s[__c%d]", c, id), one);
        --indent;
        line_out("}");
        return;
    }
    LV lv;
    memset(&lv, 0, sizeof(lv));
    lv.t = t;
    lv.c = (char *)c;
    if (t.date) {
        line_out("memcpy(%s, \"0001-01-01\", 10);", c);
        return;
    }
    switch (t.kind) {
    case TY_CHAR: line_out("memset(%s, ' ', %d);", c, t.len); break;
    case TY_VARCHAR: line_out("(%s).len = 0;", c); break;
    case TY_NUM: line_out("%s", num_store(&lv, "0")); break;
    case TY_IND: line_out("%s = '0';", ind_ref(&lv)); break;
    case TY_DS: gen_ds_fill(c, t.ds, 0); break;
    }
}

/* Blanks, then every subfield cleared (numbers 0) and, with_inz, its INZ. */
static void gen_ds_fill(const char *base, Ds *ds, int with_inz)
{
    line_out("memset((%s).b, ' ', %d);", base, ds->size);
    for (Sym *f = ds->fields; f; f = f->next) {
        char *at = fmt("((%s).b + %d)", base, f->off);
        gen_clear(at, f->t);
        if (!with_inz || !f->inz) continue;
        LV lv;
        memset(&lv, 0, sizeof(lv));
        lv.t = f->t;
        lv.sym = f;
        if (!f->t.dim) {
            lv.c = at;
            gen_store(&lv, f->inz, 0, f->line);
            continue;
        }
        int id = ++unique;
        line_out("for (int __c%d = 0; __c%d < %d; ++__c%d) {", id, id, f->t.dim, id);
        ++indent;
        lv.t.dim = 0;
        lv.c = fmt("(%s + __c%d * %d)", at, id, field_bytes(f->t));
        gen_store(&lv, f->inz, 0, f->line);
        --indent;
        line_out("}");
    }
}

static void gen_store(LV *lv, Expr *value, int half, int line)
{
    error_line = line;
    if (lv->t.dim) fail(line, "assign to one element of array %s at a time", lv->sym ? lv->sym->name : "");
    if (lv->t.date) {
        Val v = gen_expr(value);
        if (v.k != V_DATE)
            fail(line, "%s is a date; give a date such as D'2026-12-07', %%DATE() or %%DATE(text)",
                 lv->sym ? lv->sym->name : "this");
        line_out("rpg_date_put(%s, %s);", lv->c, v.c);
        return;
    }
    if (value->kind == E_SPEC) {
        const char *w = value->s;
        if (same(w, "BLANK") || same(w, "BLANKS")) {
            if (lv->t.kind == TY_CHAR || lv->t.kind == TY_VARCHAR || lv->t.kind == TY_DS) {
                if (lv->t.kind == TY_VARCHAR) line_out("(%s).len = 0;", lv->c);
                else gen_clear(lv->c, lv->t);
                return;
            }
            fail(line, "*BLANKS goes into character variables");
        }
        if ((same(w, "ZERO") || same(w, "ZEROS")) && lv->t.kind == TY_CHAR) {
            line_out("memset(%s, '0', %d);", lv->c, lv->t.len);
            return;
        }
    }
    if (lv->t.kind == TY_DS) {
        LV src;
        if (lvalue(value, &src, 0) && src.t.kind == TY_DS && src.t.ds == lv->t.ds) {
            line_out("memcpy(&%s, &%s, sizeof(%s));", lv->c, src.c, lv->c);
            return;
        }
        Val v = gen_expr(value);
        if (v.k != V_STR) fail(line, "a data structure takes characters or another one of the same layout");
        line_out("rpg_set_char((%s).b, %d, %s);", lv->c, lv->t.ds->size, v.c);
        return;
    }
    Val v = gen_expr(value);
    const char *name = lv->sym ? lv->sym->name : "indicator";
    switch (lv->t.kind) {
    case TY_CHAR:
        if (v.k != V_STR) fail(line, "%s holds characters; %s", name,
                               v.k == V_NUM ? "use %CHAR() to turn the number into characters" : "use %CHAR()");
        line_out("rpg_set_char(%s, %d, %s);", lv->c, lv->t.len, v.c);
        break;
    case TY_VARCHAR:
        if (v.k != V_STR) fail(line, "%s holds characters; use %%CHAR()", name);
        line_out("rpg_set_vchar(&(%s).len, (%s).d, %d, %s);", lv->c, lv->c, lv->t.len, v.c);
        break;
    case TY_NUM:
        if (v.k != V_NUM) fail(line, "%s is a number; %s", name,
                               v.k == V_STR ? "use %DEC() or %INT() to turn characters into a number" : "an indicator is not a number");
        line_out("%s", num_store(lv, fmt("rpg_fit(%s, %d, \"%s\")", rescale(v, lv->t.scale, half), lv->t.len, name)));
        break;
    case TY_IND:
        if (v.k != V_BOOL) fail(line, "%s is an indicator; give *ON, *OFF or a condition", name);
        line_out("%s = (%s) ? '1' : '0';", ind_ref(lv), v.c);
        break;
    }
}

/* Stores what the SQL run-time hands back into a host variable: `c` is a
 * C expression of kind V_NUM (with `scale`) or V_STR. */
static void gen_sql_store(Expr *e, int kind, const char *c, int scale, int line)
{
    LV lv;
    if (!lvalue(e, &lv, 0) || lv.t.dim)
        fail(line, "an SQL host variable must be a variable (not an expression or a whole array)");
    const char *name = lv.sym ? lv.sym->name : "variable";
    if (lv.t.date || lv.t.kind == TY_CHAR) {
        if (kind != V_STR) c = fmt("rpg_char_num(%s, %d)", c, scale);
        line_out("rpg_set_char(%s, %d, %s);", lv.c, lv.t.date ? 10 : lv.t.len, c);
    } else if (lv.t.kind == TY_VARCHAR) {
        if (kind != V_STR) c = fmt("rpg_char_num(%s, %d)", c, scale);
        line_out("rpg_set_vchar(&(%s).len, (%s).d, %d, %s);", lv.c, lv.c, lv.t.len, c);
    } else if (lv.t.kind == TY_NUM) {
        if (kind == V_STR) {
            c = fmt("rpg_sql_number(%s, %d)", c, lv.t.scale);
            scale = lv.t.scale;
        }
        line_out("%s", num_store(&lv, fmt("rpg_fit(%s, %d, \"%s\")",
                                          rescale(val(V_NUM, scale, (char *)c), lv.t.scale, 0),
                                          lv.t.len, name)));
    } else {
        fail(line, "%s cannot take an SQL value; use a number, character or date variable", name);
    }
}

/* O4SQL: the inputs to the run-time, the statement, then SQLCODE, SQLSTATE,
 * SQLERRMC, SQLROWS and (when a row came back) the INTO variables. */
static void gen_sql(Stmt *s)
{
    const char *h = s->op;
    int length = s->flag, nout = 0;
    for (int i = 2; i < length && h[i] >= '0' && h[i] <= '9'; ++i) nout = nout * 10 + h[i] - '0';
    if (length < 4 || h[1] != ':' || s->nkeys < 4 + nout)
        fail(s->line, "O4SQL needs a header, SQLCODE, SQLSTATE, SQLERRMC, SQLROWS and the INTO variables");
    line_out("{");
    ++indent;
    line_out("rpg_sql_begin();");
    for (int i = 4 + nout; i < s->nkeys; ++i) {
        Val v = gen_expr(s->keys[i]);
        if (v.k == V_NUM) line_out("rpg_sql_num(%s, %d);", v.c, v.scale);
        else if (v.k == V_STR) line_out("rpg_sql_text(%s);", v.c);
        else if (v.k == V_DATE) line_out("rpg_sql_text(rpg_date_fmt(%s, 'I'));", v.c);
        else fail(s->line, "an SQL host variable must be a number, characters or a date");
    }
    line_out("rpg_sql_run(%s);", c_string(h, length));
    gen_sql_store(s->keys[0], V_NUM, "rpg_sql_code()", 0, s->line);
    gen_sql_store(s->keys[1], V_STR, "rpg_sql_state()", 0, s->line);
    gen_sql_store(s->keys[2], V_STR, "rpg_sql_message()", 0, s->line);
    gen_sql_store(s->keys[3], V_NUM, "rpg_sql_rows()", 0, s->line);
    if (nout) {
        line_out("if (rpg_sql_has_row()) {");
        ++indent;
        for (int i = 0; i < nout; ++i)
            gen_sql_store(s->keys[4 + i], V_STR, fmt("rpg_sql_value(%d)", i), 0, s->line);
        --indent;
        line_out("}");
    }
    --indent;
    line_out("}");
}

/* The key values of a file operation, in key order, into `keyvar`; the
 * C arguments "keyvar, length, parts" for the run-time call. Fewer values
 * than key fields make a partial key. */
static char *gen_key(File *f, Stmt *s, const char *keyvar)
{
    if (f->keylen == 0) fail(s->line, "%s has no key; %s by key needs a keyed file", f->ext, s->op);
    if (s->nkeys > f->nparts)
        fail(s->line, "%s has %d key field%s, not %d", f->ext, f->nparts, f->nparts == 1 ? "" : "s", s->nkeys);
    int length = 0;
    for (int i = 0; i < s->nkeys; ++i) length += f->flen[f->part[i]];
    line_out("char %s[%d];", keyvar, length);
    int at = 0;
    for (int i = 0; i < s->nkeys; ++i) {
        int k = f->part[i];
        char *to = fmt("%s + %d", keyvar, at);
        at += f->flen[k];
        if (f->ftype[k] == 'S') {
            Val v = need(s->keys[i], V_NUM);
            line_out("rpg_put_snum(%s, %d, %s, \"%s\");", to, f->flen[k], rescale(v, 0, 0), f->fname[k]);
        } else {
            Val v = gen_expr(s->keys[i]);
            if (v.k == V_DATE && f->ftype[k] == 'L') v = val(V_STR, 0, fmt("rpg_date_fmt(%s, 'I')", v.c));
            if (v.k != V_STR) fail(s->line, "key field %s takes %s", f->fname[k],
                                   f->ftype[k] == 'L' ? "a date" : "characters");
            line_out("rpg_put_text(%s, %d, %s);", to, f->flen[k], v.c);
        }
    }
    return fmt("%s, %d, %d", keyvar, length, s->nkeys);
}

/* A record number for CHAIN, SETLL or SETGT on a file without a key. */
static char *gen_rrn(File *f, Stmt *s)
{
    if (s->nkeys != 1) fail(s->line, "%s has no key: %s takes one record number", f->ext, s->op);
    return rescale(need(s->keys[0], V_NUM), 0, 0);
}

static int is_spec(Stmt *s, const char *a, const char *b)
{
    return s->nkeys == 1 && s->keys[0]->kind == E_SPEC && (same(s->keys[0]->s, a) || same(s->keys[0]->s, b));
}

static void gen_file_op(Stmt *s)
{
    File *f = find_file(s->file);
    if (!f) fail(s->line, "%s is not a file declared with DCL-F", s->file);
    const char *op = s->op;
    if (f->workstn != same(op, "EXFMT") && !same(op, "OPEN") && !same(op, "CLOSE"))
        fail(s->line, f->workstn ? "%s is a display file: use EXFMT" : "EXFMT needs a display file (DCL-F ... WORKSTN), and %s is a record file",
             f->name);
    if (same(op, "EXFMT")) {
        if (s->nkeys) fail(s->line, "EXFMT takes only the file name");
        line_out("%s_exfmt();", f->cname);
        return;
    }
    if (same(op, "OPEN") || same(op, "CLOSE")) {
        line_out("/* %s %s: record files need no opening */", op, f->name);
        return;
    }
    if (same(op, "READ") || same(op, "READP") || same(op, "WRITE") || same(op, "UPDATE")) {
        if (s->nkeys) fail(s->line, "%s takes only the file name", op);
    }
    if (same(op, "READ") || same(op, "READP")) {
        line_out("rpg_f_%s(&%s);", same(op, "READ") ? "read" : "readp", f->cname);
        line_out("if (!%s.eof) %s_in();", f->cname, f->cname);
        return;
    }
    if (same(op, "WRITE") || same(op, "UPDATE")) {
        line_out("%s_out();", f->cname);
        line_out("rpg_f_%s(&%s);", same(op, "WRITE") ? "write" : "update", f->cname);
        return;
    }
    const char *lower = same(op, "READE") ? "reade" : same(op, "READPE") ? "readpe"
                      : same(op, "CHAIN") ? "chain" : same(op, "SETLL") ? "setll"
                      : same(op, "SETGT") ? "setgt" : "delete";
    if (same(op, "READE") || same(op, "READPE")) {
        if (f->keylen == 0) fail(s->line, "%s has no key; %s needs a keyed file", f->ext, op);
        line_out("{");
        ++indent;
        if (s->nkeys) line_out("rpg_f_%s(&%s, %s);", lower, f->cname, gen_key(f, s, "__k"));
        else line_out("rpg_f_%s(&%s, 0, 0, 0);", lower, f->cname);
        line_out("if (!%s.eof) %s_in();", f->cname, f->cname);
        --indent;
        line_out("}");
        return;
    }
    if (same(op, "SETLL") || same(op, "SETGT")) {
        int start = is_spec(s, "LOVAL", "START"), end = is_spec(s, "HIVAL", "END");
        if (start || end) {
            line_out("rpg_f_%s(&%s, 0, 0, 0, %s);", lower, f->cname, start ? "RPG_SETLL_START" : "RPG_SETLL_END");
            return;
        }
        if (!s->nkeys) fail(s->line, "%s needs a key, *START or *END", op);
        if (f->keylen == 0) {
            line_out("rpg_f_set_rrn(&%s, %s, %d);", f->cname, gen_rrn(f, s), same(op, "SETGT"));
            return;
        }
        line_out("{");
        ++indent;
        line_out("rpg_f_%s(&%s, %s, RPG_SETLL_KEY);", lower, f->cname, gen_key(f, s, "__k"));
        --indent;
        line_out("}");
        return;
    }
    if (same(op, "CHAIN")) {
        if (!s->nkeys) fail(s->line, "CHAIN needs a key: CHAIN key %s", f->name);
        if (f->keylen == 0) {
            line_out("rpg_f_chain_rrn(&%s, %s);", f->cname, gen_rrn(f, s));
        } else {
            line_out("{");
            ++indent;
            line_out("rpg_f_chain(&%s, %s);", f->cname, gen_key(f, s, "__k"));
            --indent;
            line_out("}");
        }
        line_out("if (%s.found) %s_in();", f->cname, f->cname);
        return;
    }
    /* DELETE [key] */
    if (!s->nkeys) {
        line_out("rpg_f_delete(&%s, 0, 0, 0);", f->cname);
        return;
    }
    line_out("{");
    ++indent;
    line_out("rpg_f_delete(&%s, %s);", f->cname, gen_key(f, s, "__k"));
    --indent;
    line_out("}");
}

/* name(a : b); for a DCL-PR ... EXTPGM prototype: CALL_PROGRAM, then the
 * values the called program left in its parameters come back into the
 * variables passed (by reference; VALUE and CONST parameters are copies). */
static void gen_program_call(Expr *e, Proc *p)
{
    if (e->nargs != p->nparams)
        fail(e->line, "program %s takes %d parameter%s, not %d", p->extpgm, p->nparams,
             p->nparams == 1 ? "" : "s", e->nargs);
    int id = ++unique;
    line_out("{");
    ++indent;
    line_out("RpgParm __p%d[%d];", id, p->nparams ? p->nparams : 1);
    LV lvs[4];
    int i = 0;
    for (Sym *prm = p->params; prm; prm = prm->next, ++i) {
        Expr *arg = e->args[i];
        char *slot = fmt("&__p%d[%d]", id, i);
        if (prm->byref) {
            LV *lv = &lvs[i];
            if (!lvalue(arg, lv, 0))
                fail(arg->line, "parameter %d of %s is passed by reference: give a variable (or declare it VALUE or CONST)",
                     i + 1, p->name);
            if (lv->t.kind != prm->t.kind || lv->t.len != prm->t.len || lv->t.scale != prm->t.scale ||
                lv->t.date != prm->t.date)
                fail(arg->line, "parameter %d of %s needs a variable of exactly its type", i + 1, p->name);
            if (lv->t.kind == TY_CHAR) line_out("rpg_parm_set(%s, rpg_s(%s, %d));", slot, lv->c, lv->t.len);
            else if (lv->t.kind == TY_VARCHAR)
                line_out("rpg_parm_set(%s, rpg_s((%s).d, (%s).len));", slot, lv->c, lv->c);
            else line_out("rpg_parm_set(%s, rpg_char_num(%s, %d));", slot, num_load(lv), lv->t.scale);
            continue;
        }
        Val v = gen_expr(arg);
        if (prm->t.date) {
            if (v.k != V_DATE) fail(arg->line, "parameter %d of %s is a date", i + 1, p->name);
            line_out("rpg_parm_set(%s, rpg_date_fmt(%s, 'I'));", slot, v.c);
        } else if (prm->t.kind == TY_NUM) {
            if (v.k != V_NUM) fail(arg->line, "parameter %d of %s is a number", i + 1, p->name);
            line_out("rpg_parm_set(%s, rpg_char_num(rpg_fit(%s, %d, \"%s\"), %d));", slot,
                     rescale(v, prm->t.scale, 0), prm->t.len, prm->name, prm->t.scale);
        } else {
            if (v.k != V_STR) fail(arg->line, "parameter %d of %s is a character value", i + 1, p->name);
            if (prm->t.kind == TY_CHAR) line_out("rpg_parm_set(%s, rpg_fixlen(%s, %d));", slot, v.c, prm->t.len);
            else line_out("rpg_parm_set(%s, rpg_maxlen(%s, %d));", slot, v.c, prm->t.len);
        }
    }
    line_out("rpg_call(\"%s\", __p%d, %d);", p->extpgm, id, p->nparams);
    i = 0;
    for (Sym *prm = p->params; prm; prm = prm->next, ++i) {
        if (!prm->byref) continue;
        LV *lv = &lvs[i];
        char *got = fmt("rpg_parm_get(&__p%d[%d])", id, i);
        if (lv->t.kind == TY_CHAR) line_out("rpg_set_char(%s, %d, %s);", lv->c, lv->t.len, got);
        else if (lv->t.kind == TY_VARCHAR)
            line_out("rpg_set_vchar(&(%s).len, (%s).d, %d, %s);", lv->c, lv->c, lv->t.len, got);
        else
            line_out("%s", num_store(lv, fmt("rpg_fit(rpg_num_str(rpg_trim(%s), %d), %d, \"%s\")", got,
                                            lv->t.scale, lv->t.len, lv->sym ? lv->sym->name : prm->name)));
    }
    --indent;
    line_out("}");
}

static void pop_monitors(int base)
{
    if (mon_depth > base) line_out("rpg_mon_pop(%d);", mon_depth - base);
}

static char *return_value(Expr *e, Type t, int line)
{
    Val v = gen_expr(e);
    switch (t.kind) {
    case TY_NUM:
        if (v.k != V_NUM) fail(line, "the procedure returns a number");
        return fmt("rpg_fit(%s, %d, \"return value\")", rescale(v, t.scale, 0), t.len);
    case TY_CHAR:
        if (t.date) {
            if (v.k != V_DATE) fail(line, "the procedure returns a date");
            return fmt("rpg_date_fmt(%s, 'I')", v.c);
        }
        if (v.k != V_STR) fail(line, "the procedure returns characters");
        return fmt("rpg_fixlen(%s, %d)", v.c, t.len);
    case TY_VARCHAR:
        if (v.k != V_STR) fail(line, "the procedure returns characters");
        return fmt("rpg_maxlen(%s, %d)", v.c, t.len);
    case TY_IND:
        if (v.k != V_BOOL) fail(line, "the procedure returns an indicator");
        return v.c;
    }
    fail(line, "this procedure returns no value");
    return "";
}

static void gen_stmt(Stmt *s)
{
    error_line = s->line;
    line_out("rpg_line = %d;", s->line);
    line_out("rpg_tmp_release(__mark);");
    switch (s->kind) {
    case S_ASSIGN: {
        LV lv;
        if (!lvalue(s->a, &lv, 0)) {
            if (s->a->kind == E_BIF && same(s->a->s, "SUBST")) {
                /* %SUBST(var:start[:len]) = value */
                Expr *e = s->a;
                bif_args(e, 2, 3);
                LV target;
                if (!lvalue(e->args[0], &target, 0) || target.t.kind != TY_CHAR)
                    fail(s->line, "%%SUBST on the left of '=' needs a CHAR variable");
                Val v = need(s->b, V_STR);
                char *start = int_value(e->args[1]);
                char *len = e->nargs == 3 ? int_value(e->args[2]) : "0";
                line_out("{ RpgStr __t = rpg_subst(rpg_s(%s, %d), %s, %s, %d); rpg_set_char((char *)__t.p, __t.len, %s); }",
                         target.c, target.t.len, start, len, e->nargs == 3, v.c);
                break;
            }
            if (s->a->kind == E_NAME && !lookup(s->a->s)) fail(s->line, "%s is not declared", s->a->s);
            fail(s->line, "the left side of '=' must be a variable");
        }
        gen_store(&lv, s->b, s->flag, s->line);
        break;
    }
    case S_IF: {
        Val c = need(s->a, V_BOOL);
        line_out("if (%s) {", c.c);
        ++indent;
        gen_block(s->body);
        --indent;
        if (s->els) {
            line_out("} else {");
            ++indent;
            if (s->els->kind == S_IF && s->els->line && s->els->next == 0 && s->els->body != s->body)
                gen_block(s->els);
            else
                gen_block(s->els);
            --indent;
        }
        line_out("}");
        break;
    }
    case S_DOW:
    case S_DOU: {
        Val c = need(s->a, V_BOOL);
        loop_mon[loop_depth++] = mon_depth;
        if (s->kind == S_DOW) {
            line_out("for (;;) {");
            ++indent;
            line_out("rpg_tmp_release(__mark);");
            line_out("rpg_line = %d;", s->line);
            line_out("if (!%s) break;", c.c);
            gen_block(s->body);
            --indent;
            line_out("}");
        } else {
            line_out("do {");
            ++indent;
            gen_block(s->body);
            --indent;
            line_out("} while ((rpg_tmp_release(__mark), rpg_line = %d, !%s));", s->line, c.c);
        }
        --loop_depth;
        break;
    }
    case S_FOR: {
        LV lv;
        if (!lvalue(s->a, &lv, 0) || lv.t.kind != TY_NUM) fail(s->line, "FOR needs a number variable");
        if (lv.t.inds) fail(s->line, "FOR needs a standalone number variable, not a subfield");
        Val from = need(s->b, V_NUM), to = need(s->c, V_NUM);
        Val by = s->d ? need(s->d, V_NUM) : val(V_NUM, 0, "1LL");
        const char *name = lv.sym ? lv.sym->name : "FOR";
        int id = ++unique;
        line_out("long long __by%d = %s;", id, rescale(by, lv.t.scale, 0));
        line_out("if (__by%d <= 0) rpg_error(\"RPG0122\", \"FOR needs a positive BY value\", 0);", id);
        loop_mon[loop_depth++] = mon_depth;
        line_out("for (%s = rpg_fit(%s, %d, \"%s\");; %s = rpg_fit(%s(%s, __by%d), %d, \"%s\")) {", lv.c,
                 rescale(from, lv.t.scale, 0), lv.t.len, name, lv.c, s->flag ? "rpg_sub" : "rpg_add",
                 lv.c, id, lv.t.len, name);
        ++indent;
        line_out("rpg_tmp_release(__mark);");
        line_out("if (%s %s %s) break;", lv.c, s->flag ? "<" : ">", rescale(to, lv.t.scale, 0));
        gen_block(s->body);
        --indent;
        line_out("}");
        --loop_depth;
        break;
    }
    case S_SELECT: {
        int first = 1;
        for (Stmt *w = s->body; w; w = w->next) {
            Val c = need(w->a, V_BOOL);
            line_out("%sif (%s) {", first ? "" : "} else ", c.c);
            first = 0;
            ++indent;
            gen_block(w->body);
            --indent;
        }
        if (s->els) {
            if (first) {
                line_out("{");
            } else {
                line_out("} else {");
            }
            ++indent;
            gen_block(s->els);
            --indent;
            line_out("}");
        } else if (!first) {
            line_out("}");
        }
        break;
    }
    case S_ITER:
    case S_LEAVE:
        if (loop_depth == 0) fail(s->line, "%s outside a loop", s->kind == S_ITER ? "ITER" : "LEAVE");
        pop_monitors(loop_mon[loop_depth - 1]);
        line_out(s->kind == S_ITER ? "continue;" : "break;");
        break;
    case S_DUMP:
        line_out("rpg_dump(\"DUMP\");");
        break;
    case S_LEAVESR:
        if (!in_subr) fail(s->line, "LEAVESR outside a subroutine");
        pop_monitors(0);
        line_out("return;");
        break;
    case S_RETURN:
        if (in_subr) fail(s->line, "RETURN inside a subroutine; use LEAVESR");
        if (gen_proc && gen_proc->ret.kind != TY_NONE) {
            if (!s->a) fail(s->line, "%s returns a value: RETURN needs one", gen_proc->name);
            char *v = return_value(s->a, gen_proc->ret, s->line);
            if (mon_depth) {
                line_out("{");
                ++indent;
                const char *ctype = gen_proc->ret.kind == TY_NUM ? "long long" :
                                    gen_proc->ret.kind == TY_IND ? "int" : "RpgStr";
                line_out("%s __ret = %s;", ctype, v);
                pop_monitors(0);
                line_out("return __ret;");
                --indent;
                line_out("}");
            } else {
                line_out("return %s;", v);
            }
        } else {
            if (s->a) fail(s->line, "RETURN with a value, but %s returns nothing",
                           gen_proc ? gen_proc->name : "the program");
            pop_monitors(0);
            line_out(gen_proc ? "return;" : "return rpg_end();");
        }
        break;
    case S_DSPLY: {
        Val v = gen_expr(s->a);
        if (v.k == V_DUR) fail(s->line, "DSPLY shows a value, not a duration");
        char *text = v.k == V_NUM ? fmt("rpg_char_num(%s, %d)", v.c, v.scale) :
                     v.k == V_BOOL ? fmt("rpg_char_ind(%s)", v.c) :
                     v.k == V_DATE ? fmt("rpg_date_fmt(%s, 'I')", v.c) : v.c;
        if (!s->c) {
            line_out("rpg_dsply(%s);", text);
            break;
        }
        LV lv;
        if (!lvalue(s->c, &lv, 0)) fail(s->line, "the DSPLY response must be a variable");
        if (lv.t.date)
            line_out("rpg_date_put(%s, rpg_date_str(rpg_dsply_reply(%s), 'I'));", lv.c, text);
        else if (lv.t.kind == TY_CHAR)
            line_out("rpg_set_char(%s, %d, rpg_dsply_reply(%s));", lv.c, lv.t.len, text);
        else if (lv.t.kind == TY_VARCHAR)
            line_out("rpg_set_vchar(&(%s).len, (%s).d, %d, rpg_dsply_reply(%s));", lv.c, lv.c, lv.t.len, text);
        else if (lv.t.kind == TY_NUM)
            line_out("%s", num_store(&lv, fmt("rpg_fit(rpg_num_str(rpg_dsply_reply(%s), %d), %d, \"%s\")", text,
                     lv.t.scale, lv.t.len, lv.sym ? lv.sym->name : "response")));
        else
            fail(s->line, "the DSPLY response goes into a CHAR, VARCHAR or number variable");
        break;
    }
    case S_CLEAR: {
        LV lv;
        if (!lvalue(s->a, &lv, 1)) fail(s->line, "CLEAR needs a variable");
        gen_clear(lv.c, lv.t);
        break;
    }
    case S_CALL: {
        Expr *e = s->a;
        Sym *p = e->kind == E_NAME ? lookup(e->s) : 0;
        if (!p || p->kind != SY_PROC) fail(s->line, "%s is not a procedure", e->kind == E_NAME ? e->s : "this");
        if (p->proc->extpgm) {
            gen_program_call(e, p->proc);
            break;
        }
        Val v = gen_call(e, p->proc);
        line_out("%s%s;", v.k == V_NONE ? "" : "(void)", v.c);
        break;
    }
    case S_MONITOR: {
        int id = ++unique;
        line_out("{");
        ++indent;
        line_out("jmp_buf __j%d;", id);
        line_out("if (!setjmp(__j%d)) {", id);
        ++indent;
        line_out("rpg_mon_push(&__j%d);", id);
        ++mon_depth;
        gen_block(s->body);
        --mon_depth;
        line_out("rpg_mon_pop(1);");
        --indent;
        line_out("} else {");
        ++indent;
        line_out("rpg_tmp_release(__mark);");
        gen_block(s->els);
        --indent;
        line_out("}");
        --indent;
        line_out("}");
        break;
    }
    case S_FILE:
        gen_file_op(s);
        break;
    case S_SQL:
        gen_sql(s);
        break;
    case S_EXSR: {
        if (gen_proc) fail(s->line, "subroutines belong to the main part of the program");
        Sym *sr = find_in(subrs, s->op);
        if (!sr) fail(s->line, "no subroutine %s (BEGSR %s)", s->op, s->op);
        line_out("%s();", sr->c);
        break;
    }
    }
}

static void gen_block(Stmt *s)
{
    for (; s; s = s->next) gen_stmt(s);
}

/* C declaration of a variable of type t called name. */
static char *c_decl(Type t, const char *name)
{
    char *dims = t.dim ? fmt("[%d]", t.dim) : "";
    switch (t.kind) {
    case TY_CHAR: return fmt("char %s%s[%d]", name, dims, t.len);
    case TY_VARCHAR: return fmt("rpgv_%d %s%s", t.len, name, dims);
    case TY_NUM: return fmt("long long %s%s", name, dims);
    case TY_IND: return fmt("char %s%s", name, dims);
    case TY_DS: return fmt("%s %s%s", t.ds->cname, name, dims);
    }
    return fmt("int %s", name);
}

static int varchar_done[32768 + 1];
static Ds *ds_done[1024];
static int nds_done;

static void need_type(Type t)
{
    if (t.kind == TY_VARCHAR && !varchar_done[t.len]) {
        varchar_done[t.len] = 1;
        bprintf(&out_types, "typedef struct { int len; char d[%d]; } rpgv_%d;\n", t.len, t.len);
    }
    if (t.kind == TY_DS) {
        for (int i = 0; i < nds_done; ++i)
            if (ds_done[i] == t.ds) return;
        if (nds_done == 1024) fail(0, "too many data structures");
        ds_done[nds_done++] = t.ds;
        /* the subfields live in b at their offsets (see field_lv) */
        bprintf(&out_types, "typedef struct { char b[%d]; } %s;\n", t.ds->size, t.ds->cname);
    }
}

/* INZ values and clearing, element by element. */
static void gen_init(const char *c, Type t, Expr *inz, int inz_set, Sym *fields_from, int line)
{
    if (t.dim) {
        int id = ++unique;
        line_out("for (int __c%d = 0; __c%d < %d; ++__c%d) {", id, id, t.dim, id);
        ++indent;
        Type one = t;
        one.dim = 0;
        gen_init(fmt("%s[__c%d]", c, id), one, inz, inz_set, fields_from, line);
        --indent;
        line_out("}");
        return;
    }
    if (t.kind == TY_DS) {
        gen_ds_fill(c, t.ds, 1);
        return;
    }
    gen_clear(c, t);
    if (inz) {
        LV lv;
        memset(&lv, 0, sizeof(lv));
        lv.t = t;
        lv.c = (char *)c;
        gen_store(&lv, inz, 0, line);
    }
    (void)inz_set;
    (void)fields_from;
}

static void gen_file_functions(void)
{
    for (int i = 0; i < nfiles; ++i) {
        File *f = files[i];
        if (f->workstn) {
            /* Values out as NAME=value lines, the screen, values back in;
             * *IN03 and *IN12 tell whether F3 or F12 ended it. */
            Buf *saved = code;
            code = &out_code;
            line_out("static void %s_exfmt(void)", f->cname);
            line_out("{");
            ++indent;
            line_out("static char lines[1024];");
            line_out("int n = 0;");
            for (int k = 0; k < f->nfields; ++k) {
                Sym *s = f->fsym[k];
                if (s->t.kind == TY_NUM)
                    line_out("n = rpg_scr_put_num(lines, n, \"%s\", %s);", f->fname[k], s->c);
                else
                    line_out("n = rpg_scr_put_char(lines, n, \"%s\", %s, %d);", f->fname[k], s->c, f->flen[k]);
            }
            line_out("int key = rpg_exfmt(\"%s\", lines, &n, (int)sizeof(lines));", f->ext);
            for (int k = 0; k < f->nfields; ++k) {
                Sym *s = f->fsym[k];
                if (s->t.kind == TY_NUM)
                    line_out("%s = rpg_scr_get_num(lines, n, \"%s\", %s, %d);", s->c, f->fname[k], s->c, f->flen[k]);
                else
                    line_out("rpg_scr_get_char(lines, n, \"%s\", %s, %d);", f->fname[k], s->c, f->flen[k]);
            }
            line_out("rpg_in[3] = key == 3 ? '1' : '0';");
            line_out("rpg_in[12] = key == 12 ? '1' : '0';");
            --indent;
            line_out("}");
            line_out("");
            code = saved;
            continue;
        }
        bprintf(&out_data, "static RpgFile %s = {\"%s\", \"%s\", %d, %d, %d, {", f->cname, f->ext, f->name,
                f->rcdlen, f->keylen, f->nparts);
        for (int k = 0; k < f->nparts; ++k) bprintf(&out_data, "%s%d", k ? ", " : "", f->foff[f->part[k]]);
        bprintf(&out_data, "%s}, {", f->nparts ? "" : "0");
        for (int k = 0; k < f->nparts; ++k) bprintf(&out_data, "%s%d", k ? ", " : "", f->flen[f->part[k]]);
        bprintf(&out_data, "%s}};\n", f->nparts ? "" : "0");
        Buf *saved = code;
        code = &out_code;
        line_out("static void %s_in(void)", f->cname);
        line_out("{");
        ++indent;
        for (int k = 0; k < f->nfields; ++k) {
            Sym *s = f->fsym[k];
            if (s->t.kind == TY_NUM)
                line_out("%s = rpg_get_snum(%s.rec + %d, %d);", s->c, f->cname, f->foff[k], f->flen[k]);
            else
                line_out("memcpy(%s, %s.rec + %d, %d);", s->c, f->cname, f->foff[k], f->flen[k]);
        }
        --indent;
        line_out("}");
        line_out("");
        line_out("static void %s_out(void)", f->cname);
        line_out("{");
        ++indent;
        line_out("memset(%s.rec, ' ', sizeof(%s.rec));", f->cname, f->cname);
        for (int k = 0; k < f->nfields; ++k) {
            Sym *s = f->fsym[k];
            if (s->t.kind == TY_NUM)
                line_out("rpg_put_snum(%s.rec + %d, %d, %s, \"%s\");", f->cname, f->foff[k], f->flen[k], s->c, s->name);
            else
                line_out("memcpy(%s.rec + %d, %s, %d);", f->cname, f->foff[k], s->c, f->flen[k]);
        }
        --indent;
        line_out("}");
        line_out("");
        code = saved;
    }
}

static const char *c_return_type(Type t)
{
    switch (t.kind) {
    case TY_NUM: return "long long";
    case TY_CHAR:
    case TY_VARCHAR: return "RpgStr";
    case TY_IND: return "int";
    }
    return "void";
}

static char *proc_signature(Proc *p)
{
    Buf b = {0};
    bprintf(&b, "static %s %s(", c_return_type(p->ret), p->cname);
    if (!p->params) buf_put(&b, "void");
    for (Sym *s = p->params; s; s = s->next) {
        if (s != p->params) buf_put(&b, ", ");
        char *raw = mangle("v_", s->name);
        if (s->byref) {
            if (s->t.kind == TY_CHAR) bprintf(&b, "char *%s", raw);
            else {
                Type t = s->t;
                char *d = c_decl(t, fmt("*%s", raw));
                buf_put(&b, d);
            }
        } else {
            switch (s->t.kind) {
            case TY_NUM: bprintf(&b, "long long %s", raw); break;
            case TY_IND: bprintf(&b, "char %s", raw); break;
            default: bprintf(&b, "RpgStr a_%s", raw + 2); break;
            }
        }
    }
    buf_put(&b, ")");
    return b.data;
}

static void gen_proc_body(Proc *p)
{
    gen_proc = p;
    current_proc = p;
    current_locals = p->locals;
    mon_depth = 0;
    loop_depth = 0;
    code = &out_code;
    for (Sym *s = p->params; s; s = s->next) need_type(s->t);
    for (Sym *s = p->locals; s; s = s->next)
        if (s->kind == SY_VAR) need_type(s->t);
    if (p->ret.kind == TY_VARCHAR) need_type(p->ret);
    line_out("%s", proc_signature(p));
    line_out("{");
    ++indent;
    line_out("int __mark = rpg_tmp_mark();");
    for (Sym *s = p->params; s; s = s->next) {
        if (!s->byref && (s->t.kind == TY_CHAR || s->t.kind == TY_VARCHAR)) {
            line_out("%s;", c_decl(s->t, s->c));
            if (s->t.kind == TY_CHAR)
                line_out("rpg_set_char(%s, %d, a_%s);", s->c, s->t.len, s->c + 2);
            else
                line_out("rpg_set_vchar(&%s.len, %s.d, %d, a_%s);", s->c, s->c, s->t.len, s->c + 2);
        }
    }
    for (Sym *s = p->locals; s; s = s->next)
        if (s->kind == SY_VAR && s->inz_set >= 0) line_out("%s;", c_decl(s->t, s->c));
    for (Sym *s = p->locals; s; s = s->next)
        if (s->kind == SY_VAR && s->inz_set >= 0) gen_init(s->c, s->t, s->inz, s->inz_set, 0, s->line);
    gen_block(p->body);
    if (p->ret.kind == TY_NUM || p->ret.kind == TY_IND) line_out("return 0;");
    else if (p->ret.kind != TY_NONE) line_out("return rpg_s(\"\", 0);");
    else line_out("(void)__mark;");
    --indent;
    line_out("}");
    line_out("");
    current_proc = 0;
    current_locals = 0;
    gen_proc = 0;
}

/* One variable (or array element `element`) for rpg_dump_vars(). */
static void dump_one(Sym *s, const char *lv, const char *label)
{
    switch (s->t.kind) {
    case TY_NUM: line_out("rpg_dump_num(%s, %s, %d);", label, lv, s->t.scale); break;
    case TY_CHAR: line_out("rpg_dump_char(%s, %s, %d);", label, lv, s->t.len); break;
    case TY_VARCHAR: line_out("rpg_dump_char(%s, (%s).d, (%s).len);", label, lv, lv); break;
    case TY_IND: line_out("rpg_dump_char(%s, &(%s), 1);", label, lv); break;
    case TY_DS: line_out("rpg_dump_char(%s, (%s).b, %d);", label, lv, s->t.ds->size); break;
    }
}

/* rpg_dump_vars(): what DUMP and an unhandled error show (2026-12-09). */
static void gen_dump_function(void)
{
    line_out("static void rpg_dump_vars(void)");
    line_out("{");
    ++indent;
    for (int pass = 0; pass < 2; ++pass)
        for (Sym *s = pass ? main_params : globals; s; s = s->next) {
            if (s->kind != SY_VAR || (!pass && s->inz_set < 0)) continue;
            if (s->t.dim) {
                int shown = s->t.dim < 10 ? s->t.dim : 10;
                for (int i = 0; i < shown; ++i)
                    dump_one(s, fmt("%s[%d]", s->c, i), fmt("\"%s(%d)\"", s->name, i + 1));
                if (s->t.dim > shown)
                    line_out("rpg_dump_more(\"%s\", %d);", s->name, s->t.dim - shown);
            } else {
                dump_one(s, s->c, fmt("\"%s\"", s->name));
            }
        }
    line_out("rpg_dump_indicators();");
    --indent;
    line_out("}");
    line_out("");
}

static void generate(const char *program, Buf *result)
{
    /* globals */
    for (Sym *s = globals; s; s = s->next) {
        if (s->kind != SY_VAR || s->inz_set < 0) continue;
        need_type(s->t);
        bprintf(&out_data, "static %s;\n", c_decl(s->t, s->c));
    }
    for (Sym *s = main_params; s; s = s->next) {
        need_type(s->t);
        bprintf(&out_data, "static %s;\n", c_decl(s->t, s->c));
    }
    for (int i = 0; i < nprocs; ++i) bprintf(&out_proto, "%s;\n", proc_signature(procs[i]));
    for (Sym *sr = subrs; sr; sr = sr->next) bprintf(&out_proto, "static void %s(void);\n", sr->c);
    gen_file_functions();
    for (int i = 0; i < nprocs; ++i) gen_proc_body(procs[i]);
    code = &out_code;
    for (Sym *sr = subrs; sr; sr = sr->next) {
        line_out("static void %s(void)", sr->c);
        line_out("{");
        ++indent;
        line_out("int __mark = rpg_tmp_mark();");
        in_subr = 1;
        mon_depth = 0;
        loop_depth = 0;
        gen_block(sr->body);
        in_subr = 0;
        --indent;
        line_out("}");
        line_out("");
    }
    gen_dump_function();
    line_out("int main(int argc, char **argv)");
    line_out("{");
    ++indent;
    line_out("int __mark = 0;");
    line_out("rpg_begin(\"%s\", argc, argv);", program);
    line_out("rpg_dump_hook = rpg_dump_vars;");
    for (Sym *s = globals; s; s = s->next)
        if (s->kind == SY_VAR && s->inz_set >= 0) gen_init(s->c, s->t, s->inz, s->inz_set, 0, s->line);
    int index = 0;
    for (Sym *s = main_params; s; s = s->next, ++index) {
        if (s->t.kind == TY_CHAR) line_out("rpg_parm_char(%d, %s, %d);", index, s->c, s->t.len);
        else if (s->t.kind == TY_VARCHAR)
            line_out("rpg_parm_vchar(%d, &%s.len, %s.d, %d);", index, s->c, s->c, s->t.len);
        else {
            line_out("%s = rpg_fit(rpg_parm_num(%d, %d), %d, \"%s\");", s->c, index, s->t.scale, s->t.len, s->name);
            line_out("rpg_parm_bind_num(%d, &%s, %d);", index, s->c, s->t.scale);
        }
    }
    mon_depth = 0;
    loop_depth = 0;
    gen_block(main_body);
    line_out("return rpg_end();");
    --indent;
    line_out("}");

    bprintf(result, "/* Written by rpgc (Open400i RPG) from %s. */\n", source_name);
    buf_put(result, "#include <rpgrt.h>\n\n");
    if (out_types.data) buf_put(result, out_types.data);
    if (out_data.data) buf_put(result, out_data.data);
    if (out_proto.data) buf_put(result, out_proto.data);
    buf_put(result, "\n");
    if (out_code.data) buf_put(result, out_code.data);
}

/* ------------------------------------------------------------------ */
/* Driver                                                              */
/* ------------------------------------------------------------------ */

static char *read_source(const char *path, int *length)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("rpgc: cannot read %s\n", path);
        exit(1);
    }
    Buf b = {0};
    char chunk[4097];
    size_t n;
    while ((n = fread(chunk, 1, 4096, f)) > 0) {
        for (size_t i = 0; i < n; ++i)
            if (chunk[i] == 0) chunk[i] = ' ';
        chunk[n] = 0;
        buf_put(&b, chunk);
    }
    fclose(f);
    *length = b.len;
    return b.data ? b.data : dup_n("", 0);
}

static char *program_from_path(const char *path)
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    int n = 0;
    while (base[n] && base[n] != '.') ++n;
    if (n > 10) n = 10;
    return upper_n(base, n);
}

int main(int argc, char **argv)
{
    const char *output = 0, *program = 0, *input = 0;
    for (int i = 1; i < argc; ++i) {
        if (same(argv[i], "-o") && i + 1 < argc) output = argv[++i];
        else if (strncmp(argv[i], "-o", 2) == 0 && argv[i][2]) output = argv[i] + 2;
        else if (same(argv[i], "-n") && i + 1 < argc) program = argv[++i];
        else if (argv[i][0] == '-') {
            printf("usage: rpgc [-o OUT.c] [-n PROGRAM] SOURCE\n");
            return 1;
        } else input = argv[i];
    }
    if (!input) {
        printf("usage: rpgc [-o OUT.c] [-n PROGRAM] SOURCE\n");
        return 1;
    }
    source_name = input;
    if (!program) program = program_from_path(output ? output : input);
    else program = upper_n(program, (int)strlen(program));
    if (!output) output = fmt("%s.c", program);
    int length;
    char *src = read_source(input, &length);
    lex(src, length);
    parse_program();
    Buf result = {0};
    generate(program, &result);
    FILE *f = fopen(output, "w");
    if (!f) {
        printf("rpgc: cannot write %s\n", output);
        return 1;
    }
    fwrite(result.data, 1, (size_t)result.len, f);
    if (fclose(f) != 0) {
        printf("rpgc: cannot write %s\n", output);
        return 1;
    }
    int lines = 0;
    for (int i = 0; i < result.len; ++i) lines += result.data[i] == '\n';
    printf("rpgc: %s compiled into %s (%d lines of C)\n", input, output, lines);
    return 0;
}
