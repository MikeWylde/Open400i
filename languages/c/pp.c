/* occ: the C preprocessor. */
#include "occ.h"

typedef struct MacroParam MacroParam;
struct MacroParam {
    MacroParam *next;
    char *name;
};

typedef struct MacroArg MacroArg;
struct MacroArg {
    MacroArg *next;
    char *name;
    int is_va_args;
    Token *tok;
};

typedef Token *macro_handler_fn(Token *);

typedef struct Macro Macro;
struct Macro {
    Macro *next;
    char *name;
    int is_objlike;
    MacroParam *params;
    char *va_args_name;
    Token *body;
    macro_handler_fn *handler;
    int deleted;
};

/* #if nesting */
typedef struct CondIncl CondIncl;
struct CondIncl {
    CondIncl *next;
    enum { IN_THEN, IN_ELIF, IN_ELSE } ctx;
    Token *tok;
    int included;
};

#define MACRO_BUCKETS 1024
static Macro *macro_table[MACRO_BUCKETS];
static CondIncl *cond_incl;
char **include_paths;
int include_path_count;
static char **once_files;
static int once_count;
static int counter_value;

static unsigned hash_text(const char *text, int length)
{
    unsigned h = 2166136261u;
    for (int i = 0; i < length; i++) h = (h ^ (unsigned char)text[i]) * 16777619u;
    return h % MACRO_BUCKETS;
}

static Macro *find_macro(Token *token)
{
    if (token->kind != TK_IDENT) return NULL;
    for (Macro *m = macro_table[hash_text(token->loc, token->len)]; m; m = m->next)
        if ((int)strlen(m->name) == token->len && memcmp(m->name, token->loc, (size_t)token->len) == 0)
            return m->deleted ? NULL : m;
    return NULL;
}

static Macro *add_macro(char *name, int is_objlike, Token *body)
{
    Macro *m = occ_alloc(sizeof(Macro));
    m->name = name;
    m->is_objlike = is_objlike;
    m->body = body;
    unsigned h = hash_text(name, (int)strlen(name));
    m->next = macro_table[h];
    macro_table[h] = m;
    return m;
}

static void undef_macro(char *name)
{
    Token fake = {0};
    fake.kind = TK_IDENT;
    fake.loc = name;
    fake.len = (int)strlen(name);
    Macro *m = find_macro(&fake);
    if (m) m->deleted = 1;
}

/* ---- hidesets ---- */
static Hideset *new_hideset(char *name)
{
    Hideset *hs = occ_alloc(sizeof(Hideset));
    hs->name = name;
    return hs;
}

static Hideset *hideset_union(Hideset *a, Hideset *b)
{
    Hideset head = {0};
    Hideset *cur = &head;
    for (; a; a = a->next) cur = cur->next = new_hideset(a->name);
    cur->next = b;
    return head.next;
}

static int hideset_contains(Hideset *hs, char *text, int length)
{
    for (; hs; hs = hs->next)
        if ((int)strlen(hs->name) == length && strncmp(hs->name, text, (size_t)length) == 0) return 1;
    return 0;
}

static Hideset *hideset_intersection(Hideset *a, Hideset *b)
{
    Hideset head = {0};
    Hideset *cur = &head;
    for (; a; a = a->next)
        if (hideset_contains(b, a->name, (int)strlen(a->name))) cur = cur->next = new_hideset(a->name);
    return head.next;
}

static Token *add_hideset(Token *token, Hideset *hs)
{
    Token head = {0};
    Token *cur = &head;
    for (; token; token = token->next) {
        Token *t = copy_token(token);
        t->hideset = hideset_union(t->hideset, hs);
        cur = cur->next = t;
    }
    return head.next;
}

/* ---- token list helpers ---- */
static int is_hash(Token *token)
{
    return token->at_bol && token_is(token, "#");
}

static Token *skip_line(Token *token)
{
    if (token->at_bol) return token;
    warn_at_token(token, "extra token");
    while (!token->at_bol) token = token->next;
    return token;
}

