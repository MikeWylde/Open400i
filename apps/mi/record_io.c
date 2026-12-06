/*
 * Uses the record-file syscalls on the keyed file DEMO/ITEM (RCDLEN 20,
 * KEYLEN 4) that check-record-file creates: reads by key and by RRN, adds a
 * record, and checks the refusals (duplicate key, unknown key, missing RRN,
 * short buffer, a key on the unkeyed DEMO/PLAIN, data longer than RCDLEN),
 * then reads the file in key order, updates and deletes records.
 * Each line shows a result; exits 0 when all are as expected, 3 otherwise.
 */
#include "open400i_abi.h"

static int ok = 1;

static void write_text(const char *text)
{
    uint64_t length = 0;
    while (text[length] != '\0') ++length;
    (void)open400i_write(text, length);
}

static void write_number(long value)
{
    char text[24];
    unsigned count = 0;
    unsigned long magnitude = value < 0 ? (unsigned long)-value : (unsigned long)value;
    do {
        text[sizeof(text) - 1U - count++] = (char)('0' + magnitude % 10U);
        magnitude /= 10U;
    } while (magnitude != 0);
    if (value < 0) text[sizeof(text) - 1U - count++] = '-';
    (void)open400i_write(text + sizeof(text) - count, count);
}

static void expect(const char *label, long result, long wanted)
{
    write_text(label);
    write_text(": ");
    write_number(result);
    write_text("\n");
    if (result != wanted) ok = 0;
}

/* Prints a record without its trailing blanks. */
static void show(const char *label, const char *record, long length)
{
    while (length > 0 && record[length - 1] == ' ') --length;
    write_text(label);
    write_text(" [");
    (void)open400i_write(record, (uint64_t)length);
    write_text("]\n");
}

int main(void)
{
    static const char file[] = "DEMO/ITEM";
    static const char unkeyed[] = "DEMO/PLAIN";
    static char record[OPEN400I_RECORD_MAX_LENGTH];
    static char long_data[OPEN400I_RECORD_MAX_LENGTH];
#define FILE_ARGS file, sizeof(file) - 1U

    long rrn = open400i_record_read_key(FILE_ARGS, "A001", 4, record, sizeof(record));
    expect("key A001 is record", rrn, 2);
    show("key A001", record, 20);
    long length = open400i_record_read(FILE_ARGS, 1, record, sizeof(record));
    expect("record 1 length", length, 20);
    show("record 1", record, length);
    expect("add C003", open400i_record_add(FILE_ARGS, "C003 chain", 10), 3);
    rrn = open400i_record_read_key(FILE_ARGS, "C003", 4, record, sizeof(record));
    expect("key C003 is record", rrn, 3);
    show("key C003", record, 20);
    expect("duplicate A001", open400i_record_add(FILE_ARGS, "A001 again", 10), -17);
    expect("unknown key", open400i_record_read_key(FILE_ARGS, "Z9", 2, record, sizeof(record)), -61);
    expect("missing record 99", open400i_record_read(FILE_ARGS, 99, record, sizeof(record)), -61);
    expect("short buffer", open400i_record_read(FILE_ARGS, 1, record, 5), -75);
    expect("key on unkeyed file",
           open400i_record_read_key(unkeyed, sizeof(unkeyed) - 1U, "A", 1, record, sizeof(record)),
           -22);
    for (unsigned i = 0; i < 21U; ++i) long_data[i] = 'L';
    expect("too long", open400i_record_add(FILE_ARGS, long_data, 21), -90);

    /* Key order: from the start, then after each key found. */
    static char key[4];
    long key_length = 0;
    long order = 0;
    for (;;) {
        rrn = open400i_record_read_next(FILE_ARGS, key, (uint64_t)key_length,
                                        record, sizeof(record));
        if (rrn < 0) break;
        write_text("next: RRN ");
        write_number(rrn);
        show("", record, 20);
        order = order * 10 + rrn;
        for (unsigned i = 0; i < 4U; ++i) key[i] = record[i];
        key_length = 4;
    }
    expect("key order (RRNs)", order, 213);
    expect("after the last key", rrn, -61);
    expect("update record 1", open400i_record_update(FILE_ARGS, 1, "B002 bolts v2", 13), 0);
    expect("update to a used key", open400i_record_update(FILE_ARGS, 1, "A001 clash", 10), -17);
    expect("update record 99", open400i_record_update(FILE_ARGS, 99, "Q", 1), -61);
    expect("delete record 3", open400i_record_delete(FILE_ARGS, 3), 0);
    expect("delete record 3 again", open400i_record_delete(FILE_ARGS, 3), -61);
    expect("next on unkeyed file",
           open400i_record_read_next(unkeyed, sizeof(unkeyed) - 1U, key, 0, record, sizeof(record)),
           -22);
    write_text(ok ? "Record I/O program OK\n" : "Record I/O program FAILED\n");
    return ok ? 0 : 3;
}
