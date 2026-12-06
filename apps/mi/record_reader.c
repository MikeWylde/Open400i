/*
 * Reads the record file DEMO/CUST through the ordinary object syscall and
 * prints each live record as "RRN n: text" (trailing blanks removed), then
 * the count. This shows that record files are plain objects a program can
 * parse itself; the layout is in docs/storage-formats.md ("Record file").
 * Exits 0, or 1 when the object is missing, unreadable, or not a valid file.
 */
#include "open400i_abi.h"

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void write_text(const char *text)
{
    uint64_t length = 0;
    while (text[length] != '\0') ++length;
    (void)open400i_write(text, length);
}

static void write_u32(uint32_t value)
{
    char digits[10];
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0);
    char text[11];
    for (unsigned i = 0; i < count; ++i) text[i] = digits[count - 1U - i];
    text[count] = '\0';
    write_text(text);
}

int main(void)
{
    static const char name[] = "DEMO/CUST";
    static const char magic[] = "O4PF0001";
    static uint8_t file[OPEN400I_OBJECT_MAX_BYTES];
    long size = open400i_object_get(name, sizeof(name) - 1U, file, sizeof(file));
    if (size < 20) {
        write_text("Record file DEMO/CUST not readable\n");
        return 1;
    }
    for (unsigned i = 0; i < 8U; ++i) {
        if (file[i] != (uint8_t)magic[i]) {
            write_text("DEMO/CUST is not a record file\n");
            return 1;
        }
    }
    uint32_t rcdlen = get_be32(file + 8);
    uint32_t slots = get_be32(file + 12);
    if (rcdlen == 0 || rcdlen > 128U ||
        slots > (OPEN400I_OBJECT_MAX_BYTES - 20U) / (1U + rcdlen) ||
        (unsigned long)size != 16U + slots * (1U + rcdlen) + 4U) {
        write_text("DEMO/CUST is damaged\n");
        return 1;
    }
    uint32_t body = 16U + slots * (1U + rcdlen);
    uint32_t hash = 2166136261U;
    for (uint32_t i = 0; i < body; ++i) {
        hash ^= file[i];
        hash *= 16777619U;
    }
    if (hash != get_be32(file + body)) {
        write_text("DEMO/CUST checksum mismatch\n");
        return 1;
    }
    uint32_t live = 0;
    for (uint32_t rrn = 1; rrn <= slots; ++rrn) {
        const uint8_t *slot = file + 16U + (rrn - 1U) * (1U + rcdlen);
        if (slot[0] != 1U) continue;
        uint32_t used = rcdlen;
        while (used != 0 && slot[used] == ' ') --used;
        write_text("RRN ");
        write_u32(rrn);
        write_text(": ");
        (void)open400i_write(slot + 1, used);
        write_text("\n");
        ++live;
    }
    write_u32(live);
    write_text(" record(s) read by a program\n");
    return 0;
}
