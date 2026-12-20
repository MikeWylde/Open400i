/*
 * SQL subset (2026-12-06): statements over record files with fields, as
 * the console and script command `SQL statement`.
 *
 *   CREATE TABLE lib/t (col type [PRIMARY KEY], ... [, PRIMARY KEY (cols)])
 *     types CHAR(n) / VARCHAR(n) (stored fixed, 1-128), INT / INTEGER (9
 *     digits), SMALLINT (5), DECIMAL(p[,s]) / NUMERIC(p[,s]) (p 1-9, s 0-p decimal places),
 *     DATE, TIME, TIMESTAMP; the key must be the leading columns.
 *   DROP TABLE lib/t
 *   CREATE [UNIQUE] INDEX lib/ix ON lib/t (col [ASC|DESC], ...), DROP INDEX
 *     lib/ix (2026-12-07): an index is a logical file (CRTLF); SELECT,
 *     INSERT, UPDATE and DELETE may name one in place of its table.
 *   INSERT INTO lib/t [(cols)] VALUES (v, ...) [, (v, ...)]
 *   SELECT * | cols | COUNT(*) / SUM / MIN / MAX / AVG(col) FROM lib/t
 *     [WHERE cond] [ORDER BY col [ASC|DESC]] [FETCH FIRST n ROWS ONLY]
 *   UPDATE lib/t SET col = value | col [+|-|* number] [, ...] [WHERE cond]
 *   DELETE FROM lib/t [WHERE cond]
 *   BEGIN, COMMIT, ROLLBACK
 *
 * A condition is comparisons (col = <> != < > <= >= value, col LIKE
 * 'pattern' with % and _) joined by AND and OR (AND binds tighter; no
 * parentheses). Text values are in single quotes ('' for a quote).
 *
 * Each statement changes its table in one atomic object write, or not at
 * all. BEGIN starts a transaction: the changes of later statements are
 * kept in memory until COMMIT writes them (one write) or ROLLBACK drops
 * them; signing off or the end of the job rolls back. A transaction
 * covers one table, belongs to the console or job that started it, and
 * COMMIT refuses (and rolls back) if the stored table changed in the
 * meantime. A crash loses an uncommitted transaction.
 *
 * Programs run statements with the SQL system call (31, 2026-12-07):
 * sql_program_execute runs one in program mode, where nothing is written
 * to the console; a SELECT hands its rows back as text and a failure its
 * message (embedded SQL, languages/sql).
 *
 * Unlike IBM i Db2 there is no catalog, no NULL, no joins, GROUP BY,
 * subqueries, views, indexes beyond the primary key, decimal places,
 * isolation levels, journals or commitment control over several tables;
 * names are the system's lib/name and statements are one line.
 */
#include "open400i.h"
#include "open400i_abi.h"

#define MSG_NOTFOUND 2U
#define MSG_AUTH 13U
#define MSG_LOCKED 16U
#define MSG_EXISTS 17U
#define MSG_INPUT 22U
#define MSG_FULL 28U
#define MSG_NODATA 61U
#define MSG_DAMAGED 74U
#define MSG_TOOLONG 90U

#define MAX_TOKENS 96U
#define MAX_ITEMS 8U
#define MAX_CONDITIONS 8U
#define MAX_ROWS 65536U /* a 128 KiB table of 1-byte rows has fewer */

enum { TK_END, TK_WORD, TK_NUMBER, TK_STRING, TK_SYMBOL };

struct token {
    int kind;
    const char *text;
    uint32_t length;
    int has_point; /* a number with a decimal point */
};

static struct token tokens[MAX_TOKENS];
static uint32_t token_count;
static uint32_t at;

/* ---- output --------------------------------------------------------- */

/* Program mode (sql_program_execute): no console output; the rows of a
 * SELECT go to program_out, a failure's message to program_message. */
static int program_mode;
static uint8_t *program_out;
static uint32_t program_capacity, program_used, program_row_count, program_items;
static int program_overflow, program_selected;
static uint32_t program_fail_id, program_last_number;
static char program_message[128];

static void write_text(const char *text)
{
    uint32_t n = 0;
    while (text[n] != '\0') ++n;
    if (!program_mode) console_write_bytes(text, n);
}

