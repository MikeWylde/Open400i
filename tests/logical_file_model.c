/*
 * Host model test for keyed and logical files in kernel/record_file.c
 * (O4PF0004, O4LF0001) against a small fake object store: keys on any
 * fields, descending fields, repeated keys in RRN order, numeric key order,
 * every RECORD_POSITION operation through a physical and a logical file,
 * unique logical files checked on writes, an O4PF0003 file turned into
 * O4PF0004 with its records, and deletes in the right order.
 */
#include <stdio.h>
#include <string.h>

#include "open400i.h"
#include "open400i_abi.h"

#define OBJECTS 8
static struct {
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint8_t data[OPEN400I_OBJECT_LARGE_MAX_BYTES];
    uint32_t length;
    int present;
} store[OBJECTS];

static int find(const char *name, uint32_t length)
{
    for (int i = 0; i < OBJECTS; ++i)
        if (store[i].present && strlen(store[i].name) == length &&
            memcmp(store[i].name, name, length) == 0) return i;
    return -1;
}

/* Record locks (2026-12-10): no script job runs here. */
uint32_t open400i_job_now(void) { return 0; }

int object_store_get_as(uint32_t user_id, const char *name, uint32_t name_length,
                        void *data, uint32_t capacity)
{
    (void)user_id;
    int i = find(name, name_length);
    if (i < 0) return -2;
    if (store[i].length > capacity) return -7;
    memcpy(data, store[i].data, store[i].length);
    return (int)store[i].length;
}

int object_store_put_as(uint32_t user_id, const char *name, uint32_t name_length,
                        const void *data, uint32_t data_length)
{
    (void)user_id;
    int i = find(name, name_length);
    for (int j = 0; i < 0 && j < OBJECTS; ++j)
        if (!store[j].present) i = j;
    if (i < 0) return -28;
    memcpy(store[i].name, name, name_length);
    store[i].name[name_length] = '\0';
    memcpy(store[i].data, data, data_length);
    store[i].length = data_length;
    store[i].present = 1;
    return 0;
}

static void drop(const char *name)
{
    int i = find(name, (uint32_t)strlen(name));
    if (i >= 0) store[i].present = 0;
}

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

#define PF "SHOP/ORDERS"
#define LF "SHOP/BYCUST"
#define L(s) s, (uint32_t)strlen(s)

/* ID S4, CUST A6, AMOUNT S7: 17 bytes. */
static const char names[] = "ID        CUST      AMOUNT    ";
static const char types[] = {'S', 'A', 'S'};
static const uint8_t lengths[] = {4, 6, 7};

static int add(const char *file, const char *record)
{
    return record_file_add_as(0, L(file), record, (uint32_t)strlen(record));
}

/* Runs a positioning operation; returns the RRN and leaves the record's ID in id. */
static int pos(const char *file, uint32_t op, uint32_t parts, const char *key, uint32_t from,
               char id[5])
{
    char out[OPEN400I_RECORD_MAX_LENGTH];
    int rrn = record_file_position_as(0, L(file), op, parts, key, key ? (uint32_t)strlen(key) : 0U,
                                      from, out, sizeof(out));
    if (rrn > 0) { memcpy(id, out, 4); id[4] = '\0'; } else { id[0] = '\0'; }
    return rrn;
}

