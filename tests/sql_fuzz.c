/*
 * Host fuzz test of the SQL statements (2026-12-11): kernel/sql.c and
 * kernel/record_file.c are linked with an object store kept in memory and
 * small stand-ins for the kernel's CRTPF, CRTLF and DLTOBJ. A seeded
 * generator writes statements from the SQL subset's grammar (tables with
 * every column type, long names, indexes, inserts, selects with
 * conditions and ORDER BY, updates, deletes, transactions from three
 * sessions), then damages some of them (cut short, characters changed,
 * tokens repeated) and adds random text. They run on the console path and
 * the program path (sql_program_execute, with output buffers of exact
 * size). After each one every stored table must still load and pass the
 * field checks. Built with the sanitizers when the host compiler has
 * them. Usage: sql-fuzz-test [statements] [seed]; it prints the counts
 * and "sql fuzz OK".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "open400i.h"
#include "open400i_abi.h"

static uint64_t rng = 0xA0761D6478BD642FULL;

static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 16);
}

static uint32_t below(uint32_t n)
{
    return n == 0 ? 0 : rnd() % n;
}

static char history[6][8192];
static uint32_t history_next;

static void fail(const char *what, const char *statement)
{
    for (uint32_t i = 0; i < 6U; ++i)
        if (history[(history_next + i) % 6U][0] != '\0')
            fprintf(stderr, "  earlier: %.300s\n", history[(history_next + i) % 6U]);
    fprintf(stderr, "sql fuzz FAILED: %s (rng state %016llx)\n  statement: %s\n", what,
            (unsigned long long)rng, statement != NULL ? statement : "");
    exit(1);
}

/* ---- the object store, in memory ---------------------------------- */

#define OBJECTS 24U
struct object {
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t name_length;
    uint8_t *data;
    uint32_t length;
    char writer[400];
};
static const char *current_statement = "";
static struct object objects[OBJECTS];
static uint64_t puts_done, creates_done, indexes_done, drops_done;

static struct object *find(const char *name, uint32_t length)
{
    for (uint32_t i = 0; i < OBJECTS; ++i)
        if (objects[i].data != NULL && objects[i].name_length == length &&
            memcmp(objects[i].name, name, length) == 0) return &objects[i];
    return NULL;
}

/* Transactions (2026-12-14): the in-memory store has nothing to group. */
void object_store_transaction_begin(void) {}
int object_store_transaction_end(void) { return 0; }

int object_store_get_as(uint32_t user_id, const char *name, uint32_t name_length,
                        void *data, uint32_t capacity)
{
    (void)user_id;
    struct object *o = find(name, name_length);
    if (o == NULL) return -2;
    if (o->length > capacity) return -7;
    memcpy(data, o->data, o->length);
    return (int)o->length;
}

int object_store_put_as(uint32_t user_id, const char *name, uint32_t name_length,
                        const void *data, uint32_t data_length)
{
    (void)user_id;
    if (name_length == 0 || name_length >= OPEN400I_OBJECT_NAME_BYTES) fail("bad object name", NULL);
    if (below(200) == 0) return -5; /* a storage error now and then */
    struct object *o = find(name, name_length);
    for (uint32_t i = 0; o == NULL && i < OBJECTS; ++i)
        if (objects[i].data == NULL) o = &objects[i];
    if (o == NULL) return -28;
    uint8_t *copy = malloc(data_length ? data_length : 1U);
    if (copy == NULL) abort();
    memcpy(copy, data, data_length);
    free(o->data);
    o->data = copy;
    o->length = data_length;
    memcpy(o->name, name, name_length);
    o->name_length = name_length;
    snprintf(o->writer, sizeof(o->writer), "%.390s", current_statement);
    ++puts_done;
    return 0;
}

uint32_t open400i_job_now(void) { return 0; }

static uint64_t console_bytes, failures;

void console_write_bytes(const char *bytes, uint64_t length)
{
    for (uint64_t i = 0; i < length; ++i)
        if (bytes[i] == '\0') fail("NUL written to the console", NULL);
    console_bytes += length;
}

void open400i_sql_failure(uint32_t message_id, const char *text)
{
    (void)text;
    if (message_id == 0 || message_id > 999U) fail("message number out of range", NULL);
    ++failures;
}