static void write_u32(uint32_t value)
{
    char digits[10];
    uint32_t n = 0;
    if (program_mode) {
        program_last_number = value; /* the count in "N rows updated." */
        return;
    }
    do {
        digits[n++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0);
    while (n != 0) console_write_bytes(&digits[--n], 1);
}

static int fail(uint32_t id, const char *text)
{
    if (program_mode) {
        uint32_t n = 0;
        while (text[n] != '\0' && n < sizeof(program_message) - 1U) {
            program_message[n] = text[n];
            ++n;
        }
        program_message[n] = '\0';
        program_fail_id = id;
        return 0;
    }
    open400i_sql_failure(id, text);
    return 0;
}

/* One value of a row in program mode: a length byte, then the text. */
static void program_value(const char *text, uint32_t length)
{
    if (length > 255U) length = 255U;
    if (program_used + 1U + length > program_capacity) {
        program_overflow = 1;
        return;
    }
    program_out[program_used++] = (uint8_t)length;
    for (uint32_t i = 0; i < length; ++i) program_out[program_used++] = (uint8_t)text[i];
}

/* "Column X ..." style messages: lead, the token's text, tail. */
static int fail_name(uint32_t id, const char *lead, const char *name, uint32_t length,
                     const char *tail)
{
    static char message[128];
    uint32_t n = 0;
    for (uint32_t i = 0; lead[i] != '\0' && n < 60U; ++i) message[n++] = lead[i];
    while (length > 0 && name[length - 1U] == ' ') --length;
    for (uint32_t i = 0; i < length && n < 90U; ++i) message[n++] = name[i];
    for (uint32_t i = 0; tail[i] != '\0' && n < 126U; ++i) message[n++] = tail[i];
    message[n] = '\0';
    return fail(id, message);
}

/* ---- tokens --------------------------------------------------------- */

static int is_letter(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int tokenize(const char *text)
{
    token_count = 0;
    at = 0;
    uint32_t i = 0;
    for (;;) {
        while (text[i] == ' ') ++i;
        if (text[i] == '\0' || (text[i] == ';' && text[i + 1U] == '\0')) break;
        if (token_count + 1U >= MAX_TOKENS) return fail(MSG_INPUT, "SQL statement too long.\n");
        struct token *t = &tokens[token_count++];
        t->text = text + i;
        t->has_point = 0;
        if (is_letter(text[i])) {
            t->kind = TK_WORD;
            while (is_letter(text[i]) || is_digit(text[i]) || text[i] == '/') ++i;
        } else if (is_digit(text[i])) {
            t->kind = TK_NUMBER;
            while (is_digit(text[i])) ++i;
            if (text[i] == '.' && is_digit(text[i + 1U])) {
                /* Decimal places (2026-12-10): digits, a point, digits. */
                t->has_point = 1;
                ++i;
                while (is_digit(text[i])) ++i;
            }
            if (text[i] == '.' || is_letter(text[i]))
                return fail(MSG_INPUT, "A number is digits, with a decimal point and more digits if it has places.\n");
        } else if (text[i] == '\'') {
            t->kind = TK_STRING;
            ++i;
            t->text = text + i;
            for (;;) {
                if (text[i] == '\0') return fail(MSG_INPUT, "SQL text value has no closing quote.\n");
                if (text[i] == '\'' && text[i + 1U] == '\'') {
                    i += 2U;
                    continue;
                }
                if (text[i] == '\'') break;
                ++i;
            }
            t->length = (uint32_t)(text + i - t->text);
            ++i;
            continue;
        } else {
            t->kind = TK_SYMBOL;
            char c = text[i], d = text[i + 1U];
            if ((c == '<' && (d == '=' || d == '>')) || (c == '>' && d == '=') ||
                (c == '!' && d == '=')) {
                i += 2U;
            } else if (c == '(' || c == ')' || c == ',' || c == '*' || c == '=' ||
                       c == '<' || c == '>' || c == '+' || c == '-') {
                ++i;
            } else {
                return fail(MSG_INPUT, "SQL statement has a character it does not use.\n");
            }
        }
        t->length = (uint32_t)(text + i - t->text);
    }
    tokens[token_count].kind = TK_END;
    tokens[token_count].text = text + i;
    tokens[token_count].length = 0;
    return 1;
}

static int word_is(const struct token *t, const char *word)
{
    if (t->kind != TK_WORD) return 0;
    uint32_t n = 0;
    for (; n < t->length; ++n) {
        char c = t->text[n];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (word[n] == '\0' || c != word[n]) return 0;
    }
    return word[n] == '\0';
}

static int accept_word(const char *word)
{
    if (!word_is(&tokens[at], word)) return 0;
    ++at;
    return 1;
}

static int symbol_is(const struct token *t, const char *symbol)
{
    if (t->kind != TK_SYMBOL) return 0;
    uint32_t n = 0;
    for (; n < t->length; ++n)
        if (symbol[n] != t->text[n]) return 0;
    return symbol[n] == '\0';
}

static int accept_symbol(const char *symbol)
{
    if (!symbol_is(&tokens[at], symbol)) return 0;
    ++at;
    return 1;
}

static int syntax(const char *usage)
{
    return fail(MSG_INPUT, usage);
}

/* ---- the table ------------------------------------------------------ */

static char table_name[OPEN400I_OBJECT_NAME_BYTES];
static uint32_t table_length;

struct column {
    char type;
    uint32_t length;
    uint32_t places; /* decimal places of an S column */
    uint32_t offset;
    const char *name; /* 10 bytes, blank-padded */
};

static struct column columns[OPEN400I_RECORD_MAX_FIELDS];
static uint32_t column_count;

/* Transaction state. */
static int txn_open;
static uint32_t txn_session;
static char txn_table[OPEN400I_OBJECT_NAME_BYTES];
static uint32_t txn_table_length;
static uint32_t txn_changes;
static uint32_t txn_base_hash;
static uint32_t txn_rcdlen, txn_slots, txn_keylen, txn_header;
static uint8_t txn_data[OPEN400I_OBJECT_LARGE_MAX_BYTES];

static uint32_t body_bytes(void)
{
    return record_file.header + record_file.slots * (1U + record_file.rcdlen);
}

static uint32_t fnv1a(const uint8_t *data, uint32_t length)
{
    uint32_t hash = 2166136261U;
    for (uint32_t i = 0; i < length; ++i) {
        hash ^= data[i];
        hash *= 16777619U;
    }
    return hash;
}

static int same_name(const char *a, uint32_t a_length, const char *b, uint32_t b_length)
{
    if (a_length != b_length) return 0;
    for (uint32_t i = 0; i < a_length; ++i) {
        char x = a[i], y = b[i];
        if (x >= 'a' && x <= 'z') x = (char)(x - 'a' + 'A');
        if (y >= 'a' && y <= 'z') y = (char)(y - 'a' + 'A');
        if (x != y) return 0;
    }
    return 1;
}

static void stage_save(void)
{
    uint32_t body = body_bytes();
    const uint8_t *bytes = record_file_bytes();
    for (uint32_t i = 0; i < body; ++i) txn_data[i] = bytes[i];
    txn_rcdlen = record_file.rcdlen;
    txn_slots = record_file.slots;
    txn_keylen = record_file.keylen;
    txn_header = record_file.header;
}

static void stage_restore(void)
{
    record_file.rcdlen = txn_rcdlen;
    record_file.slots = txn_slots;
    record_file.keylen = txn_keylen;
    record_file.header = txn_header;
    uint32_t body = body_bytes();
    uint8_t *bytes = record_file_bytes();
    for (uint32_t i = 0; i < body; ++i) bytes[i] = txn_data[i];
    record_file_reparse();
}

static int load_columns(void)
{
    column_count = record_file_field_count();
    if (column_count == 0)
        return fail(MSG_DAMAGED, "SQL needs a file with fields (CRTPF ... FIELDS(...)).\n");
    for (uint32_t i = 0; i < column_count; ++i)
    {
        record_file_field(i, &columns[i].name, &columns[i].type, &columns[i].length,
                          &columns[i].offset);
        columns[i].places = columns[i].type == 'S' ? record_file_field_places(i) : 0U;
    }
    return 1;
}

static int load_from_store(uint32_t user_id)
{
    int result = record_file_load_as(user_id, table_name, table_length);
    if (result == -2) return fail(MSG_NOTFOUND, "Table not found.\n");
    if (result == -74) return fail(MSG_DAMAGED, "Not a table (record file), or damaged.\n");
    if (result != 0) return fail(MSG_AUTH, "Table not readable (no authority or storage error).\n");
    return 1;
}

/* Reads the table name at the cursor and loads it (staged copy inside a
 * transaction). */
static int open_table(uint32_t user_id, uint32_t session)
{
    const struct token *t = &tokens[at];
    uint32_t slash = 0;
    if (t->kind == TK_WORD)
        while (slash < t->length && t->text[slash] != '/') ++slash;
    if (t->kind != TK_WORD || slash == 0 || slash + 1U >= t->length ||
        t->length >= OPEN400I_OBJECT_NAME_BYTES)
        return fail(MSG_INPUT, "A table is named library/name.\n");
    for (uint32_t i = 0; i < t->length; ++i) {
        char c = t->text[i];
        table_name[i] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
    }
    table_length = t->length;
    ++at;
    if (txn_open && txn_session == session && txn_table_length != 0) {
        if (!same_name(table_name, table_length, txn_table, txn_table_length))
            return fail(MSG_INPUT, "A transaction covers one table; COMMIT or ROLLBACK first.\n");
        stage_restore();
        return load_columns();
    }
    if (!load_from_store(user_id) || !load_columns()) return 0;
    if (txn_open && txn_session == session) {
        for (uint32_t i = 0; i < table_length; ++i) txn_table[i] = table_name[i];
        txn_table_length = table_length;
        txn_base_hash = fnv1a(record_file_bytes(), body_bytes());
        stage_save();
    }
    return 1;
}

/* Writes the changed table: to the store, or to the transaction. */
static int store_table(uint32_t user_id, uint32_t session, uint32_t changes)
{
    if (txn_open && txn_session == session) {
        stage_save();
        txn_changes += changes;
        return 1;
    }
    if (record_file_save_as(user_id, table_name, table_length) != 0)
        return fail(MSG_AUTH, "Table update failed (no authority or storage error).\n");
    return 1;
}

static int find_column(const struct token *t)
{
    if (t->kind != TK_WORD) return -1;
    return record_file_find_field(t->text, t->length);
}

static int column_at_cursor(void)
{
    int index = find_column(&tokens[at]);
    if (index < 0) {
        if (tokens[at].kind == TK_WORD)
            return fail_name(MSG_NOTFOUND, "No column ", tokens[at].text, tokens[at].length,
                             " in that table.\n") - 1;
        return syntax("A column name was expected.\n") - 1;
    }
    ++at;
    return index;
}

/* ---- values --------------------------------------------------------- */

struct literal {
    int is_text;
    int64_t number;     /* all its digits: 12.50 is 1250 ... */
    uint32_t scale;     /* ... with 2 decimal places */
    const char *text;   /* raw, with '' for quotes */
    uint32_t length;
};

static int parse_literal(struct literal *out)
{
    int negative = accept_symbol("-");
    const struct token *t = &tokens[at];
    if (t->kind == TK_STRING && !negative) {
        out->is_text = 1;
        out->scale = 0;
        out->text = t->text;
        out->length = t->length;
        ++at;
        return 1;
    }
    if (t->kind != TK_NUMBER || t->length > (t->has_point ? 16U : 15U))
        return syntax("A value (a number or 'text') was expected.\n");
    int64_t value = 0;
    uint32_t scale = 0;
    for (uint32_t i = 0; i < t->length; ++i) {
        if (t->text[i] == '.') {
            scale = t->length - i - 1U;
            continue;
        }
        value = value * 10 + (t->text[i] - '0');
    }
    if (scale > 9U) return fail(MSG_INPUT, "A number has at most 9 decimal places.\n");
    out->is_text = 0;
    out->scale = scale;
    out->number = negative ? -value : value;
    out->text = t->text;
    out->length = t->length;
    ++at;
    return 1;
}

/* Unescaped text of a literal into out (at most capacity bytes); length or -1. */
static int literal_text(const struct literal *value, char *out, uint32_t capacity)
{
    uint32_t n = 0;
    if (!value->is_text && value->number < 0) {
        if (capacity == 0) return -1;
        out[n++] = '-';
    }
    for (uint32_t i = 0; i < value->length; ++i) {
        if (value->is_text && value->text[i] == '\'') ++i;
        if (n >= capacity) return -1;
        out[n++] = value->text[i];
    }
    return (int)n;
}

static int64_t column_number(const uint8_t *record, const struct column *c)
{
    const uint8_t *p = record + c->offset;
    int negative = 0;
    int64_t value = 0;
    for (uint32_t i = 0; i < c->length; ++i) {
        if (i == 0 && p[i] == '-') {
            negative = 1;
            continue;
        }
        value = value * 10 + (p[i] - '0');
    }
    return negative ? -value : value;
}

/* value with `from` decimal places as `to` places: extra places are cut
 * (toward zero). 0 when it does not fit in 64 bits. */
static int rescale(int64_t value, uint32_t from, uint32_t to, int64_t *out)
{
    while (from > to) {
        value /= 10;
        --from;
    }
    while (from < to) {
        if (value > INT64_MAX / 10 || value < -(INT64_MAX / 10)) return 0;
        value *= 10;
        ++from;
    }
    *out = value;
    return 1;
}

/* Compares a (pa places) with b (pb places) by value: -1, 0 or 1. */
static int compare_scaled(int64_t a, uint32_t pa, int64_t b, uint32_t pb)
{
    uint32_t common = pa > pb ? pa : pb;
    int64_t x = 0, y = 0;
    /* A value that no longer fits is the larger one in size. */
    if (!rescale(a, pa, common, &x)) return a < 0 ? -1 : 1;
    if (!rescale(b, pb, common, &y)) return b < 0 ? 1 : -1;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static int set_number(uint8_t *record, const struct column *c, int64_t value)
{
    uint64_t magnitude = value < 0 ? (uint64_t)(-value) : (uint64_t)value;
    uint32_t room = value < 0 ? c->length - 1U : c->length;
    uint8_t *p = record + c->offset;
    for (uint32_t i = c->length; i > c->length - room; --i) {
        p[i - 1U] = (uint8_t)('0' + magnitude % 10U);
        magnitude /= 10U;
    }
    if (magnitude != 0 || (value < 0 && c->length < 2U)) return 0;
    if (value < 0) p[0] = '-';
    return 1;
}

/* Stores a literal in a column of record (the bytes after the status byte). */
static int set_value(uint8_t *record, const struct column *c, const struct literal *value)
{
    if (c->type == 'S') {
        if (value->is_text)
            return fail_name(MSG_INPUT, "Column ", c->name, 10, " takes a number.\n");
        int64_t scaled = 0;
        if (value->scale > c->places)
            return fail_name(MSG_INPUT, "Value has more decimal places than column ", c->name, 10, ".\n");
        if (!rescale(value->number, value->scale, c->places, &scaled) ||
            !set_number(record, c, scaled))
            return fail_name(MSG_TOOLONG, "Value has more digits than column ", c->name, 10, ".\n");
        return 1;
    }
    char text[OPEN400I_RECORD_MAX_LENGTH];
    int length = literal_text(value, text, c->length);
    if (length < 0)
        return fail_name(MSG_TOOLONG, "Value too long for column ", c->name, 10, ".\n");
    uint8_t *p = record + c->offset;
    for (uint32_t i = 0; i < c->length; ++i) p[i] = i < (uint32_t)length ? (uint8_t)text[i] : ' ';
    int ok = 1;
    if (c->type == 'L') ok = length == 10 && open400i_date_parse((const char *)p, 0);
    if (c->type == 'T') ok = length == 8 && open400i_time_parse((const char *)p, 0);
    if (c->type == 'Z') ok = length == 19 && open400i_timestamp_parse((const char *)p, 0);
    if (!ok && c->type == 'L')
        return fail_name(MSG_INPUT, "Column ", c->name, 10, " needs a date 'YYYY-MM-DD'.\n");
    if (!ok && c->type == 'T')
        return fail_name(MSG_INPUT, "Column ", c->name, 10, " needs a time 'HH:MM:SS'.\n");
    if (!ok)
        return fail_name(MSG_INPUT, "Column ", c->name, 10,
                         " needs a timestamp 'YYYY-MM-DD-HH.MM.SS'.\n");
    return 1;
}

static uint32_t name_length(const char *name)
{
    uint32_t n = 10;
    while (n > 0 && name[n - 1U] == ' ') --n;
    return n;
}

/* ---- conditions ----------------------------------------------------- */

enum { OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE, OP_LIKE };

struct condition {
    uint32_t column;
    int op;
    struct literal value;
    int or_before; /* joined to the previous one by OR */
};

static struct condition conditions[MAX_CONDITIONS];
static uint32_t condition_count;

static int parse_where(void)
{
    condition_count = 0;
    if (!accept_word("WHERE")) return 1;
    for (;;) {
        if (condition_count == MAX_CONDITIONS)
            return syntax("At most 8 comparisons in WHERE.\n");
        struct condition *c = &conditions[condition_count];
        c->or_before = 0;
        if (condition_count != 0) {
            if (accept_word("OR")) c->or_before = 1;
            else if (!accept_word("AND")) break;
        }
        int column = column_at_cursor();
        if (column < 0) return 0;
        c->column = (uint32_t)column;
        if (accept_symbol("=")) c->op = OP_EQ;
        else if (accept_symbol("<>") || accept_symbol("!=")) c->op = OP_NE;
        else if (accept_symbol("<=")) c->op = OP_LE;
        else if (accept_symbol(">=")) c->op = OP_GE;
        else if (accept_symbol("<")) c->op = OP_LT;
        else if (accept_symbol(">")) c->op = OP_GT;
        else if (accept_word("LIKE")) c->op = OP_LIKE;
        else return syntax("A comparison (= <> < > <= >= LIKE) was expected.\n");
        if (!parse_literal(&c->value)) return 0;
        const struct column *col = &columns[column];
        if (col->type == 'S' && (c->value.is_text || c->op == OP_LIKE))
            return fail_name(MSG_INPUT, "Column ", col->name, 10, " compares with numbers.\n");
        if (col->type != 'S' && !c->value.is_text)
            return fail_name(MSG_INPUT, "Column ", col->name, 10, " compares with 'text'.\n");
        ++condition_count;
    }
    return 1;
}

/* % matches any run, _ one character; trailing blanks of the field ignored. */
static int like(const uint8_t *text, uint32_t length, const struct literal *value)
{
    char pattern[OPEN400I_RECORD_MAX_LENGTH + 1U];
    int unescaped = literal_text(value, pattern, sizeof(pattern));
    if (unescaped < 0) return 0;
    uint32_t pattern_length = (uint32_t)unescaped;
    while (length > 0 && text[length - 1U] == ' ') --length;
    uint32_t t = 0, p = 0, star_p = 0xFFFFFFFFU, star_t = 0;
    while (t < length) {
        if (p < pattern_length && pattern[p] == '%') {
            star_p = ++p;
            star_t = t;
            continue;
        }
        if (p < pattern_length && (pattern[p] == '_' || (uint8_t)pattern[p] == text[t])) {
            ++p;
            ++t;
            continue;
        }
        if (star_p == 0xFFFFFFFFU) return 0;
        p = star_p;
        t = ++star_t;
    }
    while (p < pattern_length && pattern[p] == '%') ++p;
    return p == pattern_length;
}

static int compare_column(const uint8_t *record, const struct column *c,
                          const struct literal *value)
{
    if (c->type == 'S') {
        return compare_scaled(column_number(record, c), c->places, value->number, value->scale);
    }
    char text[OPEN400I_RECORD_MAX_LENGTH + 1U];
    int length = literal_text(value, text, sizeof(text));
    if (length < 0) length = (int)sizeof(text);
    for (uint32_t i = 0; i < c->length || i < (uint32_t)length; ++i) {
        uint8_t a = i < c->length ? record[c->offset + i] : ' ';
        uint8_t b = i < (uint32_t)length ? (uint8_t)text[i] : ' ';
        if (a != b) return a < b ? -1 : 1;
    }
    return 0;
}

static int matches(const uint8_t *record)
{
    if (condition_count == 0) return 1;
    int any = 0, all = 1;
    for (uint32_t i = 0; i < condition_count; ++i) {
        const struct condition *c = &conditions[i];
        if (c->or_before) {
            any = any || all;
            all = 1;
        }
        const struct column *col = &columns[c->column];
        int result;
        if (c->op == OP_LIKE) {
            result = like(record + col->offset, col->length, &c->value);
        } else {
            int cmp = compare_column(record, col, &c->value);
            result = c->op == OP_EQ ? cmp == 0 : c->op == OP_NE ? cmp != 0
                   : c->op == OP_LT ? cmp < 0 : c->op == OP_GT ? cmp > 0
                   : c->op == OP_LE ? cmp <= 0 : cmp >= 0;
        }
        all = all && result;
    }
    return any || all;
}

/* Refuses (0) when a row the statement would change is locked by another
 * job (record locks, 2026-12-10); SQL does not wait for it. */
static int rows_unlocked(void)
{
    uint32_t job = open400i_job_now();
    for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn) {
        const uint8_t *slot = record_file_slot(rrn);
        if (slot[0] != 1U || !matches(slot + 1U)) continue;
        uint32_t holder = record_lock_holder(table_name, table_length, rrn);
        if (holder != 0 && holder != job)
            return fail(MSG_LOCKED, "A row is locked by another job (RTVRCD ... LOCK(*YES)).\n");
    }
    return 1;
}

static int statement_end(const char *usage)
{
    if (tokens[at].kind != TK_END) return syntax(usage);
    return 1;
}

/* ---- statements ----------------------------------------------------- */

static const char create_usage[] =
    "Usage: SQL CREATE TABLE lib/name (col type [PRIMARY KEY], ...) with types CHAR(n),\n"
    "  INT, SMALLINT, DECIMAL(p[,s]), DATE, TIME, TIMESTAMP; PRIMARY KEY (cols) last.\n";

static int create_table(uint32_t user_id)
{
    const struct token *name = &tokens[at];
    if (name->kind != TK_WORD || name->length >= OPEN400I_OBJECT_NAME_BYTES)
        return syntax(create_usage);
    ++at;
    /* At most 31 + 8 + 8 x 16 + 1 + 8 + 8 x 11 + 1 + 1 = 266 bytes (2026-12-11:
     * it was 256, too short for eight long columns that are all the key;
     * found by tests/sql_fuzz.c). */
    static char arguments[320];
    uint32_t n = 0;
    for (uint32_t i = 0; i < name->length; ++i) arguments[n++] = name->text[i];
    static const char fields[] = " FIELDS(";
    for (uint32_t i = 0; fields[i] != '\0'; ++i) arguments[n++] = fields[i];
    const struct token *names[OPEN400I_RECORD_MAX_FIELDS];
    uint32_t count = 0, key_columns = 0;
    int key_seen = 0;
    if (!accept_symbol("(")) return syntax(create_usage);
    for (;;) {
        if (accept_word("PRIMARY")) {
            if (key_seen || !accept_word("KEY") || !accept_symbol("("))
                return syntax(create_usage);
            key_seen = 1;
            for (;;) {
                const struct token *k = &tokens[at];
                if (k->kind != TK_WORD || key_columns >= count ||
                    !same_name(k->text, k->length, names[key_columns]->text,
                               names[key_columns]->length))
                    return fail(MSG_INPUT, "PRIMARY KEY must list the leading columns, in order.\n");
                ++key_columns;
                ++at;
                if (accept_symbol(")")) break;
                if (!accept_symbol(",")) return syntax(create_usage);
            }
            if (!accept_symbol(")")) return syntax(create_usage);
            break;
        }
        const struct token *column = &tokens[at];
        if (column->kind != TK_WORD || column->length > 10U || count == OPEN400I_RECORD_MAX_FIELDS)
            return syntax(create_usage);
        ++at;
        names[count] = column;
        char type = 0;
        uint32_t length = 0, places = 0;
        if (accept_word("CHAR") || accept_word("CHARACTER") || accept_word("VARCHAR")) {
            type = 'A';
            length = 1;
            if (accept_symbol("(")) {
                if (tokens[at].kind != TK_NUMBER || tokens[at].has_point || tokens[at].length > 3U) return syntax(create_usage);
                length = 0;
                for (uint32_t i = 0; i < tokens[at].length; ++i)
                    length = length * 10U + (uint32_t)(tokens[at].text[i] - '0');
                ++at;
                if (!accept_symbol(")")) return syntax(create_usage);
            }
        } else if (accept_word("INT") || accept_word("INTEGER")) {
            type = 'S';
            length = 9;
        } else if (accept_word("SMALLINT")) {
            type = 'S';
            length = 5;
        } else if (accept_word("DECIMAL") || accept_word("DEC") || accept_word("NUMERIC")) {
            type = 'S';
            length = 5;
            if (accept_symbol("(")) {
                if (tokens[at].kind != TK_NUMBER || tokens[at].has_point || tokens[at].length > 2U) return syntax(create_usage);
                length = 0;
                for (uint32_t i = 0; i < tokens[at].length; ++i)
                    length = length * 10U + (uint32_t)(tokens[at].text[i] - '0');
                ++at;
                if (accept_symbol(",")) {
                    /* Decimal places (2026-12-10): 0-9, at most the precision. */
                    if (tokens[at].kind != TK_NUMBER || tokens[at].has_point || tokens[at].length != 1U)
                        return syntax(create_usage);
                    places = (uint32_t)(tokens[at].text[0] - '0');
                    ++at;
                }
                if (!accept_symbol(")")) return syntax(create_usage);
            }
            if (length < 1U || length > 9U)
                return fail(MSG_INPUT, "DECIMAL precision is 1-9 here.\n");
            if (places > length)
                return fail(MSG_INPUT, "DECIMAL scale is at most its precision.\n");
        } else if (accept_word("DATE")) {
            type = 'L';
        } else if (accept_word("TIMESTAMP")) {
            type = 'Z';
        } else if (accept_word("TIME")) {
            type = 'T';
        } else {
            return syntax(create_usage);
        }
        if (accept_word("NOT")) {
            /* Every column is NOT NULL here: there is no NULL. */
            if (!accept_word("NULL")) return syntax(create_usage);
        }
        if (accept_word("PRIMARY")) {
            if (!accept_word("KEY") || key_seen || count != 0) {
                return fail(MSG_INPUT, "A column PRIMARY KEY works on the first column only.\n");
            }
            key_seen = 1;
            key_columns = 1;
        }
        if (count != 0) arguments[n++] = ' ';
        for (uint32_t i = 0; i < column->length; ++i) arguments[n++] = column->text[i];
        arguments[n++] = ':';
        arguments[n++] = type;
        if (type == 'A' || type == 'S') {
            if (length >= 100U) arguments[n++] = (char)('0' + length / 100U);
            if (length >= 10U) arguments[n++] = (char)('0' + length / 10U % 10U);
            arguments[n++] = (char)('0' + length % 10U);
        }
        if (places != 0) {
            arguments[n++] = '.';
            arguments[n++] = (char)('0' + places);
        }
        ++count;
        if (accept_symbol(")")) break;
        if (!accept_symbol(",")) return syntax(create_usage);
    }
    if (!statement_end(create_usage)) return 0;
    arguments[n++] = ')';
    if (key_columns != 0) {
        static const char key[] = " KEYFLD(";
        for (uint32_t i = 0; key[i] != '\0'; ++i) arguments[n++] = key[i];
        for (uint32_t k = 0; k < key_columns; ++k) {
            if (k != 0) arguments[n++] = ' ';
            for (uint32_t i = 0; i < names[k]->length; ++i) arguments[n++] = names[k]->text[i];
        }
        arguments[n++] = ')';
    }
    arguments[n] = '\0';
    return open400i_sql_create_file(user_id, arguments);
}

static const char index_usage[] =
    "Usage: SQL CREATE [UNIQUE] INDEX lib/name ON lib/table (col [ASC|DESC], ...)\n";

/* CREATE [UNIQUE] INDEX: a logical file over the table, made by CRTLF. */
static int create_index(uint32_t user_id, int unique)
{
    const struct token *name = &tokens[at];
    if (name->kind != TK_WORD || name->length >= OPEN400I_OBJECT_NAME_BYTES)
        return syntax(index_usage);
    ++at;
    if (!accept_word("ON")) return syntax(index_usage);
    const struct token *table = &tokens[at];
    if (table->kind != TK_WORD || table->length >= OPEN400I_OBJECT_NAME_BYTES)
        return syntax(index_usage);
    ++at;
    static char arguments[256];
    uint32_t n = 0;
    static const char pfile[] = " PFILE(", keyfld[] = ") KEYFLD(", descend[] = " *DESCEND";
    for (uint32_t i = 0; i < name->length; ++i) arguments[n++] = name->text[i];
    for (uint32_t i = 0; pfile[i] != '\0'; ++i) arguments[n++] = pfile[i];
    for (uint32_t i = 0; i < table->length; ++i) arguments[n++] = table->text[i];
    for (uint32_t i = 0; keyfld[i] != '\0'; ++i) arguments[n++] = keyfld[i];
    if (!accept_symbol("(")) return syntax(index_usage);
    for (uint32_t count = 0;; ++count) {
        const struct token *column = &tokens[at];
        if (column->kind != TK_WORD || column->length > 10U || count == 8U)
            return syntax(index_usage);
        ++at;
        if (count != 0) arguments[n++] = ' ';
        for (uint32_t i = 0; i < column->length; ++i) arguments[n++] = column->text[i];
        if (accept_word("DESC")) {
            for (uint32_t i = 0; descend[i] != '\0'; ++i) arguments[n++] = descend[i];
        } else {
            (void)accept_word("ASC");
        }
        if (accept_symbol(")")) break;
        if (!accept_symbol(",")) return syntax(index_usage);
    }
    if (!statement_end(index_usage)) return 0;
    static const char tail[] = ") UNIQUE(*YES)";
    for (uint32_t i = 0; i < (unique ? 14U : 1U); ++i) arguments[n++] = tail[i];
    arguments[n] = '\0';
    return open400i_sql_create_index(user_id, arguments);
}

static int drop_table(uint32_t user_id, uint32_t session, int index)
{
    if (txn_open && txn_session == session)
        return fail(MSG_INPUT, index ? "DROP INDEX is not allowed in a transaction.\n"
                                     : "DROP TABLE is not allowed in a transaction.\n");
    uint32_t start = at;
    if (!open_table(user_id, session) ||
        !statement_end(index ? "Usage: SQL DROP INDEX lib/name\n" : "Usage: SQL DROP TABLE lib/name\n"))
        return 0;
    if (record_file_is_logical() != index)
        return fail(MSG_INPUT, index ? "That is a table; use DROP TABLE.\n"
                                     : "That is an index; use DROP INDEX.\n");
    static char name[OPEN400I_OBJECT_NAME_BYTES];
    for (uint32_t i = 0; i < tokens[start].length; ++i) name[i] = tokens[start].text[i];
    name[tokens[start].length] = '\0';
    return open400i_sql_delete_object(user_id, name);
}

static const char insert_usage[] =
    "Usage: SQL INSERT INTO lib/name [(cols)] VALUES (v, ...) [, (v, ...)]\n";

static int insert(uint32_t user_id, uint32_t session)
{
    if (!accept_word("INTO")) return syntax(insert_usage);
    if (!open_table(user_id, session)) return 0;
    uint32_t list[OPEN400I_RECORD_MAX_FIELDS];
    uint32_t listed = 0;
    if (accept_symbol("(")) {
        for (;;) {
            if (listed == column_count) return syntax(insert_usage);
            int column = column_at_cursor();
            if (column < 0) return 0;
            for (uint32_t i = 0; i < listed; ++i)
                if (list[i] == (uint32_t)column) return fail(MSG_INPUT, "A column is listed twice.\n");
            list[listed++] = (uint32_t)column;
            if (accept_symbol(")")) break;
            if (!accept_symbol(",")) return syntax(insert_usage);
        }
    } else {
        for (uint32_t i = 0; i < column_count; ++i) list[i] = i;
        listed = column_count;
    }
    if (!accept_word("VALUES")) return syntax(insert_usage);
    uint32_t added = 0;
    uint32_t capacity = record_file_capacity(record_file.rcdlen);
    for (;;) {
        if (!accept_symbol("(")) return syntax(insert_usage);
        if (record_file.slots >= capacity) return fail(MSG_FULL, "Table is full.\n");
        uint32_t rrn = record_file.slots + 1U;
        uint8_t *slot = record_file_slot(rrn);
        uint8_t *record = slot + 1U;
        /* Columns not listed: blanks, or zero for numbers. */
        for (uint32_t i = 0; i < column_count; ++i) {
            const struct column *c = &columns[i];
            for (uint32_t n = 0; n < c->length; ++n)
                record[c->offset + n] = c->type == 'S' ? '0' : ' ';
        }
        for (uint32_t v = 0; v < listed; ++v) {
            if (v != 0 && !accept_symbol(",")) return syntax(insert_usage);
            struct literal value;
            if (!parse_literal(&value) || !set_value(record, &columns[list[v]], &value)) return 0;
        }
        if (!accept_symbol(")"))
            return fail(MSG_INPUT, "VALUES needs one value for each column.\n");
        uint32_t bad = record_file_check_fields(slot);
        if (bad != 0)
            return fail_name(MSG_INPUT, "Column ", columns[bad - 1U].name, 10,
                             " needs a value (dates, times and timestamps have no default).\n");
        slot[0] = 1;
        record_file.slots = rrn;
        if (record_file.keylen != 0 && record_file_find_key(slot, rrn) != 0)
            return fail(MSG_EXISTS, "Duplicate key: a row with that primary key exists.\n");
        ++added;
        if (!accept_symbol(",")) break;
    }
    if (!statement_end(insert_usage) || !store_table(user_id, session, added)) return 0;
    write_u32(added);
    write_text(added == 1U ? " row inserted.\n" : " rows inserted.\n");
    return 1;
}

static int update(uint32_t user_id, uint32_t session)
{
    static const char usage[] =
        "Usage: SQL UPDATE lib/name SET col = value | col [+|-|* number] [, ...] [WHERE ...]\n";
    if (!open_table(user_id, session)) return 0;
    if (!accept_word("SET")) return syntax(usage);
    struct assignment {
        uint32_t column;
        int from_column;      /* -1: a literal */
        char op;              /* 0, '+', '-', '*' */
        struct literal value; /* the literal, or the operand */
    } sets[OPEN400I_RECORD_MAX_FIELDS];
    uint32_t set_count = 0;
    for (;;) {
        if (set_count == column_count) return syntax(usage);
        int column = column_at_cursor();
        if (column < 0) return 0;
        if (!accept_symbol("=")) return syntax(usage);
        struct assignment *a = &sets[set_count];
        a->column = (uint32_t)column;
        a->op = 0;
        a->from_column = find_column(&tokens[at]);
        if (a->from_column >= 0) {
            ++at;
            if (symbol_is(&tokens[at], "+") || symbol_is(&tokens[at], "-") ||
                symbol_is(&tokens[at], "*")) {
                a->op = tokens[at].text[0];
                ++at;
                if (!parse_literal(&a->value)) return 0;
                if (columns[a->from_column].type != 'S' || columns[column].type != 'S' ||
                    a->value.is_text)
                    return fail(MSG_INPUT, "Arithmetic (+ - *) works on number columns.\n");
            } else if (columns[a->from_column].type != columns[column].type) {
                return fail(MSG_INPUT, "SET col = col needs columns of the same type.\n");
            }
        } else if (!parse_literal(&a->value)) {
            return 0;
        }
        ++set_count;
        if (!accept_symbol(",")) break;
    }
    if (!parse_where() || !statement_end(usage)) return 0;
    if (!rows_unlocked()) return 0;
    uint32_t changed = 0;
    uint8_t before[OPEN400I_RECORD_MAX_LENGTH];
    for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn) {
        uint8_t *slot = record_file_slot(rrn);
        if (slot[0] != 1U || !matches(slot + 1U)) continue;
        uint8_t *record = slot + 1U;
        for (uint32_t i = 0; i < record_file.rcdlen; ++i) before[i] = record[i];
        for (uint32_t s = 0; s < set_count; ++s) {
            const struct assignment *a = &sets[s];
            const struct column *target = &columns[a->column];
            if (a->from_column < 0) {
                if (!set_value(record, target, &a->value)) return 0;
                continue;
            }
            const struct column *source = &columns[a->from_column];
            if (a->op == 0) {
                /* Same type: copy (text cut or padded to the target's length). */
                int64_t copied = 0;
                if (target->type == 'S') {
                    if (!rescale(column_number(before, source), source->places, target->places, &copied) ||
                        !set_number(record, target, copied))
                        return fail_name(MSG_TOOLONG, "Value has more digits than column ",
                                         target->name, 10, ".\n");
                } else {
                    if (source->length > target->length) {
                        for (uint32_t i = target->length; i < source->length; ++i)
                            if (before[source->offset + i] != ' ')
                                return fail_name(MSG_TOOLONG, "Value too long for column ",
                                                 target->name, 10, ".\n");
                    }
                    for (uint32_t i = 0; i < target->length; ++i)
                        record[target->offset + i] =
                            i < source->length ? before[source->offset + i] : ' ';
                }
                continue;
            }
            int64_t left = column_number(before, source), right = a->value.number;
            uint32_t places = source->places;
            if (a->op != '*') {
                /* + and -: both to the same decimal places first. */
                uint32_t common = places > a->value.scale ? places : a->value.scale;
                if (!rescale(left, places, common, &left) ||
                    !rescale(right, a->value.scale, common, &right))
                    return fail(MSG_TOOLONG, "Result too large.\n");
                places = common;
            } else {
                places += a->value.scale;
            }
            int64_t result = a->op == '+' ? left + right
                           : a->op == '-' ? left - right : left * right;
            if (a->op == '*' && right != 0 && (result / right != left))
                return fail(MSG_TOOLONG, "Result too large.\n");
            /* Places beyond the column's are cut, as in a script's *DEC. */
            if (!rescale(result, places, target->places, &result) ||
                !set_number(record, target, result))
                return fail_name(MSG_TOOLONG, "Value has more digits than column ",
                                 target->name, 10, ".\n");
        }
        ++changed;
    }
    if (record_file.keylen != 0) {
        for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn) {
            uint8_t *slot = record_file_slot(rrn);
            if (slot[0] == 1U && record_file_find_key(slot, rrn) != 0)
                return fail(MSG_EXISTS, "Duplicate key: the update would repeat a primary key.\n");
        }
    }
    if (changed != 0 && !store_table(user_id, session, changed)) return 0;
    write_u32(changed);
    write_text(changed == 1U ? " row updated.\n" : " rows updated.\n");
    return 1;
}