static Token *append(Token *a, Token *b)
{
    if (a->kind == TK_EOF) return b;
    Token head = {0};
    Token *cur = &head;
    for (; a->kind != TK_EOF; a = a->next) cur = cur->next = copy_token(a);
    cur->next = b;
    return head.next;
}

static Token *copy_line(Token **rest, Token *token)
{
    Token head = {0};
    Token *cur = &head;
    for (; !token->at_bol; token = token->next) cur = cur->next = copy_token(token);
    cur->next = new_eof(token);
    *rest = token;
    return head.next;
}

static Token *skip_cond_incl2(Token *token)
{
    while (token->kind != TK_EOF) {
        if (is_hash(token) && (token_is(token->next, "if") || token_is(token->next, "ifdef") ||
                               token_is(token->next, "ifndef"))) {
            token = skip_cond_incl2(token->next->next);
            continue;
        }
        if (is_hash(token) && token_is(token->next, "endif")) return token->next->next;
        token = token->next;
    }
    return token;
}

static Token *skip_cond_incl(Token *token)
{
    while (token->kind != TK_EOF) {
        if (is_hash(token) && (token_is(token->next, "if") || token_is(token->next, "ifdef") ||
                               token_is(token->next, "ifndef"))) {
            token = skip_cond_incl2(token->next->next);
            continue;
        }
        if (is_hash(token) && (token_is(token->next, "elif") || token_is(token->next, "else") ||
                               token_is(token->next, "endif")))
            break;
        token = token->next;
    }
    return token;
}

static char *quote_string(char *text)
{
    Buffer b = {0};
    buffer_byte(&b, '"');
    for (char *p = text; *p; p++) {
        if (*p == '\\' || *p == '"') buffer_byte(&b, '\\');
        buffer_byte(&b, *p);
    }
    buffer_byte(&b, '"');
    buffer_byte(&b, 0);
    return (char *)b.data;
}

static Token *new_str_token(char *text, Token *tmpl)
{
    char *quoted = quote_string(text);
    File *file = new_file(tmpl->file ? tmpl->file->name : "?", tmpl->file ? tmpl->file->number : 0, quoted);
    Token *t = tokenize_text(file);
    t->line = tmpl->line;
    return t;
}

static char *join_tokens(Token *token, Token *end)
{
    Buffer b = {0};
    for (Token *t = token; t != end && t->kind != TK_EOF; t = t->next) {
        if (t != token && t->has_space) buffer_byte(&b, ' ');
        buffer_put(&b, t->loc, (size_t)t->len);
    }
    buffer_byte(&b, 0);
    return (char *)b.data;
}

static Token *stringize(Token *hash, Token *arg)
{
    char *text = join_tokens(arg, NULL);
    return new_str_token(text, hash);
}

static Token *tokenize_snippet(char *text, Token *tmpl)
{
    File *file = new_file(tmpl->file ? tmpl->file->name : "?", tmpl->file ? tmpl->file->number : 0, text);
    Token *t = tokenize_text(file);
    for (Token *x = t; x; x = x->next) x->line = tmpl->line;
    return t;
}

static Token *new_num_token(int64_t value, Token *tmpl)
{
    char *text = occ_format("%lld\n", (long long)value);
    return tokenize_snippet(text, tmpl);
}

/* ---- #if expressions ---- */
static Token *read_const_expr(Token **rest, Token *token)
{
    token = copy_line(rest, token);
    Token head = {0};
    Token *cur = &head;
    while (token->kind != TK_EOF) {
        if (token_is(token, "defined")) {
            Token *start = token;
            int paren = token_consume(&token, token->next, "(");
            if (token->kind != TK_IDENT) error_at_token(start, "macro name must be an identifier");
            Macro *m = find_macro(token);
            token = token->next;
            if (paren) token = token_skip(token, ")");
            cur = cur->next = new_num_token(m ? 1 : 0, start);
            continue;
        }
        cur = cur->next = token;
        token = token->next;
    }
    cur->next = token;
    return head.next;
}