/* CRTPF lib/name FIELDS(name:Tn[.p] ...) [KEYFLD(a b ...)], as create_table writes it. */
int open400i_sql_create_file(uint32_t user_id, const char *arguments)
{
    if (strlen(arguments) >= 320U) fail("CRTPF arguments longer than their buffer", arguments);
    char name[64];
    uint32_t n = 0;
    while (arguments[n] != ' ' && arguments[n] != '\0' && n < sizeof(name) - 1U) {
        name[n] = arguments[n];
        ++n;
    }
    name[n] = '\0';
    if (find(name, n) != NULL) return 0;
    const char *p = strstr(arguments, "FIELDS(");
    if (p == NULL) fail("CRTPF without FIELDS", arguments);
    p += 7;
    char names[OPEN400I_RECORD_MAX_FIELDS * 10U], types[OPEN400I_RECORD_MAX_FIELDS];
    uint8_t lengths[OPEN400I_RECORD_MAX_FIELDS], places[OPEN400I_RECORD_MAX_FIELDS];
    memset(names, ' ', sizeof(names));
    uint32_t count = 0;
    while (*p != ')') {
        if (count == OPEN400I_RECORD_MAX_FIELDS) fail("CRTPF with too many fields", arguments);
        uint32_t k = 0;
        while (*p != ':') {
            if (*p == '\0' || k == 10U) fail("CRTPF field name", arguments);
            char c = *p++;
            names[count * 10U + k++] = c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
        }
        ++p;
        types[count] = *p++;
        uint32_t length = 0;
        while (*p >= '0' && *p <= '9') length = length * 10U + (uint32_t)(*p++ - '0');
        places[count] = 0;
        if (*p == '.') {
            places[count] = (uint8_t)(p[1] - '0');
            p += 2;
        }
        lengths[count] = (uint8_t)(types[count] == 'L' ? 10U : types[count] == 'T' ? 8U
                                   : types[count] == 'Z' ? 19U : length);
        ++count;
        if (*p == ' ') ++p;
    }
    uint32_t key_fields = 0;
    const char *key = strstr(p, "KEYFLD(");
    if (key != NULL)
        for (key += 7; *key != ')' && *key != '\0'; ++key)
            if (*key == ' ' || key[1] == ')') ++key_fields;
    if (!record_file_fields_ok(count, names, types, lengths, key_fields)) return 0;
    uint8_t codes[OPEN400I_RECORD_MAX_FIELDS];
    for (uint32_t k = 0; k < key_fields; ++k) codes[k] = (uint8_t)k;
    int any_places = 0;
    for (uint32_t i = 0; i < count; ++i) any_places |= places[i] != 0;
    if (any_places || below(2)) { /* places need the newer header, as in CRTPF */
        record_file_next_places(places, count);
        record_file_start_keyed(count, names, types, lengths, codes, key_fields, 1);
    } else {
        record_file_next_places(places, 0);
        record_file_start_fields(count, names, types, lengths, key_fields);
    }
    if (record_file_save_as(user_id, name, n) != 0) return 0;
    ++creates_done;
    return 1;
}

/* CRTLF lib/ix PFILE(lib/t) KEYFLD(a [*DESCEND] ...) [UNIQUE(*YES)]. */
int open400i_sql_create_index(uint32_t user_id, const char *arguments)
{
    if (strlen(arguments) >= 256U) fail("CRTLF arguments longer than their buffer", arguments);
    char name[64], physical[64];
    uint32_t n = 0, pn = 0;
    while (arguments[n] != ' ' && arguments[n] != '\0' && n < sizeof(name) - 1U) {
        name[n] = arguments[n];
        ++n;
    }
    name[n] = '\0';
    const char *p = strstr(arguments, "PFILE(");
    const char *k = strstr(arguments, "KEYFLD(");
    if (p == NULL || k == NULL) fail("CRTLF arguments", arguments);
    for (p += 6; *p != ')' && pn < sizeof(physical) - 1U; ++p) physical[pn++] = *p;
    char key_names[80];
    uint8_t descending[8];
    uint32_t count = 0;
    memset(key_names, ' ', sizeof(key_names));
    for (k += 7; *k != ')';) {
        if (count == 8U) fail("CRTLF with too many keys", arguments);
        uint32_t j = 0;
        while (*k != ' ' && *k != ')') {
            char c = *k++;
            if (j < 10U) key_names[count * 10U + j++] = c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
        }
        descending[count] = 0;
        if (strncmp(k, " *DESCEND", 9) == 0) {
            descending[count] = 1;
            k += 9;
        }
        ++count;
        if (*k == ' ') ++k;
    }
    if (find(name, n) != NULL) return 0;
    uint32_t clash = 0;
    int result = record_file_create_logical_as(user_id, name, n, physical, pn, key_names,
                                               descending, count,
                                               strstr(arguments, "UNIQUE(*YES)") != NULL, &clash);
    if (result == 0) ++indexes_done;
    return result == 0;
}