static int delete_rows(uint32_t user_id, uint32_t session)
{
    static const char usage[] = "Usage: SQL DELETE FROM lib/name [WHERE ...]\n";
    if (!accept_word("FROM")) return syntax(usage);
    if (!open_table(user_id, session) || !parse_where() || !statement_end(usage)) return 0;
    if (!rows_unlocked()) return 0;
    uint32_t deleted = 0;
    for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn) {
        uint8_t *slot = record_file_slot(rrn);
        if (slot[0] != 1U || !matches(slot + 1U)) continue;
        slot[0] = 0;
        ++deleted;
    }
    if (deleted != 0 && !store_table(user_id, session, deleted)) return 0;
    write_u32(deleted);
    write_text(deleted == 1U ? " row deleted.\n" : " rows deleted.\n");
    return 1;
}

/* ---- SELECT --------------------------------------------------------- */

enum { ITEM_COLUMN, ITEM_COUNT, ITEM_SUM, ITEM_MIN, ITEM_MAX, ITEM_AVG };

struct item {
    int kind;
    uint32_t column;
    int star; /* COUNT(*) */
};

static uint32_t rows[MAX_ROWS];
static uint32_t scratch[MAX_ROWS];
static uint32_t order_column;
static int order_descending;

static int row_before(uint32_t a, uint32_t b)
{
    const uint8_t *left = record_file_slot(a) + 1U;
    const uint8_t *right = record_file_slot(b) + 1U;
    const struct column *c = &columns[order_column];
    int cmp = 0;
    if (c->type == 'S') {
        int64_t x = column_number(left, c), y = column_number(right, c);
        cmp = x < y ? -1 : (x > y ? 1 : 0);
    } else {
        for (uint32_t i = 0; i < c->length && cmp == 0; ++i)
            if (left[c->offset + i] != right[c->offset + i])
                cmp = left[c->offset + i] < right[c->offset + i] ? -1 : 1;
    }
    if (cmp == 0) return a < b; /* stable: by row number */
    return order_descending ? cmp > 0 : cmp < 0;
}