static Token *preprocess2(Token *token);

/* A small evaluator for #if: integers only, with the C operators. */
static Token *eval_token;
static int64_t eval_cond(void);

static int64_t eval_primary(void)
{
    Token *t = eval_token;
    if (token_is(t, "(")) {
        eval_token = t->next;
        int64_t v = eval_cond();
        eval_token = token_skip(eval_token, ")");
        return v;
    }
    if (token_is(t, "-")) { eval_token = t->next; return -eval_primary(); }
    if (token_is(t, "+")) { eval_token = t->next; return eval_primary(); }
    if (token_is(t, "!")) { eval_token = t->next; return !eval_primary(); }
    if (token_is(t, "~")) { eval_token = t->next; return ~eval_primary(); }
    if (t->kind == TK_NUM) {
        eval_token = t->next;
        return t->val;
    }
    if (t->kind == TK_IDENT || t->kind == TK_KEYWORD) {
        eval_token = t->next;
        return 0;
    }
    error_at_token(t, "invalid expression in #if");
    return 0;
}

static int precedence(Token *t)
{
    static const char *const ops[][4] = {
        {"*", "/", "%", NULL}, {"+", "-", NULL, NULL}, {"<<", ">>", NULL, NULL},
        {"<", "<=", ">", ">="}, {"==", "!=", NULL, NULL}, {"&", NULL, NULL, NULL},
        {"^", NULL, NULL, NULL}, {"|", NULL, NULL, NULL}, {"&&", NULL, NULL, NULL},
        {"||", NULL, NULL, NULL},
    };
    if (t->kind != TK_PUNCT) return -1;
    for (int level = 0; level < 10; level++)
        for (int i = 0; i < 4 && ops[level][i]; i++)
            if (token_is(t, ops[level][i])) return 10 - level;
    return -1;
}

static int64_t eval_binary(int min_prec)
{
    int64_t lhs = eval_primary();
    for (;;) {
        Token *op = eval_token;
        int prec = precedence(op);
        if (prec < min_prec || prec < 0) return lhs;
        eval_token = op->next;
        int64_t rhs = eval_binary(prec + 1);
        if (token_is(op, "*")) lhs = lhs * rhs;
        else if (token_is(op, "/")) { if (rhs == 0) error_at_token(op, "division by zero"); lhs = lhs / rhs; }
        else if (token_is(op, "%")) { if (rhs == 0) error_at_token(op, "division by zero"); lhs = lhs % rhs; }
        else if (token_is(op, "+")) lhs = lhs + rhs;
        else if (token_is(op, "-")) lhs = lhs - rhs;
        else if (token_is(op, "<<")) lhs = lhs << rhs;
        else if (token_is(op, ">>")) lhs = lhs >> rhs;
        else if (token_is(op, "<")) lhs = lhs < rhs;
        else if (token_is(op, "<=")) lhs = lhs <= rhs;
        else if (token_is(op, ">")) lhs = lhs > rhs;
        else if (token_is(op, ">=")) lhs = lhs >= rhs;
        else if (token_is(op, "==")) lhs = lhs == rhs;
        else if (token_is(op, "!=")) lhs = lhs != rhs;
        else if (token_is(op, "&")) lhs = lhs & rhs;
        else if (token_is(op, "^")) lhs = lhs ^ rhs;
        else if (token_is(op, "|")) lhs = lhs | rhs;
        else if (token_is(op, "&&")) lhs = lhs && rhs;
        else if (token_is(op, "||")) lhs = lhs || rhs;
    }
}

static int64_t eval_cond(void)
{
    int64_t c = eval_binary(0);
    if (token_is(eval_token, "?")) {
        eval_token = eval_token->next;
        int64_t a = eval_cond();
        eval_token = token_skip(eval_token, ":");
        int64_t b = eval_cond();
        return c ? a : b;
    }
    return c;
}