int open400i_sql_delete_object(uint32_t user_id, const char *name)
{
    (void)user_id;
    uint32_t n = (uint32_t)strlen(name);
    struct object *o = find(name, n);
    if (o == NULL) return 0;
    if (record_file_before_delete(name, n) != 0) return 0;
    free(o->data);
    o->data = NULL;
    ++drops_done;
    return 1;
}

/* ---- statements --------------------------------------------------- */

static char statement[8192];
static uint32_t length;

static void put(const char *text)
{
    while (*text != '\0' && length < sizeof(statement) - 1U) statement[length++] = *text++;
    statement[length] = '\0';
}

static void putf(const char *format, uint32_t a, uint32_t b)
{
    char text[64];
    snprintf(text, sizeof(text), format, a, b);
    put(text);
}

static const char *const tables[] = {"FUZZ/T", "FUZZ/ORDERS", "FUZZ/T", "FUZZ/A_VERY_LONG_TABLE_NAME_X",
                                     "FUZZ/IX", "FUZZ/IXD", "nolib", "FUZZ/"};
static const char *const columns[] = {"ID", "NAME", "QTY", "PRICE", "DAY", "AT", "STAMP",
                                      "COLUMNNAME", "X", "NOSUCH"};

static void value(void)
{
    uint32_t r = below(12);
    if (r < 3) putf("%u", below(r == 0 ? 10 : 1000000000U), 0);
    else if (r == 3) putf("-%u.%u", below(100000), below(1000));
    else if (r == 4) put("'2026-12-11'");
    else if (r == 5) put(below(2) ? "'23:59:58'" : "'23.59.58'");
    else if (r == 6) put("'2026-12-11-08.30.00'");
    else if (r == 7) put("'it''s'");
    else if (r == 8) {
        put("'");
        for (uint32_t i = below(140); i > 0; --i) {
            char c[2] = {(char)(0x20 + below(95)), 0};
            if (c[0] == '\'') c[0] = 'q';
            put(c);
        }
        put("'");
    } else if (r == 9) put("'%a_'");
    else if (r == 10) put("99999999999999999999");
    else put(columns[below(10)]);
}

static void condition(void)
{
    static const char *const ops[] = {" = ", " <> ", " != ", " < ", " > ", " <= ", " >= ", " LIKE ", " ? "};
    uint32_t parts = 1U + below(10);
    for (uint32_t i = 0; i < parts; ++i) {
        if (i != 0) put(below(2) ? " AND " : " OR ");
        put(columns[below(10)]);
        put(ops[below(9)]);
        value();
    }
}