/* Merge sort of rows[0..count) (stable). */
static void sort_rows(uint32_t count)
{
    for (uint32_t width = 1; width < count; width *= 2U) {
        for (uint32_t start = 0; start < count; start += 2U * width) {
            uint32_t middle = start + width < count ? start + width : count;
            uint32_t end = start + 2U * width < count ? start + 2U * width : count;
            uint32_t i = start, j = middle, k = start;
            while (i < middle && j < end)
                scratch[k++] = row_before(rows[j], rows[i]) ? rows[j++] : rows[i++];
            while (i < middle) scratch[k++] = rows[i++];
            while (j < end) scratch[k++] = rows[j++];
        }
        for (uint32_t i = 0; i < count; ++i) rows[i] = scratch[i];
    }
}

static char line[1200];
static uint32_t line_length;

static void line_put(const char *text, uint32_t length)
{
    for (uint32_t i = 0; i < length && line_length < sizeof(line) - 2U; ++i)
        line[line_length++] = text[i];
}

static void line_pad(uint32_t width)
{
    while (line_length < width && line_length < sizeof(line) - 2U) line[line_length++] = ' ';
}

static void line_flush(void)
{
    while (line_length > 0 && line[line_length - 1U] == ' ') --line_length;
    line[line_length++] = '\n';
    if (!program_mode) console_write_bytes(line, line_length);
    line_length = 0;
}

