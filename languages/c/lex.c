/* occ: helpers and the tokenizer. */
#include "occ.h"

static File *current_file;
static int file_count;

/*
 * Memory. Outside a translation unit occ_alloc is calloc. Inside one
 * (occ_unit_begin .. occ_unit_end) it takes from 1 MiB chunks that are all
 * freed when the unit ends: tokens, syntax trees and types are not needed
 * once the unit's object is made (and persisted by persist_object).
 */
typedef struct Chunk Chunk;
struct Chunk {
    Chunk *next;
    size_t size, used;
};
#define CHUNK_BYTES (1024 * 1024)
#define CHUNK_HEADER ((sizeof(Chunk) + 15) & ~(size_t)15)
static Chunk *unit_chunks;   /* all chunks of the unit */
static Chunk *unit_current;  /* the chunk small allocations come from */
static int in_unit;

static Chunk *new_chunk(size_t size)
{
    Chunk *c = calloc(1, CHUNK_HEADER + size);
    if (c == NULL) occ_fatal("out of memory");
    c->size = size;
    c->next = unit_chunks;
    unit_chunks = c;
    return c;
}

void *occ_alloc(size_t size)
{
    if (!in_unit) {
        void *memory = calloc(1, size ? size : 1);
        if (memory == NULL) occ_fatal("out of memory");
        return memory;
    }
    size = (size + 15) & ~(size_t)15;
    if (size > CHUNK_BYTES / 8) return (char *)new_chunk(size) + CHUNK_HEADER;
    if (!unit_current || unit_current->used + size > unit_current->size)
        unit_current = new_chunk(CHUNK_BYTES);
    void *p = (char *)unit_current + CHUNK_HEADER + unit_current->used;
    unit_current->used += size;
    return p;
}

void occ_unit_begin(void)
{
    in_unit = 1;
}

/* Persistent allocations again (for persist_object), the unit's still there. */
void occ_unit_pause(void)
{
    in_unit = 0;
}

void occ_unit_end(void)
{
    while (unit_chunks) {
        Chunk *next = unit_chunks->next;
        free(unit_chunks);
        unit_chunks = next;
    }
    unit_current = NULL;
    in_unit = 0;
}

char *occ_strndup(const char *text, size_t length)
{
    char *copy = occ_alloc(length + 1);
    memcpy(copy, text, length);
    return copy;
}

char *occ_format(const char *format, ...)
{
    char small[256];
    va_list ap;
    va_start(ap, format);
    int length = vsnprintf(small, sizeof(small), format, ap);
    va_end(ap);
    char *text = occ_alloc((size_t)length + 1);
    va_start(ap, format);
    vsnprintf(text, (size_t)length + 1, format, ap);
    va_end(ap);
    return text;
}

