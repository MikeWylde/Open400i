/*
 * Keyed receives on the data queue DEMO/KEYS (KEYLEN(3)) with
 * open400i_dtaq_receive_key(): takes the oldest "BBB" entry, then the
 * oldest entry with a key above "BBB", checks that a missing key gives -61
 * and a key longer than KEYLEN gives -22, then takes what is left with a
 * plain receive. Prints each entry as "keyed got: text".
 * Exits 0 when every result was as expected, 3 otherwise.
 */
#include "open400i_abi.h"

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

static long take(const char *key, uint64_t key_length, uint64_t order)
{
    static const char queue[] = "DEMO/KEYS";
    static char entry[OPEN400I_DATA_QUEUE_MAX_ENTRY];
    long result = open400i_dtaq_receive_key(queue, sizeof(queue) - 1U, entry,
                                            sizeof(entry), key, key_length, order);
    if (result >= 0) {
        write_text("keyed got: ");
        (void)open400i_write(entry, (uint64_t)result);
        write_text("\n");
    } else {
        write_text("keyed result: ");
        write_number(result);
        write_text("\n");
    }
    return result;
}

int main(void)
{
    int ok = 1;
    if (take("BBB", 3U, OPEN400I_DTAQ_KEY_EQ) < 0) ok = 0;
    if (take("BBB", 3U, OPEN400I_DTAQ_KEY_GT) < 0) ok = 0;
    if (take("ZZZ", 3U, OPEN400I_DTAQ_KEY_EQ) != -61) ok = 0;
    if (take("BBBB", 4U, OPEN400I_DTAQ_KEY_EQ) != -22) ok = 0;
    if (take("BBB", 3U, 9U) != -22) ok = 0;
    long rest = 0;
    while (take("", 0U, 0U) >= 0) ++rest;
    if (rest != 2) ok = 0;
    write_text(ok ? "Keyed data queue OK\n" : "Keyed data queue FAILED\n");
    return ok ? 0 : 3;
}