static uint32_t format_i64(int64_t value, char *out)
{
    char digits[20];
    uint32_t n = 0, length = 0;
    uint64_t magnitude = value < 0 ? (uint64_t)(-value) : (uint64_t)value;
    do {
        digits[n++] = (char)('0' + magnitude % 10U);
        magnitude /= 10U;
    } while (magnitude != 0);
    if (value < 0) out[length++] = '-';
    while (n != 0) out[length++] = digits[--n];
    return length;
}

/* value with `places` decimal places as text ("-0.50"); its length. */
static uint32_t format_decimal(int64_t value, uint32_t places, char *out)
{
    if (places == 0) return format_i64(value, out);
    char digits[24];
    uint32_t n = 0, length = 0;
    uint64_t magnitude = value < 0 ? (uint64_t)(-value) : (uint64_t)value;
    do {
        digits[n++] = (char)('0' + magnitude % 10U);
        magnitude /= 10U;
    } while (magnitude != 0 || n <= places);
    if (value < 0) out[length++] = '-';
    while (n != 0) {
        if (n == places) out[length++] = '.';
        out[length++] = digits[--n];
    }
    return length;
}

/* An aggregate's value over the selected rows, as text; its length. */
static uint32_t aggregate_value(const struct item *it, uint32_t count, char *out)
{
    const struct column *c = &columns[it->column];
    if (it->kind == ITEM_COUNT) return format_i64(count, out);
    if (count == 0) {
        out[0] = '-';
        return 1;
    }
    if (c->type == 'S') {
        int64_t sum = 0, best = column_number(record_file_slot(rows[0]) + 1U, c);
        for (uint32_t r = 0; r < count; ++r) {
            int64_t v = column_number(record_file_slot(rows[r]) + 1U, c);
            sum += v;
            if (it->kind == ITEM_MIN ? v < best : v > best) best = v;
        }
        if (it->kind == ITEM_SUM) return format_decimal(sum, c->places, out);
        if (it->kind != ITEM_AVG) return format_decimal(best, c->places, out);
        /* Two more decimal places than the column, rounded half away from zero. */
        int64_t scaled = sum * 100;
        int64_t q = scaled / (int64_t)count, r = scaled % (int64_t)count;
        if ((r < 0 ? -r : r) * 2 >= (int64_t)count) q += scaled < 0 ? -1 : 1;
        return format_decimal(q, c->places + 2U, out);
    }
    /* MIN / MAX of text, dates and times: by bytes. */
    const uint8_t *best = record_file_slot(rows[0]) + 1U + c->offset;
    for (uint32_t r = 1; r < count; ++r) {
        const uint8_t *v = record_file_slot(rows[r]) + 1U + c->offset;
        int cmp = 0;
        for (uint32_t b = 0; b < c->length && cmp == 0; ++b)
            if (v[b] != best[b]) cmp = v[b] < best[b] ? -1 : 1;
        if (it->kind == ITEM_MIN ? cmp < 0 : cmp > 0) best = v;
    }
    for (uint32_t b = 0; b < c->length; ++b) out[b] = (char)best[b];
    return c->length;
}

