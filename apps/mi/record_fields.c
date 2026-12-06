/*
 * Uses MI call 20 and include/open400i_record.h on DEMO/ITEMS, the file with
 * fields ITEM:A6 QTY:S4 NOTE:A10 KEYFLD(ITEM) that check-record-file
 * creates: prints the layout, reads every record in key order by field,
 * adds 30 to NUT's QTY with an update, and checks the refusals (a number
 * that does not fit, a raw update with text in QTY, a short description
 * buffer, the keyed file DEMO/ITEM without fields, a missing file), and
 * that a call leaves the condition register's cr1-cr7 alone.
 * Exits 0 when every result is as expected, 3 otherwise.
 */
#include "open400i_record.h"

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
    unsigned long magnitude = value < 0 ? 0UL - (unsigned long)value : (unsigned long)value;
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

/* Writes a blank-padded field without its trailing blanks. */
static void write_trimmed(const char *text, uint32_t length)
{
    while (length > 0 && text[length - 1U] == ' ') --length;
    (void)open400i_write(text, length);
}

/*
 * A call may change only cr0 (2026-12-06: the kernel used to hand back its
 * own cr1 and cr5-cr7, which broke compiled loops around calls). Sets every
 * CR field, makes a call, and checks that cr1-cr7 are as they were.
 */
static int condition_register_kept(void)
{
    static const char file[] = "DEMO/ITEMS";
    static unsigned char scratch[OPEN400I_RECORD_DESCRIBE_MAX_BYTES];
    unsigned long after = 0;
    /*
     * All in one asm block, so no compiler register choice is involved. The
     * call is RECORD_DESCRIBE, which runs enough kernel C to use the CR.
     */
    __asm__ volatile("lis 11, 0x0A5A\n\t"
                     "ori 11, 11, 0x5A5A\n\t"
                     "mtcrf 0xFF, 11\n\t"
                     "mr 3, %1\n\t"
                     "li 4, 10\n\t"
                     "mr 5, %2\n\t"
                     "li 6, 136\n\t"
                     "li 0, 20\n\t"          /* OPEN400I_SYS_RECORD_DESCRIBE */
                     "sc\n\t"
                     "mfcr %0"
                     : "=r"(after)
                     : "b"(file), "b"(scratch)
                     : "memory", "r0", "r3", "r4", "r5", "r6", "r7", "r8", "r9",
                       "r10", "r11", "r12", "cr0", "cr1", "cr2", "cr3", "cr4",
                       "cr5", "cr6", "cr7", "ctr", "xer", "lr");
    if ((after & 0x0FFFFFFFUL) == 0x0A5A5A5AUL) return 1;
    write_text("cr after the call: ");
    write_number((long)after);
    write_text("\n");
    return 0;
}

int main(void)
{
    expect("cr kept", condition_register_kept(), 1);
    static const char file[] = "DEMO/ITEMS";
    static unsigned char desc[OPEN400I_RECORD_DESCRIBE_MAX_BYTES];
    static char record[OPEN400I_RECORD_MAX_LENGTH];
    static char key[OPEN400I_RECORD_MAX_LENGTH];
#define FILE_ARGS file, sizeof(file) - 1U

    long count = open400i_record_describe(FILE_ARGS, desc, sizeof(desc));
    expect("fields", count, 3);
    if (count != 3) return 3;
    expect("rcdlen", (long)open400i_record_desc_length(desc), 20);
    for (uint32_t i = 0; i < (uint32_t)count; ++i) {
        const unsigned char *field = open400i_record_desc_field(desc, i);
        write_text("field ");
        write_trimmed((const char *)field, 10U);
        write_text(field[10] == 'S' ? " S" : " A");
        write_number(field[11]);
        write_text(" at ");
        write_number(open400i_desc_u16(field + 12));
        write_text("\n");
    }
    int item = open400i_record_field_find(desc, "item");
    int qty = open400i_record_field_find(desc, "QTY");
    int note = open400i_record_field_find(desc, "note");
    expect("find", item * 100 + qty * 10 + note, 12);
    expect("find missing", open400i_record_field_find(desc, "PRICE"), -1);

    /* Every record in key order, by field; sum the quantities. */
    long total = 0;
    uint32_t key_length = 0;
    long nut = 0;
    for (;;) {
        long rrn = open400i_record_read_next(FILE_ARGS, key, key_length, record, sizeof(record));
        if (rrn < 0) {
            expect("end", rrn, -61);
            break;
        }
        long value = 0;
        static char text[16];
        uint32_t length = open400i_record_get_text(record, desc, (uint32_t)item, text);
        if (open400i_record_get_number(record, desc, (uint32_t)qty, &value) != 0) ok = 0;
        write_text("item ");
        write_trimmed(text, length);
        write_text(" qty ");
        write_number(value);
        length = open400i_record_get_text(record, desc, (uint32_t)note, text);
        write_text(" note ");
        write_trimmed(text, length);
        write_text("\n");
        total += value;
        if (text[0] == 'x') nut = rrn;
        for (key_length = 0; key_length < 6U; ++key_length) key[key_length] = record[key_length];
    }
    expect("total", total, -5);
    expect("nut rrn", nut, 2);

    /* Change NUT: QTY + 30 and a new note, through an ordinary update. */
    long value = 0;
    if (open400i_record_read(FILE_ARGS, (uint64_t)nut, record, sizeof(record)) != 20 ||
        open400i_record_get_number(record, desc, (uint32_t)qty, &value) != 0) ok = 0;
    expect("set too big", open400i_record_set_number(record, desc, (uint32_t)qty, 12345), -90);
    expect("set text too long",
           open400i_record_set_text(record, desc, (uint32_t)note, "much too long", 13U), -90);
    expect("set qty", open400i_record_set_number(record, desc, (uint32_t)qty, value + 30), 0);
    expect("set note", open400i_record_set_text(record, desc, (uint32_t)note, "by mi", 5U), 0);
    expect("update", open400i_record_update(FILE_ARGS, (uint64_t)nut, record, 20), 0);
    if (open400i_record_read(FILE_ARGS, (uint64_t)nut, record, sizeof(record)) != 20 ||
        open400i_record_get_number(record, desc, (uint32_t)qty, &value) != 0) ok = 0;
    expect("qty now", value, 18);
    /* The kernel checks number fields itself. */
    record[6] = 'a';
    record[7] = 'b';
    expect("bad number", open400i_record_update(FILE_ARGS, (uint64_t)nut, record, 20), -22);

    expect("short buffer", open400i_record_describe(FILE_ARGS, desc, 20), -75);
    expect("no fields", open400i_record_describe("DEMO/ITEM", 9, desc, sizeof(desc)), 0);
    expect("keylen plain", (long)open400i_desc_u16(desc + 2), 4);
    expect("missing", open400i_record_describe("DEMO/NONE", 9, desc, sizeof(desc)), -2);
    write_text(ok ? "record fields OK\n" : "record fields FAILED\n");
    return ok ? 0 : 3;
}