void occ_fatal(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    fprintf(stderr, "occ: ");
    vfprintf(stderr, format, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}

static void report(Token *token, const char *kind, const char *format, va_list ap)
{
    while (token->origin != NULL) token = token->origin;
    fprintf(stderr, "%s:%d: %s: ", token->file ? token->file->name : "?", token->line, kind);
    vfprintf(stderr, format, ap);
    fprintf(stderr, " (near '%.*s')\n", token->len > 30 ? 30 : token->len, token->loc);
}

void error_at_token(Token *token, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    report(token, "error", format, ap);
    va_end(ap);
    exit(1);
}

void warn_at_token(Token *token, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    report(token, "warning", format, ap);
    va_end(ap);
}

/*
 * Built-in files (builtin.c, made by mkbuiltin.py): the headers and the C
 * library under "<builtin>/", so an occ running inside Open400i needs no
 * files besides the program's own sources.
 */
const char *occ_builtin_file(const char *path, size_t *length)
{
    static const char prefix[] = "<builtin>/";
    if (strncmp(path, prefix, sizeof(prefix) - 1) != 0) return NULL;
    path += sizeof(prefix) - 1;
    for (int i = 0; i < occ_builtin_count; i++)
        if (strcmp(occ_builtins[i].name, path) == 0) {
            if (length) *length = occ_builtins[i].length;
            return occ_builtins[i].text;
        }
    return NULL;
}

char *read_whole_file(const char *path, size_t *length)
{
    size_t builtin_length = 0;
    const char *builtin = occ_builtin_file(path, &builtin_length);
    if (builtin) {
        char *copy = occ_alloc(builtin_length + 2);
        memcpy(copy, builtin, builtin_length);
        if (builtin_length == 0 || copy[builtin_length - 1] != '\n') copy[builtin_length++] = '\n';
        if (length != NULL) *length = builtin_length;
        return copy;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) return NULL;
    Buffer buffer = {0};
    char chunk[4096];
    for (;;) {
        size_t got = fread(chunk, 1, sizeof(chunk), file);
        if (got == 0) break;
        buffer_put(&buffer, chunk, got);
    }
    fclose(file);
    /* End with a newline and a NUL. */
    if (buffer.length == 0 || buffer.data[buffer.length - 1] != '\n') buffer_byte(&buffer, '\n');
    buffer_byte(&buffer, 0);
    if (length != NULL) *length = buffer.length - 1;
    return (char *)buffer.data;
}

unsigned char *read_binary_file(const char *path, size_t *length)
{
    size_t builtin_length = 0;
    const char *builtin = occ_builtin_file(path, &builtin_length);
    if (builtin) {
        unsigned char *copy = occ_alloc(builtin_length + 1);
        memcpy(copy, builtin, builtin_length);
        *length = builtin_length;
        return copy;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) return NULL;
    /* One allocation of the exact size: libraries are megabytes. */
    long size = -1;
    if (fseek(file, 0, SEEK_END) == 0) size = ftell(file);
    if (size >= 0 && fseek(file, 0, SEEK_SET) == 0) {
        unsigned char *data = malloc((size_t)size + 1);
        if (!data) occ_fatal("out of memory");
        size_t got = fread(data, 1, (size_t)size, file);
        fclose(file);
        data[got] = 0;
        *length = got;
        return data;
    }
    Buffer buffer = {0};
    char chunk[4096];
    for (;;) {
        size_t got = fread(chunk, 1, sizeof(chunk), file);
        if (got == 0) break;
        buffer_put(&buffer, chunk, got);
    }
    fclose(file);
    buffer_byte(&buffer, 0);
    *length = buffer.length - 1;
    return buffer.data;
}

void buffer_put(Buffer *buffer, const void *bytes, size_t length)
{
    if (buffer->length + length > buffer->capacity) {
        size_t capacity = buffer->capacity ? buffer->capacity * 2 : 256;
        while (capacity < buffer->length + length) capacity *= 2;
        /* malloc memory, not occ_alloc: buffers outlive units and are freed. */
        unsigned char *data = realloc(buffer->data, capacity);
        if (data == NULL) occ_fatal("out of memory");
        buffer->data = data;
        buffer->capacity = capacity;
    }
    if (length) memcpy(buffer->data + buffer->length, bytes, length);
    buffer->length += length;
}

void buffer_byte(Buffer *buffer, int byte)
{
    unsigned char value = (unsigned char)byte;
    buffer_put(buffer, &value, 1);
}

void buffer_align(Buffer *buffer, size_t alignment)
{
    while (buffer->length % alignment) buffer_byte(buffer, 0);
}

/* ---- tokens ---- */

int token_is(Token *token, const char *text)
{
    return (int)strlen(text) == token->len && memcmp(token->loc, text, (size_t)token->len) == 0 &&
           token->kind != TK_STR;
}

Token *token_skip(Token *token, const char *text)
{
    if (!token_is(token, text)) error_at_token(token, "expected '%s'", text);
    return token->next;
}

int token_consume(Token **rest, Token *token, const char *text)
{
    if (token_is(token, text)) {
        *rest = token->next;
        return 1;
    }
    *rest = token;
    return 0;
}

char *token_text(Token *token)
{
    return occ_strndup(token->loc, (size_t)token->len);
}

Token *copy_token(Token *token)
{
    Token *copy = occ_alloc(sizeof(Token));
    *copy = *token;
    copy->next = NULL;
    return copy;
}

Token *new_eof(Token *token)
{
    Token *eof = copy_token(token);
    eof->kind = TK_EOF;
    eof->len = 0;
    return eof;
}

static int at_line_start;
static int had_space;

static Token *new_token(TokenKind kind, char *start, char *end)
{
    Token *token = occ_alloc(sizeof(Token));
    token->kind = kind;
    token->loc = start;
    token->len = (int)(end - start);
    token->file = current_file;
    token->at_bol = at_line_start;
    token->has_space = had_space;
    at_line_start = had_space = 0;
    return token;
}

static int is_ident_start(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

static int is_ident_char(int c)
{
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

static int is_digit(int c)
{
    return c >= '0' && c <= '9';
}

static int hex_value(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c - 'A' + 10;
}

static int is_hex(int c)
{
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int punct_length(const char *p)
{
    static const char *const puncts[] = {
        "<<=", ">>=", "...", "==", "!=", "<=", ">=", "->", "+=", "-=", "*=", "/=", "++", "--",
        "%=", "&=", "|=", "^=", "&&", "||", "<<", ">>", "##",
    };
    for (size_t i = 0; i < sizeof(puncts) / sizeof(puncts[0]); ++i) {
        size_t length = strlen(puncts[i]);
        if (strncmp(p, puncts[i], length) == 0) return (int)length;
    }
    return strchr("+-*/%&|^~!=<>?:;,.()[]{}#", *p) && *p ? 1 : 0;
}

static int read_escape(char **rest, char *p)
{
    if (*p >= '0' && *p <= '7') {
        int c = *p++ - '0';
        if (*p >= '0' && *p <= '7') {
            c = (c << 3) + (*p++ - '0');
            if (*p >= '0' && *p <= '7') c = (c << 3) + (*p++ - '0');
        }
        *rest = p;
        return c;
    }
    if (*p == 'x') {
        p++;
        int c = 0;
        while (is_hex(*p)) c = (c << 4) + hex_value(*p++);
        *rest = p;
        return c;
    }
    *rest = p + 1;
    switch (*p) {
    case 'a': return 7;
    case 'b': return 8;
    case 't': return 9;
    case 'n': return 10;
    case 'v': return 11;
    case 'f': return 12;
    case 'r': return 13;
    case 'e': return 27;
    default: return *p;
    }
}

static char *string_end(char *p, char quote)
{
    for (; *p != quote; p++) {
        if (*p == '\n' || *p == '\0') {
            Token fake = {0};
            fake.loc = p;
            fake.file = current_file;
            error_at_token(&fake, "unclosed literal");
        }
        if (*p == '\\') p++;
    }
    return p;
}

static Token *read_string(char *start, char *quote)
{
    char *end = string_end(quote + 1, '"');
    char *buffer = occ_alloc((size_t)(end - quote));
    int length = 0;
    for (char *p = quote + 1; p < end;) {
        if (*p == '\\')
            buffer[length++] = (char)read_escape(&p, p + 1);
        else
            buffer[length++] = *p++;
    }
    Token *token = new_token(TK_STR, start, end + 1);
    token->ty = array_of(ty_char, length + 1);
    token->str = buffer;
    return token;
}

static Token *read_char(char *start, char *quote)
{
    char *p = quote + 1;
    if (*p == '\0') occ_fatal("unclosed character literal");
    int c;
    if (*p == '\\')
        c = read_escape(&p, p + 1);
    else
        c = (unsigned char)*p++;
    char *end = string_end(p, '\'');
    Token *token = new_token(TK_NUM, start, end + 1);
    token->val = c & 0xff; /* char is unsigned on PPC64, as with gcc there */
    token->ty = ty_int;
    return token;
}

/* Turns a preprocessing number into an integer or floating constant. */
static int convert_integer(Token *token)
{
    char *p = token->loc;
    int base = 10;
    if ((p[0] == '0') && (p[1] == 'x' || p[1] == 'X') && is_hex(p[2])) {
        p += 2;
        base = 16;
    } else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B') && (p[2] == '0' || p[2] == '1')) {
        p += 2;
        base = 2;
    } else if (p[0] == '0') {
        base = 8;
    }
    uint64_t value = 0;
    char *q = p;
    for (;; q++) {
        int digit;
        if (is_digit(*q)) digit = *q - '0';
        else if (base == 16 && is_hex(*q)) digit = hex_value(*q);
        else break;
        if (digit >= base) return 0;
        value = value * (uint64_t)base + (uint64_t)digit;
    }
    int l = 0, u = 0;
    for (;; q++) {
        if (*q == 'l' || *q == 'L') l++;
        else if (*q == 'u' || *q == 'U') u = 1;
        else break;
    }
    if (q != token->loc + token->len) return 0;
    Type *ty;
    if (base == 10) {
        if (l) ty = u ? ty_ulong : ty_long;
        else if (u) ty = (value >> 32) ? ty_ulong : ty_uint;
        else ty = (value >> 31) ? ty_long : ty_int;
    } else {
        if (l) ty = (u || (value >> 63)) ? ty_ulong : ty_long;
        else if (u) ty = (value >> 32) ? ty_ulong : ty_uint;
        else if (value >> 63) ty = ty_ulong;
        else if (value >> 32) ty = ty_long;
        else if (value >> 31) ty = ty_uint;
        else ty = ty_int;
    }
    token->kind = TK_NUM;
    token->val = (int64_t)value;
    token->ty = ty;
    return 1;
}

static double parse_double(const char *p, char **end)
{
    /* Decimal and hexadecimal floating constants, exact enough for a
     * learning compiler (decimal digits are accumulated then scaled). */
    double value = 0;
    int exponent = 0;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        while (is_hex(*p)) value = value * 16 + hex_value(*p++);
        if (*p == '.') {
            p++;
            while (is_hex(*p)) {
                value = value * 16 + hex_value(*p++);
                exponent -= 4;
            }
        }
        if (*p == 'p' || *p == 'P') {
            p++;
            int sign = 1, e = 0;
            if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
            while (is_digit(*p)) e = e * 10 + (*p++ - '0');
            exponent += sign * e;
        }
        while (exponent > 0) { value *= 2; exponent--; }
        while (exponent < 0) { value /= 2; exponent++; }
        *end = (char *)p;
        return value;
    }
    while (is_digit(*p)) value = value * 10 + (*p++ - '0');
    if (*p == '.') {
        p++;
        while (is_digit(*p)) {
            value = value * 10 + (*p++ - '0');
            exponent--;
        }
    }
    if (*p == 'e' || *p == 'E') {
        p++;
        int sign = 1, e = 0;
        if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
        while (is_digit(*p)) e = e * 10 + (*p++ - '0');
        exponent += sign * e;
    }
    double scale = 1;
    int n = exponent < 0 ? -exponent : exponent;
    double factor = 10;
    while (n) {
        if (n & 1) scale *= factor;
        factor *= factor;
        n >>= 1;
    }
    value = exponent < 0 ? value / scale : value * scale;
    *end = (char *)p;
    return value;
}

static void convert_number(Token *token)
{
    if (convert_integer(token)) return;
    char *end;
    double value = parse_double(token->loc, &end);
    Type *ty = ty_double;
    if (*end == 'f' || *end == 'F') {
        ty = ty_float;
        end++;
    } else if (*end == 'l' || *end == 'L') {
        end++;
    }
    if (end != token->loc + token->len) error_at_token(token, "invalid number");
    token->kind = TK_NUM;
    token->fval = value;
    token->ty = ty;
}

void convert_pp_tokens(Token *token)
{
    for (Token *t = token; t->kind != TK_EOF; t = t->next) {
        if (t->kind == TK_PPNUM) convert_number(t);
    }
    convert_keywords(token);
}

void convert_keywords(Token *token)
{
    static const char *const keywords[] = {
        "return", "if", "else", "for", "while", "int", "sizeof", "char", "struct", "union",
        "short", "long", "void", "typedef", "_Bool", "enum", "static", "goto", "break",
        "continue", "switch", "case", "default", "extern", "_Alignof", "_Alignas", "do",
        "signed", "unsigned", "const", "volatile", "auto", "register", "restrict",
        "__restrict", "__restrict__", "_Noreturn", "float", "double", "typeof", "asm",
        "__asm__", "inline", "__inline", "__inline__", "_Thread_local", "__thread",
        "__attribute__", "__typeof__", "__extension__", "_Static_assert", "__const",
        "__const__", "__volatile__", "__signed__",
    };
    for (Token *t = token; t->kind != TK_EOF; t = t->next) {
        if (t->kind != TK_IDENT) continue;
        for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); ++i) {
            if (token_is(t, keywords[i])) {
                t->kind = TK_KEYWORD;
                break;
            }
        }
    }
}