static uint32_t column_width(const struct column *c)
{
    uint32_t width = c->length, label = name_length(c->name);
    if (c->type == 'S' && c->places != 0) width += c->places == c->length ? 2U : 1U;
    return width > label ? width : label;
}

static const char select_usage[] =
    "Usage: SQL SELECT * | cols | COUNT(*) | SUM/MIN/MAX/AVG(col) FROM lib/name\n"
    "  [WHERE ...] [ORDER BY col [ASC|DESC]] [FETCH FIRST n ROWS ONLY]\n";

static int select_rows(uint32_t user_id, uint32_t session)
{
    struct item items[MAX_ITEMS];
    uint32_t item_count = 0;
    int star = 0;
    uint32_t aggregates = 0;
    /* The select list names columns of a table not yet loaded: remember
     * where it starts and parse it after FROM. */
    uint32_t list_start = at;
    if (accept_symbol("*")) {
        star = 1;
    } else {
        while (tokens[at].kind != TK_END && !word_is(&tokens[at], "FROM")) ++at;
    }
    if (!accept_word("FROM")) return syntax(select_usage);
    if (!open_table(user_id, session)) return 0;
    uint32_t after_table = at;
    if (star) {
        for (uint32_t i = 0; i < column_count; ++i) {
            items[i].kind = ITEM_COLUMN;
            items[i].column = i;
        }
        item_count = column_count;
    } else {
        at = list_start;
        for (;;) {
            if (item_count == MAX_ITEMS) return syntax(select_usage);
            struct item *it = &items[item_count];
            it->column = 0;
            it->star = 0;
            int kind = -1;
            if (word_is(&tokens[at], "COUNT")) kind = ITEM_COUNT;
            else if (word_is(&tokens[at], "SUM")) kind = ITEM_SUM;
            else if (word_is(&tokens[at], "MIN")) kind = ITEM_MIN;
            else if (word_is(&tokens[at], "MAX")) kind = ITEM_MAX;
            else if (word_is(&tokens[at], "AVG")) kind = ITEM_AVG;
            if (kind >= 0 && symbol_is(&tokens[at + 1U], "(")) {
                at += 2U;
                it->kind = kind;
                if (kind == ITEM_COUNT && accept_symbol("*")) {
                    it->star = 1;
                } else {
                    int column = column_at_cursor();
                    if (column < 0) return 0;
                    it->column = (uint32_t)column;
                    if (kind != ITEM_COUNT && columns[column].type != 'S' &&
                        (kind == ITEM_SUM || kind == ITEM_AVG))
                        return fail(MSG_INPUT, "SUM and AVG work on number columns.\n");
                }
                if (!accept_symbol(")")) return syntax(select_usage);
                ++aggregates;
            } else {
                int column = column_at_cursor();
                if (column < 0) return 0;
                it->kind = ITEM_COLUMN;
                it->column = (uint32_t)column;
            }
            ++item_count;
            if (word_is(&tokens[at], "FROM")) break;
            if (!accept_symbol(",")) return syntax(select_usage);
        }
        if (aggregates != 0 && aggregates != item_count)
            return fail(MSG_INPUT, "Mixing columns and COUNT/SUM/... needs GROUP BY, which is not supported.\n");
        at = after_table;
    }
    if (!parse_where()) return 0;
    int ordered = 0;
    order_descending = 0;
    if (accept_word("ORDER")) {
        if (!accept_word("BY")) return syntax(select_usage);
        int column = column_at_cursor();
        if (column < 0) return 0;
        order_column = (uint32_t)column;
        ordered = 1;
        if (accept_word("DESC")) order_descending = 1;
        else (void)accept_word("ASC");
    }
    uint32_t limit = 0xFFFFFFFFU;
    if (accept_word("FETCH")) {
        if (!accept_word("FIRST") || tokens[at].kind != TK_NUMBER || tokens[at].has_point || tokens[at].length > 5U)
            return syntax(select_usage);
        limit = 0;
        for (uint32_t i = 0; i < tokens[at].length; ++i)
            limit = limit * 10U + (uint32_t)(tokens[at].text[i] - '0');
        ++at;
        if (!(accept_word("ROWS") || accept_word("ROW")) || !accept_word("ONLY"))
            return syntax(select_usage);
    }
    if (!statement_end(select_usage)) return 0;

    uint32_t count = 0;
    for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn) {
        const uint8_t *slot = record_file_slot(rrn);
        if (slot[0] == 1U && matches(slot + 1U)) rows[count++] = rrn;
    }
    static char number[136];
    if (program_mode) {
        /* The rows as values: an aggregate row, or the selected rows. */
        program_selected = 1;
        program_items = item_count;
        if (aggregates != 0) {
            for (uint32_t i = 0; i < item_count; ++i)
                program_value(number, aggregate_value(&items[i], count, number));
            program_row_count = 1;
            return 1;
        }
        if (ordered) sort_rows(count);
        if (count > limit) count = limit;
        for (uint32_t r = 0; r < count; ++r) {
            const uint8_t *record = record_file_slot(rows[r]) + 1U;
            for (uint32_t i = 0; i < item_count; ++i) {
                const struct column *c = &columns[items[i].column];
                if (c->type == 'S') {
                    program_value(number, format_decimal(column_number(record, c), c->places, number));
                } else {
                    uint32_t n = c->length;
                    while (n > 0 && record[c->offset + n - 1U] == ' ') --n;
                    program_value((const char *)record + c->offset, n);
                }
            }
        }
        program_row_count = count;
        return 1;
    }
    if (aggregates != 0) {
        for (uint32_t i = 0; i < item_count; ++i) {
            /* Names in a char array: a table of pointers would not be relocated. */
            static const char labels[6][6] = {"", "COUNT", "SUM", "MIN", "MAX", "AVG"};
            const char *label = labels[items[i].kind];
            uint32_t start = line_length;
            uint32_t n = 0;
            while (label[n] != '\0') ++n;
            line_put(label, n);
            line_put("(", 1);
            const struct column *c = &columns[items[i].column];
            if (items[i].star) line_put("*", 1);
            else line_put(c->name, name_length(c->name));
            line_put(")", 1);
            line_pad(start + 14U);
        }
        line_flush();
        for (uint32_t i = 0; i < item_count; ++i) {
            uint32_t start = line_length;
            line_put(number, aggregate_value(&items[i], count, number));
            line_pad(start + 14U);
        }
        line_flush();
        write_text("1 row selected.\n");
        return 1;
    }
    if (ordered) sort_rows(count);
    if (count > limit) count = limit;
    uint32_t start = 0;
    for (uint32_t i = 0; i < item_count; ++i) {
        const struct column *c = &columns[items[i].column];
        line_put(c->name, name_length(c->name));
        start += column_width(c) + 2U;
        line_pad(start);
    }
    line_flush();
    for (uint32_t r = 0; r < count; ++r) {
        const uint8_t *record = record_file_slot(rows[r]) + 1U;
        start = 0;
        for (uint32_t i = 0; i < item_count; ++i) {
            const struct column *c = &columns[items[i].column];
            uint32_t width = column_width(c);
            if (c->type == 'S') {
                uint32_t n = format_decimal(column_number(record, c), c->places, number);
                line_pad(start + width - n);
                line_put(number, n);
            } else {
                line_put((const char *)record + c->offset, c->length);
            }
            start += width + 2U;
            line_pad(start);
        }
        line_flush();
    }
    write_u32(count);
    write_text(count == 1U ? " row selected.\n" : " rows selected.\n");
    return 1;
}