static void make_statement(void)
{
    length = 0;
    statement[0] = '\0';
    const char *table = below(2) ? "FUZZ/T" : tables[below(8)];
    uint32_t r = below(100);
    if (r >= 14 && r < 17 && below(3) != 0) r = 30; /* fewer drops */
    if (r >= 17 && r < 40 && below(2)) {
        /* A whole, well-typed row for FUZZ/T (see the seed statements). */
        put("INSERT INTO FUZZ/T VALUES ");
        uint32_t rows = 1U + below(5);
        for (uint32_t row = 0; row < rows; ++row) {
            if (row != 0) put(", ");
            putf("(%u, 'n%u', ", below(below(3) == 0 ? 1000000000U : 300), below(1000));
            putf("%u, %u.", below(99999), below(99999));
            putf("%02u, '2026-%02u-", below(100), 1U + below(12));
            putf("%02u', '%02u:", 1U + below(28), below(24));
            putf("%02u:00', '2026-12-11-%02u.", below(60), below(24));
            putf("%02u.%02u')", below(60), below(60));
        }
        goto damage;
    }
    if (r < 8) {
        put("CREATE TABLE ");
        put(table);
        put(" (");
        static const char *const types[] = {"CHAR(%u)", "VARCHAR(%u)", "INT", "INTEGER", "SMALLINT",
                                            "DECIMAL(%u,%u)", "NUMERIC(%u)", "DATE", "TIME",
                                            "TIMESTAMP", "CHAR", "BLOB"};
        uint32_t count = 1U + below(10);
        for (uint32_t c = 0; c < count; ++c) {
            if (c != 0) put(", ");
            if (below(4) == 0) putf("C%uLONGNAME", c, 0);
            else put(columns[c % 10U]);
            put(" ");
            putf(types[below(12)], below(5) == 0 ? below(400) : 1U + below(9), below(10));
            if (c == 0 && below(4) == 0) put(" PRIMARY KEY");
            if (below(8) == 0) put(" NOT NULL");
        }
        if (below(3) == 0) {
            put(", PRIMARY KEY (");
            uint32_t keys = 1U + below(count);
            for (uint32_t k = 0; k < keys; ++k) {
                if (k != 0) put(", ");
                put(columns[k % 10U]);
            }
            put(")");
        }
        put(")");
    } else if (r < 10) {
        /* The longest arguments: a long name, eight long columns, all of them the key. */
        put("CREATE TABLE FUZZ/A_VERY_LONG_TABLE_NAME_XY1 (");
        for (uint32_t c = 0; c < 8U; ++c) {
            if (c != 0) put(", ");
            putf("COLUMNN%03u DECIMAL(9,%u)", c, 9U);
        }
        put(", PRIMARY KEY (");
        for (uint32_t c = 0; c < 8U; ++c) {
            if (c != 0) put(", ");
            putf("COLUMNN%03u", c, 0);
        }
        put("))");
    } else if (r < 14) {
        put(below(2) ? "CREATE UNIQUE INDEX " : "CREATE INDEX ");
        put(below(2) ? "FUZZ/IX" : "FUZZ/IXD");
        put(" ON ");
        put(table);
        put(" (");
        uint32_t keys = 1U + below(9);
        for (uint32_t k = 0; k < keys; ++k) {
            if (k != 0) put(", ");
            put(columns[below(10)]);
            if (below(3) == 0) put(below(2) ? " DESC" : " ASC");
        }
        put(")");
    } else if (r < 17) {
        put(below(3) == 0 ? "DROP INDEX " : "DROP TABLE ");
        put(table);
    } else if (r < 40) {
        put("INSERT INTO ");
        put(table);
        if (below(2)) {
            put(" (");
            uint32_t n = 1U + below(9);
            for (uint32_t c = 0; c < n; ++c) {
                if (c != 0) put(", ");
                put(columns[below(10)]);
            }
            put(")");
        }
        put(" VALUES ");
        uint32_t rows = 1U + below(below(6) == 0 ? 40 : 3);
        for (uint32_t row = 0; row < rows; ++row) {
            if (row != 0) put(", ");
            put("(");
            uint32_t n = 1U + below(9);
            for (uint32_t c = 0; c < n; ++c) {
                if (c != 0) put(", ");
                value();
            }
            put(")");
        }
    } else if (r < 65) {
        put("SELECT ");
        uint32_t s = below(6);
        if (s == 0) put("*");
        else if (s == 1) put("COUNT(*)");
        else if (s == 2) {
            static const char *const f[] = {"SUM", "MIN", "MAX", "AVG", "COUNT"};
            put(f[below(5)]);
            put("(");
            put(columns[below(10)]);
            put(")");
        } else {
            uint32_t n = 1U + below(10);
            for (uint32_t c = 0; c < n; ++c) {
                if (c != 0) put(", ");
                put(columns[below(10)]);
            }
        }
        put(" FROM ");
        put(table);
        if (below(2)) {
            put(" WHERE ");
            condition();
        }
        if (below(3) == 0) {
            put(" ORDER BY ");
            put(columns[below(10)]);
            if (below(2)) put(" DESC");
        }
        if (below(4) == 0) putf(" FETCH FIRST %u ROWS ONLY", below(100), 0);
    } else if (r < 78) {
        put("UPDATE ");
        put(table);
        put(" SET ");
        uint32_t n = 1U + below(4);
        for (uint32_t c = 0; c < n; ++c) {
            if (c != 0) put(", ");
            put(columns[below(10)]);
            put(" = ");
            if (below(3) == 0) {
                put(columns[below(10)]);
                put(below(3) == 0 ? " + " : below(2) ? " - " : " * ");
                putf("%u", below(1000), 0);
            } else {
                value();
            }
        }
        if (below(2)) {
            put(" WHERE ");
            condition();
        }
    } else if (r < 86) {
        put("DELETE FROM ");
        put(table);
        if (below(3) != 0) {
            put(" WHERE ");
            condition();
        }
    } else if (r < 94) {
        static const char *const words[] = {"BEGIN", "COMMIT", "ROLLBACK", "START TRANSACTION",
                                            "COMMIT WORK", "BEGIN WORK", "ROLLBACK x"};
        put(words[below(7)]);
    } else {
        for (uint32_t i = below(300); i > 0; --i) {
            char c[2] = {(char)(1 + below(255)), 0};
            put(c);
        }
    }
    /* Damage some of them. */
damage:;
    uint32_t d = below(10);
    if (d == 0 && length != 0) {
        length = below(length);
        statement[length] = '\0';
    } else if (d == 1) {
        for (uint32_t i = 1U + below(4); i > 0 && length != 0; --i)
            statement[below(length)] = "(),'*=<>%_ 0Z;\""[below(16)];
    } else if (d == 2) {
        uint32_t copies = below(below(4) == 0 ? 200 : 20);
        for (uint32_t i = 0; i < copies; ++i) put(below(2) ? " ," : " AND X = 1");
    }
}