static int64_t eval_const_expr(Token **rest, Token *token)
{
    Token *start = token;
    Token *expr = read_const_expr(rest, token->next);
    expr = preprocess2(expr);
    if (expr->kind == TK_EOF) error_at_token(start, "no expression");
    for (Token *t = expr; t->kind != TK_EOF; t = t->next) {
        if (t->kind == TK_IDENT) {
            Token *next = t->next;
            *t = *new_num_token(0, t);
            t->next = next;
        }
    }
    convert_pp_tokens(expr);
    eval_token = expr;
    int64_t value = eval_cond();
    if (eval_token->kind != TK_EOF) error_at_token(eval_token, "extra token");
    return value;
}

static CondIncl *push_cond_incl(Token *token, int included)
{
    CondIncl *ci = occ_alloc(sizeof(CondIncl));
    ci->next = cond_incl;
    ci->ctx = IN_THEN;
    ci->tok = token;
    ci->included = included;
    cond_incl = ci;
    return ci;
}

/* ---- #define ---- */
static MacroParam *read_macro_params(Token **rest, Token *token, char **va_args_name)
{
    MacroParam head = {0};
    MacroParam *cur = &head;
    while (!token_is(token, ")")) {
        if (cur != &head) token = token_skip(token, ",");
        if (token_is(token, "...")) {
            *va_args_name = "__VA_ARGS__";
            *rest = token_skip(token->next, ")");
            return head.next;
        }
        if (token->kind != TK_IDENT) error_at_token(token, "expected an identifier");
        if (token_is(token->next, "...")) {
            *va_args_name = token_text(token);
            *rest = token_skip(token->next->next, ")");
            return head.next;
        }
        MacroParam *p = occ_alloc(sizeof(MacroParam));
        p->name = token_text(token);
        cur = cur->next = p;
        token = token->next;
    }
    *rest = token->next;
    return head.next;
}

static void read_macro_definition(Token **rest, Token *token)
{
    if (token->kind != TK_IDENT) error_at_token(token, "macro name must be an identifier");
    char *name = token_text(token);
    token = token->next;
    if (!token->has_space && token_is(token, "(")) {
        char *va_args_name = NULL;
        MacroParam *params = read_macro_params(&token, token->next, &va_args_name);
        Macro *m = add_macro(name, 0, copy_line(rest, token));
        m->params = params;
        m->va_args_name = va_args_name;
    } else {
        add_macro(name, 1, copy_line(rest, token));
    }
}

/* ---- macro expansion ---- */
static MacroArg *read_macro_arg_one(Token **rest, Token *token, int read_rest)
{
    Token head = {0};
    Token *cur = &head;
    int level = 0;
    for (;;) {
        if (level == 0 && token_is(token, ")")) break;
        if (level == 0 && !read_rest && token_is(token, ",")) break;
        if (token->kind == TK_EOF) error_at_token(token, "premature end of input");
        if (token_is(token, "(")) level++;
        else if (token_is(token, ")")) level--;
        cur = cur->next = copy_token(token);
        token = token->next;
    }
    cur->next = new_eof(token);
    MacroArg *arg = occ_alloc(sizeof(MacroArg));
    arg->tok = head.next;
    *rest = token;
    return arg;
}

static MacroArg *read_macro_args(Token **rest, Token *token, MacroParam *params, char *va_args_name)
{
    Token *start = token;
    token = token->next->next;
    MacroArg head = {0};
    MacroArg *cur = &head;
    MacroParam *pp = params;
    for (; pp; pp = pp->next) {
        if (cur != &head) token = token_skip(token, ",");
        cur = cur->next = read_macro_arg_one(&token, token, 0);
        cur->name = pp->name;
    }
    if (va_args_name) {
        MacroArg *arg;
        if (token_is(token, ")")) {
            arg = occ_alloc(sizeof(MacroArg));
            arg->tok = new_eof(token);
        } else {
            if (pp != params) token = token_skip(token, ",");
            arg = read_macro_arg_one(&token, token, 1);
        }
        arg->name = va_args_name;
        arg->is_va_args = 1;
        cur = cur->next = arg;
    } else if (pp) {
        error_at_token(start, "too many arguments");
    }
    token = token_skip(token, ")");
    *rest = token;
    return head.next;
}