/* ---- transactions --------------------------------------------------- */

static void txn_close(void)
{
    txn_open = 0;
    txn_table_length = 0;
    txn_changes = 0;
}

static int commit(uint32_t user_id, uint32_t session)
{
    if (!txn_open || txn_session != session) return fail(MSG_NODATA, "No transaction is open.\n");
    if (txn_table_length == 0 || txn_changes == 0) {
        txn_close();
        write_text("Transaction committed: no changes.\n");
        return 1;
    }
    for (uint32_t i = 0; i < txn_table_length; ++i) table_name[i] = txn_table[i];
    table_length = txn_table_length;
    if (!load_from_store(user_id)) {
        txn_close();
        return 0;
    }
    if (fnv1a(record_file_bytes(), body_bytes()) != txn_base_hash) {
        txn_close();
        return fail(MSG_EXISTS, "The table changed outside the transaction; rolled back.\n");
    }
    stage_restore();
    uint32_t changes = txn_changes;
    txn_close();
    if (record_file_save_as(user_id, table_name, table_length) != 0)
        return fail(MSG_AUTH, "Commit failed (no authority or storage error); rolled back.\n");
    write_text("Transaction committed: ");
    write_u32(changes);
    write_text(changes == 1U ? " row change.\n" : " row changes.\n");
    return 1;
}