static void check_tables(void)
{
    static uint64_t checked_at = ~0ULL;
    if (puts_done == checked_at) return; /* nothing was written */
    checked_at = puts_done;
    for (uint32_t i = 0; i < OBJECTS; ++i) {
        if (objects[i].data == NULL) continue;
        int loaded = record_file_load_as(1000U, objects[i].name, objects[i].name_length);
        if (loaded != 0) {
            fprintf(stderr, "%.*s: %d, written by %s\n", (int)objects[i].name_length, objects[i].name, loaded, objects[i].writer);
            fail("a stored table no longer loads", statement);
        }
        if (record_file_is_logical()) continue;
        for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn) {
            uint8_t *slot = record_file_slot(rrn);
            if (slot != NULL && slot[0] != 0 && record_file_check_fields(slot) != 0)
                fail("a stored record fails its field checks", statement);
        }
    }
}

int main(int argc, char **argv)
{
    uint32_t count = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 60000U;
    if (argc > 2) rng = strtoull(argv[2], NULL, 0) | 1U;
    uint64_t worked = 0, program_runs = 0, rows_back = 0;
    static const char *const seed[] = {
        "CREATE TABLE FUZZ/T (ID INT PRIMARY KEY, NAME CHAR(20), QTY SMALLINT, PRICE DECIMAL(7,2), DAY DATE, AT TIME, STAMP TIMESTAMP)",
        "CREATE TABLE FUZZ/ORDERS (NAME CHAR(10), X CHAR(1), QTY INT)",
        "INSERT INTO FUZZ/T VALUES (1, 'one', 5, 12.50, '2026-12-11', '10:00:00', '2026-12-11-10.00.00')",
        "INSERT INTO FUZZ/ORDERS VALUES ('a', 'b', 3), ('c', 'd', 4)",
        "CREATE INDEX FUZZ/IX ON FUZZ/T (NAME DESC)",
    };
    for (uint32_t step = 0; step < count; ++step) {
        if (step % 100U == 0)
            for (uint32_t i = 0; i < sizeof(seed) / sizeof(seed[0]); ++i) {
                snprintf(statement, sizeof(statement), "%s", seed[i]);
                (void)sql_execute(1000U, 1U, statement);
            }
        make_statement();
        uint32_t session = below(4) == 0 ? 2U + below(2) : 1U;
        snprintf(history[history_next], sizeof(history[0]), "[s%u] %.8000s", session, statement);
        history_next = (history_next + 1U) % 6U;
        current_statement = statement;
        if (below(3) == 0) {
            uint32_t capacity = below(4) == 0 ? below(200) : 64U + below(40000);
            uint8_t *out = malloc(capacity ? capacity : 1U);
            if (out == NULL) abort();
            int result = sql_program_execute(1000U, session, statement, length, out, capacity);
            ++program_runs;
            if (result >= 0) {
                ++worked;
                rows_back += (uint32_t)result;
            } else if (capacity >= 64U && memchr(out, 0, capacity) == NULL) {
                fail("program failure message not ended in the buffer", statement);
            }
            free(out);
        } else if (sql_execute(1000U, session, statement)) {
            ++worked;
        }
        if (below(100) == 0) sql_session_end(1U + below(3));
        check_tables();
    }
    printf("statements %u, worked %llu, failures %llu, program runs %llu (rows %llu), tables "
           "created %llu, indexes %llu, drops %llu, writes %llu, console bytes %llu\n",
           count, (unsigned long long)worked, (unsigned long long)failures,
           (unsigned long long)program_runs, (unsigned long long)rows_back,
           (unsigned long long)creates_done, (unsigned long long)indexes_done,
           (unsigned long long)drops_done, (unsigned long long)puts_done,
           (unsigned long long)console_bytes);
    if (worked == 0 || creates_done == 0 || indexes_done == 0 || puts_done < 10U)
        fail("the generator never got statements through", NULL);
    printf("sql fuzz OK\n");
    return 0;
}