static MacroArg *find_arg(MacroArg *args, Token *token)
{
    for (MacroArg *ap = args; ap; ap = ap->next)
        if (token->len == (int)strlen(ap->name) && strncmp(token->loc, ap->name, (size_t)token->len) == 0)
            return ap;
    return NULL;
}

static Token *paste(Token *lhs, Token *rhs)
{
    char *text = occ_format("%.*s%.*s\n", lhs->len, lhs->loc, rhs->len, rhs->loc);
    Token *token = tokenize_snippet(text, lhs);
    if (token->next->kind != TK_EOF) error_at_token(lhs, "pasting forms '%s', an invalid token", text);
    return token;
}

static int has_varargs(MacroArg *args)
{
    for (MacroArg *ap = args; ap; ap = ap->next)
        if (ap->is_va_args) return ap->tok->kind != TK_EOF;
    return 0;
}

static Token *substitute(Token *token, MacroArg *args)
{
    Token head = {0};
    Token *cur = &head;
    while (token->kind != TK_EOF) {
        if (token_is(token, "#")) {
            MacroArg *arg = find_arg(args, token->next);
            if (!arg) error_at_token(token->next, "'#' is not followed by a macro parameter");
            cur = cur->next = stringize(token, arg->tok);
            token = token->next->next;
            continue;
        }
        /* , ## __VA_ARGS__ drops the comma when there are no arguments. */
        if (token_is(token, ",") && token_is(token->next, "##")) {
            MacroArg *arg = find_arg(args, token->next->next);
            if (arg && arg->is_va_args) {
                if (arg->tok->kind == TK_EOF) {
                    token = token->next->next->next;
                } else {
                    cur = cur->next = copy_token(token);
                    token = token->next->next;
                }
                continue;
            }
        }
        if (token_is(token, "##")) {
            if (cur == &head) error_at_token(token, "'##' cannot appear at start of macro expansion");
            if (token->next->kind == TK_EOF) error_at_token(token, "'##' cannot appear at end of macro expansion");
            MacroArg *arg = find_arg(args, token->next);
            if (arg) {
                if (arg->tok->kind != TK_EOF) {
                    *cur = *paste(cur, arg->tok);
                    for (Token *t = arg->tok->next; t->kind != TK_EOF; t = t->next)
                        cur = cur->next = copy_token(t);
                }
                token = token->next->next;
                continue;
            }
            *cur = *paste(cur, token->next);
            token = token->next->next;
            continue;
        }
        MacroArg *arg = find_arg(args, token);
        if (arg && token_is(token->next, "##")) {
            Token *rhs = token->next->next;
            if (arg->tok->kind == TK_EOF) {
                MacroArg *arg2 = find_arg(args, rhs);
                if (arg2) {
                    for (Token *t = arg2->tok; t->kind != TK_EOF; t = t->next) cur = cur->next = copy_token(t);
                } else {
                    cur = cur->next = copy_token(rhs);
                }
                token = rhs->next;
                continue;
            }
            for (Token *t = arg->tok; t->kind != TK_EOF; t = t->next) cur = cur->next = copy_token(t);
            token = token->next;
            continue;
        }
        if (token_is(token, "__VA_OPT__") && token_is(token->next, "(")) {
            MacroArg *opt = read_macro_arg_one(&token, token->next->next, 1);
            if (has_varargs(args))
                for (Token *t = opt->tok; t->kind != TK_EOF; t = t->next) cur = cur->next = t;
            token = token_skip(token, ")");
            continue;
        }
        if (arg) {
            Token *t = preprocess2(arg->tok);
            if (t->kind != TK_EOF) t->at_bol = token->at_bol, t->has_space = token->has_space;
            for (; t->kind != TK_EOF; t = t->next) cur = cur->next = copy_token(t);
            token = token->next;
            continue;
        }
        cur = cur->next = copy_token(token);
        token = token->next;
    }
    cur->next = token;
    return head.next;
}