int main(void)
{
    char id[5];
    uint32_t clash = 0;
    /* A file made as O4PF0003 (key: ID, unique), then four records. */
    record_file_start_fields(3, names, types, lengths, 1);
    CHECK(record_file_save_as(0, L(PF)) == 0);
    CHECK(add(PF, "0003ADA   0001500") == 1);
    CHECK(add(PF, "0001BOB   0000250") == 2);
    CHECK(add(PF, "0002ADA   0000990") == 3);
    CHECK(add(PF, "0004CY    -000020") == 4);
    CHECK(add(PF, "0001DUP   0000001") == -17);

    /* CRTLF over it: CUST, then AMOUNT descending; the file becomes O4PF0004. */
    uint8_t desc[2] = {0, 1};
    CHECK(record_file_create_logical_as(0, L(LF), L(PF), "CUST      AMOUNT    ", desc, 2, 0,
                                        &clash) == 0);
    CHECK(record_file_load_as(0, L(PF)) == 0 && record_file_version() == 4U);
    CHECK(record_file.slots == 4);
    CHECK(add(PF, "0001DUP   0000001") == -17); /* the file's own key is still unique */

    /* Key order of the logical file: ADA 1500, ADA 990, BOB, CY. */
    CHECK(pos(LF, OPEN400I_RECORD_FIRST, 0, 0, 0, id) == 1 && strcmp(id, "0003") == 0);
    CHECK(pos(LF, OPEN400I_RECORD_NEXT, 0, 0, 1, id) == 3);
    CHECK(pos(LF, OPEN400I_RECORD_NEXT, 0, 0, 3, id) == 2);
    CHECK(pos(LF, OPEN400I_RECORD_NEXT, 0, 0, 2, id) == 4);
    CHECK(pos(LF, OPEN400I_RECORD_NEXT, 0, 0, 4, id) == -61);
    CHECK(pos(LF, OPEN400I_RECORD_LAST, 0, 0, 0, id) == 4);
    CHECK(pos(LF, OPEN400I_RECORD_PREV, 0, 0, 4, id) == 2);
    /* Partial keys: CUST only. */
    CHECK(pos(LF, OPEN400I_RECORD_EQ, 1, "ADA", 0, id) == 1);
    CHECK(pos(LF, OPEN400I_RECORD_GE, 1, "AZ", 0, id) == 2);
    CHECK(pos(LF, OPEN400I_RECORD_GT, 1, "ADA", 0, id) == 2);
    CHECK(pos(LF, OPEN400I_RECORD_LE, 1, "ADA", 0, id) == 3);
    CHECK(pos(LF, OPEN400I_RECORD_LT, 1, "BOB", 0, id) == 3);
    CHECK(pos(LF, OPEN400I_RECORD_EQ, 1, "ZED", 0, id) == -61);
    /* Full key: ADA with AMOUNT 990. */
    CHECK(pos(LF, OPEN400I_RECORD_EQ, 0, "ADA   0000990", 0, id) == 3);
    /* NEXT from a given key works after the record is gone. */
    CHECK(pos(LF, OPEN400I_RECORD_NEXT, 0, "ADA   0000990", 3, id) == 2);
    CHECK(pos(LF, OPEN400I_RECORD_EQ, 9, "ADA", 0, id) == -22);
    CHECK(pos(LF, 42, 0, 0, 0, id) == -22);

    /* A second logical file: AMOUNT ascending, numeric order (-20 first). */
    uint8_t up[1] = {0};
    CHECK(record_file_create_logical_as(0, L("SHOP/BYAMT"), L(PF), "AMOUNT    ", up, 1, 0,
                                        &clash) == 0);
    CHECK(pos("SHOP/BYAMT", OPEN400I_RECORD_FIRST, 0, 0, 0, id) == 4);
    CHECK(pos("SHOP/BYAMT", OPEN400I_RECORD_NEXT, 0, 0, 4, id) == 2);
    CHECK(pos("SHOP/BYAMT", OPEN400I_RECORD_LAST, 0, 0, 0, id) == 1);

    /* A unique logical file cannot be built over repeated keys ... */
    CHECK(record_file_create_logical_as(0, L("SHOP/UCUST"), L(PF), "CUST      ", up, 1, 1,
                                        &clash) == -17 && clash == 3);
    CHECK(find(L("SHOP/UCUST")) < 0);
    /* ... but over AMOUNT it can, and then writes through any file keep it unique. */
    CHECK(record_file_create_logical_as(0, L("SHOP/UAMT"), L(PF), "AMOUNT    ", up, 1, 1,
                                        &clash) == 0);
    CHECK(add(PF, "0009EVE   0000250") == -17);
    CHECK(add(LF, "0009EVE   0000250") == -17);
    CHECK(add(LF, "0009EVE   0000251") == 5);
    CHECK(record_file_update_as(0, L(LF), 5, "0009EVE   0000990", 17) == -17);
    CHECK(record_file_update_as(0, L(LF), 5, "0009EVE   0000777", 17) == 0);
    CHECK(pos(LF, OPEN400I_RECORD_EQ, 1, "EVE", 0, id) == 5);

    /* Describe through the logical file: key places and flags. */
    uint8_t layout[OPEN400I_RECORD_DESCRIBE_MAX_BYTES];
    CHECK(record_file_describe_as(0, L(LF), layout, sizeof(layout)) == 3);
    CHECK(layout[4] == (2U | 4U));                  /* logical, numeric keys; not unique */
    CHECK(layout[3] == 13U);                        /* CUST + AMOUNT */
    CHECK(layout[8 + 15] == 0U);                    /* ID: not a key field */
    CHECK(layout[8 + 16 + 15] == 1U);               /* CUST first */
    CHECK(layout[8 + 32 + 15] == (2U | 0x80U));     /* AMOUNT second, descending */

    /* Deletes: not the physical file while logical files are over it. */
    CHECK(record_file_before_delete(L(PF)) == -26);
    CHECK(record_file_before_delete(L(LF)) == 0);
    drop(LF);
    CHECK(record_file_before_delete(L("SHOP/BYAMT")) == 0);
    drop("SHOP/BYAMT");
    CHECK(record_file_load_as(0, L(PF)) == 0 && record_file_logical_count() == 1U);
    CHECK(record_file_before_delete(L("SHOP/UAMT")) == 0);
    drop("SHOP/UAMT");
    CHECK(record_file_before_delete(L(PF)) == 0);
    CHECK(record_file_load_as(0, L(PF)) == 0 && record_file.slots == 5 &&
          record_file_logical_count() == 0U);
    CHECK(add(PF, "0010EVE   0000250") == 6); /* no unique logical file any more */

    /* A logical file whose physical file lost its entry is damaged. */
    CHECK(record_file_create_logical_as(0, L(LF), L(PF), "CUST      ", up, 1, 0, &clash) == 0);
    record_file_load_as(0, L(PF));
    CHECK(record_file_logical_count() == 1U);
    {
        int i = find(L(PF));
        uint8_t *count = store[i].data + 32;
        count[3] = 0; /* hash now wrong too: damaged either way */
        CHECK(record_file_load_as(0, L(LF)) == -74);
    }

    /* An O4PF0004 file with repeated, descending keys from the start. */
    static const char log_names[] = "DAY       MSG       ";
    static const char log_types[] = {'L', 'A'};
    static const uint8_t log_lengths[] = {10, 8};
    uint8_t code = 0x80;
    record_file_start_keyed(2, log_names, log_types, log_lengths, &code, 1, 0);
    CHECK(record_file_save_as(0, L("SHOP/LOG")) == 0);
    CHECK(add("SHOP/LOG", "2026-12-01first") == 1);
    CHECK(add("SHOP/LOG", "2026-12-05second") == 2);
    CHECK(add("SHOP/LOG", "2026-12-01third") == 3);
    char out[OPEN400I_RECORD_MAX_LENGTH];
    CHECK(record_file_position_as(0, L("SHOP/LOG"), OPEN400I_RECORD_FIRST, 0, 0, 0, 0, out, 64) == 2);
    CHECK(record_file_position_as(0, L("SHOP/LOG"), OPEN400I_RECORD_NEXT, 0, 0, 0, 2, out, 64) == 1);
    CHECK(record_file_position_as(0, L("SHOP/LOG"), OPEN400I_RECORD_NEXT, 0, 0, 0, 1, out, 64) == 3);
    CHECK(record_file_read_key_as(0, L("SHOP/LOG"), "2026-12-01", 10, out, 64) == 1);

    /* Files without a key: RRN order. */
    record_file_start(5, 0);
    CHECK(record_file_save_as(0, L("SHOP/PLAIN")) == 0);
    CHECK(add("SHOP/PLAIN", "a") == 1 && add("SHOP/PLAIN", "b") == 2);
    CHECK(record_file_position_as(0, L("SHOP/PLAIN"), OPEN400I_RECORD_LAST, 0, 0, 0, 0, out, 64) == 2);
    CHECK(record_file_position_as(0, L("SHOP/PLAIN"), OPEN400I_RECORD_PREV, 0, 0, 0, 2, out, 64) == 1);
    CHECK(record_file_position_as(0, L("SHOP/PLAIN"), OPEN400I_RECORD_EQ, 0, "a", 1, 0, out, 64) == -22);

    if (failures != 0) {
        printf("%d logical file check(s) failed\n", failures);
        return 1;
    }
    printf("Keyed and logical file model checks OK\n");
    return 0;
}