/*
 * The SQL system call: runs one statement for a program, writing nothing
 * to the console. Returns the rows a SELECT found (out holds [items u16]
 * [rows u32] and each row's values as a length byte and text) or the rows
 * another statement changed; on failure -(message number), with the
 * message as text in out. -90 when the rows do not fit in out.
 */
int sql_program_execute(uint32_t user_id, uint32_t session, const char *text,
                        uint32_t length, uint8_t *out, uint32_t capacity)
{
    static char statement[4096];
    if (capacity < 64U) return -75;
    if (length >= sizeof(statement)) {
        static const char too_long[] = "The SQL statement is longer than 4095 characters.";
        for (uint32_t i = 0; i < sizeof(too_long); ++i) out[i] = (uint8_t)too_long[i];
        return -90;
    }
    for (uint32_t i = 0; i < length; ++i) statement[i] = text[i] == '\n' ? ' ' : text[i];
    statement[length] = '\0';
    program_mode = 1;
    program_out = out;
    program_capacity = capacity;
    program_used = 6;
    program_row_count = 0;
    program_items = 0;
    program_overflow = 0;
    program_selected = 0;
    program_fail_id = 0;
    program_last_number = 0;
    program_message[0] = '\0';
    int ok = sql_execute(user_id, session, statement);
    program_mode = 0;
    if (ok && program_overflow) {
        ok = 0;
        program_fail_id = MSG_TOOLONG;
        const char *m = "The rows do not fit (32 KiB); select fewer with WHERE or FETCH FIRST n ROWS ONLY.";
        uint32_t n = 0;
        while (m[n] != '\0' && n < sizeof(program_message) - 1U) {
            program_message[n] = m[n];
            ++n;
        }
        program_message[n] = '\0';
    }
    if (!ok) {
        uint32_t id = program_fail_id != 0 ? program_fail_id : MSG_INPUT;
        const char *m = program_message[0] != '\0' ? program_message
                      : "The statement failed; the system's message is on the console.";
        uint32_t n = 0;
        while (m[n] != '\0' && n < capacity - 1U) {
            out[n] = (uint8_t)m[n];
            ++n;
        }
        out[n] = 0;
        return -(int)id;
    }
    out[0] = (uint8_t)(program_items >> 8);
    out[1] = (uint8_t)program_items;
    out[2] = (uint8_t)(program_row_count >> 24);
    out[3] = (uint8_t)(program_row_count >> 16);
    out[4] = (uint8_t)(program_row_count >> 8);
    out[5] = (uint8_t)program_row_count;
    return (int)(program_selected ? program_row_count : program_last_number);
}

void sql_session_end(uint32_t session)
{
    if (!txn_open || txn_session != session) return;
    txn_close();
    write_text("Open SQL transaction rolled back.\n");
}

/* Runs one statement; 1 when it worked (the failure message is printed). */
static int sql_execute_body(uint32_t user_id, uint32_t session, const char *text);

/* One statement's writes are one object-store transaction (2026-12-14). */
int sql_execute(uint32_t user_id, uint32_t session, const char *text)
{
    object_store_transaction_begin();
    int ok = sql_execute_body(user_id, session, text);
    if (object_store_transaction_end() != 0) ok = 0;
    return ok;
}

static int sql_execute_body(uint32_t user_id, uint32_t session, const char *text)
{
    if (!tokenize(text)) return 0;
    if (txn_open && txn_session != session)
        return fail(MSG_INPUT, "Another job has an SQL transaction open; try again later.\n");
    if (accept_word("SELECT")) return select_rows(user_id, session);
    if (accept_word("INSERT")) return insert(user_id, session);
    if (accept_word("UPDATE")) return update(user_id, session);
    if (accept_word("DELETE")) return delete_rows(user_id, session);
    if (accept_word("CREATE")) {
        int unique = accept_word("UNIQUE");
        if (accept_word("INDEX")) {
            if (txn_open && txn_session == session)
                return fail(MSG_INPUT, "CREATE INDEX is not allowed in a transaction.\n");
            return create_index(user_id, unique);
        }
        if (unique || !accept_word("TABLE")) return syntax(create_usage);
        if (txn_open && txn_session == session)
            return fail(MSG_INPUT, "CREATE TABLE is not allowed in a transaction.\n");
        return create_table(user_id);
    }
    if (accept_word("DROP")) {
        if (accept_word("INDEX")) return drop_table(user_id, session, 1);
        if (!accept_word("TABLE")) return syntax("Usage: SQL DROP TABLE lib/name\n");
        return drop_table(user_id, session, 0);
    }
    if (accept_word("BEGIN") || (accept_word("START") && accept_word("TRANSACTION"))) {
        (void)accept_word("WORK");
        if (!statement_end("Usage: SQL BEGIN\n")) return 0;
        if (txn_open) return fail(MSG_EXISTS, "A transaction is already open.\n");
        txn_open = 1;
        txn_session = session;
        txn_table_length = 0;
        txn_changes = 0;
        write_text("Transaction started.\n");
        return 1;
    }
    if (accept_word("COMMIT")) {
        (void)accept_word("WORK");
        if (!statement_end("Usage: SQL COMMIT\n")) return 0;
        return commit(user_id, session);
    }
    if (accept_word("ROLLBACK")) {
        (void)accept_word("WORK");
        if (!statement_end("Usage: SQL ROLLBACK\n")) return 0;
        if (!txn_open || txn_session != session) return fail(MSG_NODATA, "No transaction is open.\n");
        uint32_t changes = txn_changes;
        txn_close();
        write_text("Transaction rolled back: ");
        write_u32(changes);
        write_text(changes == 1U ? " row change dropped.\n" : " row changes dropped.\n");
        return 1;
    }
    return syntax("SQL statements: SELECT, INSERT, UPDATE, DELETE, CREATE TABLE, DROP TABLE,\n"
                  "  CREATE [UNIQUE] INDEX, DROP INDEX,\n"
                  "  BEGIN, COMMIT, ROLLBACK (HELP SQL shows the forms).\n");
}