static int expand_macro(Token **rest, Token *token)
{
    if (hideset_contains(token->hideset, token->loc, token->len)) return 0;
    Macro *m = find_macro(token);
    if (!m) return 0;
    if (m->handler) {
        *rest = m->handler(token);
        (*rest)->next = token->next;
        return 1;
    }
    if (m->is_objlike) {
        Hideset *hs = hideset_union(token->hideset, new_hideset(m->name));
        Token *body = add_hideset(m->body, hs);
        for (Token *t = body; t->kind != TK_EOF; t = t->next) t->origin = token;
        *rest = append(body, token->next);
        if (*rest != token->next) { /* an empty expansion leaves the next token as it is */
            (*rest)->at_bol = token->at_bol;
            (*rest)->has_space = token->has_space;
        }
        return 1;
    }
    if (!token_is(token->next, "(")) return 0;
    Token *macro_token = token;
    MacroArg *args = read_macro_args(&token, token, m->params, m->va_args_name);
    Token *rparen = token;
    Hideset *hs = hideset_intersection(macro_token->hideset, rparen->hideset);
    hs = hideset_union(hs, new_hideset(m->name));
    Token *body = substitute(m->body, args);
    body = add_hideset(body, hs);
    for (Token *t = body; t->kind != TK_EOF; t = t->next) t->origin = macro_token;
    *rest = append(body, token);
    if (*rest != token) {
        (*rest)->at_bol = macro_token->at_bol;
        (*rest)->has_space = macro_token->has_space;
    }
    return 1;
}

/* ---- #include ---- */
static char *directory_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    if (slash == NULL) return ".";
    return occ_strndup(path, (size_t)(slash - path));
}

static int file_exists(const char *path)
{
    if (occ_builtin_file(path, NULL)) return 1;
    FILE *f = fopen(path, "rb");
    if (f == NULL) return 0;
    fclose(f);
    return 1;
}

static char *search_include(const char *name)
{
    if (name[0] == '/') return occ_strndup(name, strlen(name));
    for (int i = 0; i < include_path_count; i++) {
        char *path = occ_format("%s/%s", include_paths[i], name);
        if (file_exists(path)) return path;
    }
    return NULL;
}

static char *read_include_name(Token **rest, Token *token, int *quoted)
{
    if (token->kind == TK_STR) {
        *quoted = 1;
        *rest = skip_line(token->next);
        return occ_strndup(token->loc + 1, (size_t)token->len - 2);
    }
    if (token_is(token, "<")) {
        Token *start = token;
        for (; !token_is(token, ">"); token = token->next)
            if (token->at_bol || token->kind == TK_EOF) error_at_token(start, "expected '>'");
        *quoted = 0;
        *rest = skip_line(token->next);
        return join_tokens(start->next, token);
    }
    if (token->kind == TK_IDENT) {
        Token *expanded = preprocess2(copy_line(rest, token));
        return read_include_name(&token, expanded, quoted);
    }
    error_at_token(token, "expected a filename");
    return NULL;
}

static Token *include_file(Token *token, char *path, Token *filename_token)
{
    for (int i = 0; i < once_count; i++)
        if (strcmp(once_files[i], path) == 0) return token;
    Token *included = tokenize_file(path);
    if (!included) error_at_token(filename_token, "%s: cannot open file", path);
    return append(included, token);
}

static void read_line_marker(Token **rest, Token *token)
{
    /* #line N "file" and GNU "# N file": accepted, positions not remapped. */
    while (!token->at_bol) token = token->next;
    *rest = token;
}