File *new_file(const char *name, int number, char *contents)
{
    File *file = occ_alloc(sizeof(File));
    file->name = occ_strndup(name, strlen(name));
    file->number = number;
    file->contents = contents;
    return file;
}

/* Removes backslash-newline pairs, keeping line numbers right by adding
 * the removed newlines after the logical line. */
static void join_lines(char *p)
{
    char *out = p;
    int pending = 0;
    while (*p) {
        if (p[0] == '\\' && p[1] == '\n') {
            p += 2;
            pending++;
        } else if (p[0] == '\\' && p[1] == '\r' && p[2] == '\n') {
            p += 3;
            pending++;
        } else if (*p == '\r' && p[1] == '\n') {
            p++;
        } else if (*p == '\n') {
            *out++ = *p++;
            for (; pending > 0; pending--) *out++ = '\n';
        } else {
            *out++ = *p++;
        }
    }
    for (; pending > 0; pending--) *out++ = '\n';
    *out = '\0';
}

Token *tokenize_text(File *file)
{
    current_file = file;
    join_lines(file->contents);
    char *p = file->contents;
    Token head = {0};
    Token *cur = &head;
    at_line_start = 1;
    had_space = 0;
    while (*p) {
        if (p[0] == '/' && p[1] == '/') {
            p += 2;
            while (*p != '\n') p++;
            had_space = 1;
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            char *q = strstr(p + 2, "*/");
            if (q == NULL) {
                Token fake = {0};
                fake.loc = p;
                fake.file = file;
                error_at_token(&fake, "unclosed comment");
            }
            p = q + 2;
            had_space = 1;
            continue;
        }
        if (*p == '\n') {
            p++;
            at_line_start = 1;
            had_space = 0;
            continue;
        }
        if (*p == ' ' || *p == '\t' || *p == '\f' || *p == '\v' || *p == '\r') {
            p++;
            had_space = 1;
            continue;
        }
        if (is_digit(*p) || (*p == '.' && is_digit(p[1]))) {
            char *q = p++;
            for (;;) {
                if (p[0] && p[1] && strchr("eEpP", p[0]) && strchr("+-", p[1]))
                    p += 2;
                else if (is_ident_char(*p) || *p == '.')
                    p++;
                else
                    break;
            }
            cur = cur->next = new_token(TK_PPNUM, q, p);
            continue;
        }
        if (*p == '"') {
            cur = cur->next = read_string(p, p);
            p += cur->len;
            continue;
        }
        if (*p == '\'') {
            cur = cur->next = read_char(p, p);
            p += cur->len;
            continue;
        }
        if (p[0] == 'L' && p[1] == '\'') {
            cur = cur->next = read_char(p, p + 1);
            p += cur->len;
            continue;
        }
        if (is_ident_start(*p)) {
            char *q = p++;
            while (is_ident_char(*p)) p++;
            cur = cur->next = new_token(TK_IDENT, q, p);
            continue;
        }
        int length = punct_length(p);
        if (length) {
            cur = cur->next = new_token(TK_PUNCT, p, p + length);
            p += length;
            continue;
        }
        Token fake = {0};
        fake.loc = p;
        fake.len = 1;
        fake.file = file;
        error_at_token(&fake, "unexpected character");
    }
    cur = cur->next = new_token(TK_EOF, p, p);
    /* Line numbers. */
    int line = 1;
    char *q = file->contents;
    for (Token *t = head.next; t; t = t->next) {
        while (q < t->loc) {
            if (*q == '\n') line++;
            q++;
        }
        t->line = line;
    }
    return head.next;
}

Token *tokenize_file(const char *path)
{
    char *contents = read_whole_file(path, NULL);
    if (contents == NULL) return NULL;
    File *file = new_file(path, ++file_count, contents);
    return tokenize_text(file);
}
