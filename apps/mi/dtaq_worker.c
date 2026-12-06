/*
 * Works through the data queue DEMO/WORK with the data-queue syscalls:
 * checks that a too-short buffer leaves the oldest entry in place, receives
 * every entry ("worker got: text"), stops at the empty-queue result, then
 * sends "worker done N" back to the same queue. Also checks that an entry
 * longer than the queue's MAXLEN and a missing queue are refused.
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

int main(void)
{
    static const char queue[] = "DEMO/WORK";
    static char entry[OPEN400I_DATA_QUEUE_MAX_ENTRY];
    static char too_long[OPEN400I_DATA_QUEUE_MAX_ENTRY + 1U];
    int ok = 1;

    long result = open400i_dtaq_receive(queue, sizeof(queue) - 1U, entry, 2);
    write_text("short buffer: ");
    write_number(result);
    write_text("\n");
    if (result != -75) ok = 0;

    long received = 0;
    for (;;) {
        result = open400i_dtaq_receive(queue, sizeof(queue) - 1U, entry, sizeof(entry));
        if (result < 0) break;
        write_text("worker got: ");
        (void)open400i_write(entry, (uint64_t)result);
        write_text("\n");
        ++received;
    }
    write_text("receive ended with ");
    write_number(result);
    write_text(" after ");
    write_number(received);
    write_text(" entries\n");
    if (result != -11 || received == 0) ok = 0;

    /* Initialised, writable .data (its own page since 2026-12-06). */
    static char done[] = "worker done 0";
    done[sizeof(done) - 2U] = (char)('0' + received % 10);
    result = open400i_dtaq_send(queue, sizeof(queue) - 1U, done, sizeof(done) - 1U);
    write_text("sent; waiting now: ");
    write_number(result);
    write_text("\n");
    if (result != 1) ok = 0;

    for (unsigned i = 0; i < sizeof(too_long); ++i) too_long[i] = 'x';
    result = open400i_dtaq_send(queue, sizeof(queue) - 1U, too_long, 21);
    write_text("too long: ");
    write_number(result);
    write_text("\n");
    if (result != -90) ok = 0;

    static const char missing[] = "DEMO/NONE";
    result = open400i_dtaq_receive(missing, sizeof(missing) - 1U, entry, sizeof(entry));
    write_text("missing queue: ");
    write_number(result);
    write_text("\n");
    if (result != -2) ok = 0;

    write_text(ok ? "Data queue worker OK\n" : "Data queue worker FAILED\n");
    return ok ? 0 : 3;
}