static Token *preprocess2(Token *token)
{
    Token head = {0};
    Token *cur = &head;
    while (token->kind != TK_EOF) {
        if (expand_macro(&token, token)) continue;
        if (!is_hash(token)) {
            cur = cur->next = token;
            token = token->next;
            continue;
        }
        Token *start = token;
        token = token->next;
        if (token->at_bol) continue; /* null directive */
        if (token_is(token, "include") || token_is(token, "include_next")) {
            int quoted;
            char *name = read_include_name(&token, token->next, &quoted);
            char *path = NULL;
            if (quoted && name[0] != '/') {
                /* A file with no directory part looks beside itself by the
                 * bare name (stream-file names have no "./"). */
                char *candidate = strchr(start->file->name, '/')
                    ? occ_format("%s/%s", directory_of(start->file->name), name)
                    : name;
                if (file_exists(candidate)) path = candidate;
            }
            if (!path) path = search_include(name);
            if (!path) error_at_token(start, "%s: file not found", name);
            token = include_file(token, path, start->next->next);
            continue;
        }
        if (token_is(token, "define")) {
            read_macro_definition(&token, token->next);
            continue;
        }
        if (token_is(token, "undef")) {
            token = token->next;
            if (token->kind != TK_IDENT) error_at_token(token, "macro name must be an identifier");
            undef_macro(token_text(token));
            token = skip_line(token->next);
            continue;
        }
        if (token_is(token, "if")) {
            int64_t value = eval_const_expr(&token, token);
            push_cond_incl(start, value != 0);
            if (!value) token = skip_cond_incl(token);
            continue;
        }
        if (token_is(token, "ifdef") || token_is(token, "ifndef")) {
            int negate = token_is(token, "ifndef");
            int defined = find_macro(token->next) != NULL;
            push_cond_incl(token, negate ? !defined : defined);
            token = skip_line(token->next->next);
            if (negate ? defined : !defined) token = skip_cond_incl(token);
            continue;
        }
        if (token_is(token, "elif")) {
            if (!cond_incl || cond_incl->ctx == IN_ELSE) error_at_token(start, "stray #elif");
            cond_incl->ctx = IN_ELIF;
            if (!cond_incl->included && eval_const_expr(&token, token))
                cond_incl->included = 1;
            else
                token = skip_cond_incl(token);
            continue;
        }
        if (token_is(token, "else")) {
            if (!cond_incl || cond_incl->ctx == IN_ELSE) error_at_token(start, "stray #else");
            cond_incl->ctx = IN_ELSE;
            token = skip_line(token->next);
            if (cond_incl->included) token = skip_cond_incl(token);
            continue;
        }
        if (token_is(token, "endif")) {
            if (!cond_incl) error_at_token(start, "stray #endif");
            cond_incl = cond_incl->next;
            token = skip_line(token->next);
            continue;
        }
        if (token->kind == TK_NUM) {
            read_line_marker(&token, token);
            continue;
        }
        if (token_is(token, "line")) {
            read_line_marker(&token, token->next);
            continue;
        }
        if (token_is(token, "pragma")) {
            if (token_is(token->next, "once")) {
                once_files = realloc(once_files, sizeof(char *) * (size_t)(once_count + 1));
                once_files[once_count++] = token->file->name;
            }
            do token = token->next; while (!token->at_bol);
            continue;
        }
        if (token_is(token, "error")) error_at_token(token, "#error");
        if (token_is(token, "warning")) {
            warn_at_token(token, "#warning");
            do token = token->next; while (!token->at_bol);
            continue;
        }
        error_at_token(token, "invalid preprocessor directive");
    }
    cur->next = token;
    return head.next;
}

void define_macro(const char *name, const char *body)
{
    Token fake = {0};
    fake.line = 0;
    fake.file = new_file("<built-in>", 0, "");
    char *text = occ_format("%s\n", body);
    Token *token = tokenize_snippet(text, &fake);
    add_macro(occ_strndup(name, strlen(name)), 1, token);
}

void add_include_path(const char *path)
{
    include_paths = realloc(include_paths, sizeof(char *) * (size_t)(include_path_count + 1));
    include_paths[include_path_count++] = occ_strndup(path, strlen(path));
}

static Token *file_macro(Token *tmpl)
{
    while (tmpl->origin) tmpl = tmpl->origin;
    return new_str_token(tmpl->file->name, tmpl);
}

static Token *line_macro(Token *tmpl)
{
    while (tmpl->origin) tmpl = tmpl->origin;
    return new_num_token(tmpl->line, tmpl);
}

static Token *counter_macro(Token *tmpl)
{
    return new_num_token(counter_value++, tmpl);
}

static void add_builtin(char *name, macro_handler_fn *fn)
{
    Macro *m = add_macro(name, 1, NULL);
    m->handler = fn;
}

static void init_macros(void)
{
    define_macro("__STDC__", "1");
    define_macro("__STDC_VERSION__", "201112L");
    define_macro("__STDC_HOSTED__", "1");
    define_macro("__STDC_NO_ATOMICS__", "1");
    define_macro("__STDC_NO_COMPLEX__", "1");
    define_macro("__STDC_NO_THREADS__", "1");
    define_macro("__STDC_NO_VLA__", "1");
    define_macro("__OPEN400I__", "1");
    define_macro("__occ__", "1");
    define_macro("__powerpc64__", "1");
    define_macro("__PPC64__", "1");
    define_macro("__BIG_ENDIAN__", "1");
    define_macro("_CALL_ELF", "2");
    define_macro("__LP64__", "1");
    define_macro("_LP64", "1");
    define_macro("__CHAR_UNSIGNED__", "1");
    define_macro("__SIZEOF_INT__", "4");
    define_macro("__SIZEOF_LONG__", "8");
    define_macro("__SIZEOF_LONG_LONG__", "8");
    define_macro("__SIZEOF_POINTER__", "8");
    define_macro("__SIZEOF_SHORT__", "2");
    define_macro("__SIZEOF_FLOAT__", "4");
    define_macro("__SIZEOF_DOUBLE__", "8");
    define_macro("__SIZE_TYPE__", "unsigned long");
    define_macro("__PTRDIFF_TYPE__", "long");
    define_macro("__alignof__", "_Alignof");
    define_macro("__const", "const");
    define_macro("__volatile__", "volatile");
    define_macro("__signed__", "signed");
    add_builtin("__FILE__", file_macro);
    add_builtin("__LINE__", line_macro);
    add_builtin("__COUNTER__", counter_macro);
    define_macro("__DATE__", "\"Jan  1 2026\"");
    define_macro("__TIME__", "\"00:00:00\"");
}

/* Adjacent string literals become one. */
static void join_adjacent_strings(Token *token)
{
    for (Token *t = token; t->kind != TK_EOF; t = t->next) {
        if (t->kind != TK_STR || t->next->kind != TK_STR) continue;
        Token *end = t->next;
        int length = t->ty->array_len - 1;
        for (; end->kind == TK_STR; end = end->next) length += end->ty->array_len - 1;
        char *buffer = occ_alloc((size_t)length + 1);
        int at = 0;
        for (Token *s = t; s != end; s = s->next) {
            memcpy(buffer + at, s->str, (size_t)s->ty->array_len - 1);
            at += s->ty->array_len - 1;
        }
        Token *joined = copy_token(t);
        joined->str = buffer;
        joined->ty = array_of(ty_char, length + 1);
        joined->next = end;
        *t = *joined;
    }
}

static int initialized;

void pp_new_unit(void)
{
    memset(macro_table, 0, sizeof(macro_table));
    cond_incl = NULL;
    once_count = 0;
    initialized = 1;
    init_macros();
}

Token *preprocess(Token *token)
{
    if (!initialized) {
        initialized = 1;
        init_macros();
    }
    token = preprocess2(token);
    if (cond_incl) error_at_token(cond_incl->tok, "unterminated conditional directive");
    convert_pp_tokens(token);
    join_adjacent_strings(token);
    for (Token *t = token; t; t = t->next) t->line = t->line; /* keep */
    return token;
}
