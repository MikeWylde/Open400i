/*
 * Host fuzz test of the 5250 session code (2026-12-11): kernel/tn5250.c
 * is linked with stand-ins for the network calls, and a seeded generator
 * plays the emulator. It sends telnet negotiation, terminal types,
 * answer records (cursor, AID key, changed fields, with IAC doubled),
 * damaged records and random bytes, sometimes drops or replaces the
 * connection, while the kernel side prints ANSI text and asks for console
 * keys, display-file fields, the menu's command line and 27 x 132
 * pictures. Every record the code sends is checked (IAC EOR framing, the
 * length in its header, 5250 buffer addresses on the screen), and so is
 * what comes back to the caller (lengths and texts within their fields).
 * Built with the sanitizers when the host compiler has them. Usage:
 * tn5250-fuzz-test [steps] [seed]; it prints the counts and
 * "tn5250 fuzz OK".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "open400i.h"

static uint64_t rng = 0xD1B54A32D192ED03ULL;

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

static void fail(const char *what)
{
    fprintf(stderr, "tn5250 fuzz FAILED: %s (rng state %016llx)\n", what,
            (unsigned long long)rng);
    exit(1);
}

/* ---- the network, as tn5250.c sees it ---------------------------- */

static int mode = 2;
static uint32_t connections = 1;
static uint32_t polls;        /* in the current call; a long wait ends it */
static uint8_t input[65536];
static uint32_t input_length, input_next;
static uint64_t records_out, bytes_out, wide_records;
static int wide_now; /* the call under way may send a 27 x 132 screen */

void net_poll(void)
{
    if (++polls > 400U) mode = 0; /* the emulator went quiet: hang up */
}

int net_remote_mode(void)
{
    return mode;
}

uint32_t net_remote_connections(void)
{
    return connections;
}

static void add(uint8_t b)
{
    if (input_length < sizeof(input)) input[input_length++] = b;
}

static void add_data(uint8_t b) /* inside a record: IAC doubled */
{
    add(b);
    if (b == 0xFFU) add(0xFFU);
}

static const char *const types[] = {"IBM-3179-2", "IBM-3477-FC", "IBM-3180-2", "X", "",
                                    "IBM-3477-FG-AND-A-VERY-LONG-NAME-THAT-DOES-NOT-FIT"};

static void add_negotiation(void)
{
    static const uint8_t will[] = {0xFF, 0xFB, 25, 0xFF, 0xFB, 0, 0xFF, 0xFB, 24};
    for (uint32_t i = 0; i < sizeof(will); ++i) add(will[i]);
    const char *type = types[below(6)];
    add(0xFF);
    add(0xFA);
    add(24);
    add(0);
    for (uint32_t i = 0; type[i] != '\0'; ++i) add((uint8_t)type[i]);
    if (below(10) == 0) for (uint32_t i = 0; i < 80U; ++i) add((uint8_t)rnd());
    add(0xFF);
    add(0xF0);
    if (below(4) == 0) { /* other options, DO and DONT */
        add(0xFF);
        add((uint8_t)(0xFB + below(4)));
        add((uint8_t)rnd());
    }
}

static void add_answer(void)
{
    uint8_t record[600];
    uint32_t n = 10;
    static const uint8_t aids[] = {0xF1, 0xF1, 0xF1, 0x33, 0x3C, 0x37, 0x38, 0xF4, 0xF5,
                                   0x31, 0x34, 0x35, 0x36, 0x39, 0x3B, 0x00, 0x99};
    record[2] = 0x12;
    record[3] = 0xA0;
    record[4] = 0;
    record[5] = 0;
    record[6] = below(10) == 0 ? (uint8_t)rnd() : 4U;
    record[7] = 0;
    record[8] = 0;
    record[9] = 0;
    record[n++] = (uint8_t)(1U + below(24));
    record[n++] = (uint8_t)(1U + below(80));
    record[n++] = aids[below(sizeof(aids))];
    uint32_t fields = below(5);
    for (uint32_t f = 0; f < fields && n + 100U < sizeof(record); ++f) {
        record[n++] = 0x11;
        record[n++] = (uint8_t)(below(3) == 0 ? rnd() : 1U + below(24));
        record[n++] = (uint8_t)(below(3) == 0 ? rnd() : 1U + below(81));
        uint32_t length = below(below(5) == 0 ? 95 : 30);
        for (uint32_t i = 0; i < length; ++i)
            record[n++] = below(4) == 0 ? (uint8_t)rnd() : (uint8_t)(0xC1U + below(9));
    }
    record[0] = (uint8_t)(n >> 8);
    record[1] = (uint8_t)n;
    uint32_t cut = below(12) == 0 ? below(n) : n; /* sometimes a short record */
    if (below(12) == 0) record[below(cut + 1U) % n] ^= (uint8_t)(1U << below(8));
    for (uint32_t i = 0; i < cut; ++i) add_data(record[i]);
    add(0xFF);
    add(0xEF); /* EOR */
}

/* More input whenever the code has read everything. */
static void refill(void)
{
    input_length = input_next = 0;
    uint32_t r = below(20);
    if (r == 0) {
        for (uint32_t i = below(300); i > 0; --i) add((uint8_t)rnd());
    } else if (r == 1) {
        add_negotiation();
    } else if (r == 2) { /* an unfinished subnegotiation, or a lone IAC */
        add(0xFF);
        add(below(2) ? 0xFAU : (uint8_t)rnd());
        for (uint32_t i = below(100); i > 0; --i) add((uint8_t)rnd());
    } else if (r == 3) {
        for (uint32_t i = below(6000); i > 0; --i) add(0x40); /* longer than a record */
        add(0xFF);
        add(0xEF);
    } else {
        add_answer();
    }
}

int net_remote_recv_raw(uint8_t *byte)
{
    if (mode != 2) return 0;
    if (input_next == input_length) {
        if (below(3) == 0) return 0;
        refill();
        if (input_length == 0) return 0;
    }
    *byte = input[input_next++];
    return 1;
}

/* What the code sends: telnet commands, or records ending in IAC EOR. */
void net_remote_send_raw(const char *raw, uint64_t length)
{
    const uint8_t *bytes = (const uint8_t *)raw;
    bytes_out += length;
    if (length == 0) fail("empty send");
    if (bytes[0] == 0xFFU && (length == 3U || length == 6U)) return; /* telnet */
    if (length < 12U || bytes[length - 2U] != 0xFFU || bytes[length - 1U] != 0xEFU)
        fail("record not ended by IAC EOR");
    static uint8_t plain[16384];
    uint32_t n = 0;
    for (uint64_t i = 0; i + 2U < length; ++i) {
        if (bytes[i] == 0xFFU) {
            if (bytes[i + 1U] != 0xFFU) fail("lone IAC inside a record");
            ++i;
        }
        if (n >= sizeof(plain)) fail("record too long");
        plain[n++] = bytes[i];
    }
    if (((uint32_t)plain[0] << 8 | plain[1]) != n) fail("record length header is wrong");
    if (plain[2] != 0x12 || plain[3] != 0xA0) fail("record type is wrong");
    ++records_out;
    /* Write To Display orders: buffer addresses must be on the screen. */
    int wide = plain[11] == 0x20;
    if (wide) {
        if (!wide_now) fail("27 x 132 screen sent outside tn5250_wide_blocks");
        ++wide_records;
    }
    uint32_t rows = wide ? 27U : 24U, cols = wide ? 132U : 80U;
    uint32_t at = wide ? 17U : 16U;
    while (at + 4U <= n) {
        uint8_t b = plain[at];
        if (b == 0x04 && plain[at + 1U] == 0x52) break; /* Read MDT Fields */
        if (b == 0x11 || b == 0x13) {
            if (plain[at + 1U] < 1U || plain[at + 1U] > rows || plain[at + 2U] < 1U ||
                plain[at + 2U] > cols)
{ fprintf(stderr, "order %02x row %u col %u\n", b, plain[at + 1U], plain[at + 2U]); fail("buffer address off the screen"); }
            at += 3U;
        } else if (b == 0x1D) {
            at += 6U; /* SF, FFW (2), attribute, length (2) */
        } else {
            ++at;
        }
    }
}

/* ---- the kernel side ---------------------------------------------- */

static void ansi_output(void)
{
    char text[400];
    uint32_t n = 0;
    uint32_t parts = 1U + below(12);
    for (uint32_t p = 0; p < parts && n + 40U < sizeof(text); ++p) {
        uint32_t r = below(10);
        if (r < 4) {
            uint32_t length = below(30);
            for (uint32_t i = 0; i < length; ++i) text[n++] = (char)(0x20 + below(95));
        } else if (r == 4) {
            n += (uint32_t)snprintf(text + n, 40, "\x1b[%u;%uH", below(30), below(100));
        } else if (r == 5) {
            static const char *const codes[] = {"\x1b[2J", "\x1b[K", "\x1b[2K", "\x1b[0m",
                                                "\x1b[1;4;7;31;41;99m", "\x1b[?25h", "\x1b[A",
                                                "\x1b[B", "\x1b[C", "\x1b[D", "\x1b[123456789;1;2;3;4;5H"};
            const char *c = codes[below(11)];
            while (*c) text[n++] = *c++;
        } else if (r == 6) {
            text[n++] = '\n';
        } else if (r == 7) {
            text[n++] = below(2) ? '\r' : '\b';
        } else {
            for (uint32_t i = below(20); i > 0; --i) text[n++] = (char)rnd();
        }
    }
    tn5250_output(text, n);
}

int main(int argc, char **argv)
{
    uint32_t steps = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 100000U;
    if (argc > 2) rng = strtoull(argv[2], NULL, 0) | 1U;
    uint64_t keys = 0, field_reads = 0, field_enters = 0, line_reads = 0, pictures = 0;
    for (uint32_t step = 0; step < steps; ++step) {
        polls = 0;
        if (mode != 2 && below(3) == 0) {
            mode = 2;
            ++connections;
            input_length = input_next = 0;
            add_negotiation();
        } else if (below(400) == 0) {
            ++connections; /* a new emulator replaced the old one */
        }
        uint32_t action = below(10);
        if (action < 3) {
            ansi_output();
        } else if (action < 6) {
            uint8_t byte;
            tn5250_hint_masked((int)below(2));
            for (uint32_t i = 0; i < 20U && polls < 400U; ++i)
                if (tn5250_input_char(&byte)) {
                    ++keys;
                    if (byte != '\r' && (byte < 0x20 || byte > 0x7E))
                        fail("console key is not printable text");
                }
        } else if (action < 8) {
            uint32_t rows[24], cols[24], widths[24], lengths[24], count = below(26);
            static char texts[24][40];
            for (uint32_t f = 0; f < count && f < 24U; ++f) {
                rows[f] = 1U + below(24);
                widths[f] = 1U + below(32);
                cols[f] = 1U + below(80U - widths[f] + 1U);
                lengths[f] = below(widths[f] + 1U);
                for (uint32_t i = 0; i < 40U; ++i) texts[f][i] = (char)('A' + below(26));
            }
            tn5250_extra_keys((int)below(2));
            tn5250_hide_fields(rnd());
            int read = tn5250_read_fields(rows, cols, widths, texts, lengths, count);
            tn5250_extra_keys(0);
            ++field_reads;
            if (read == 0) ++field_enters;
            if (read != 0 && read != -1 && read != -3 && read != -5 && read != -6 && read != -7 &&
                read != -8 && read != -11 && read != -12) fail("unexpected field read result");
            for (uint32_t f = 0; f < count && f < 24U; ++f)
                if (lengths[f] > widths[f]) fail("field length beyond its width");
        } else if (action == 8) {
            char line[80];
            uint32_t width = 1U + below(79), length = below(width + 1U);
            memset(line, 'x', sizeof(line));
            tn5250_prompt_key((int)below(2));
            int read = tn5250_read_line(1U + below(24), 1U + below(80), width, line, &length);
            tn5250_prompt_key(0);
            ++line_reads;
            if (read > 0 || read < -12) fail("unexpected line read result");
            if (length > width) fail("line length beyond its width");
        } else {
            static uint8_t light[40 * 40];
            for (uint32_t i = 0; i < sizeof(light); ++i) light[i] = (uint8_t)below(2);
            static const char *const texts[] = {"Scan me", "", "A text long enough to run off the right edge of a wide screen, and then some more"};
            wide_now = 1;
            int read = tn5250_wide_blocks(light, 1U + below(30), 40U, texts, below(4));
            wide_now = 0;
            if (read == 0) ++pictures;
        }
    }
    uint32_t screens, records;
    const char *type;
    tn5250_counts(&screens, &records, &type);
    printf("steps %u, screens %u, records in %u, records out %llu (wide %llu), keys %llu, "
           "field reads %llu (Enter %llu), line reads %llu, pictures %llu\n",
           steps, screens, records, (unsigned long long)records_out,
           (unsigned long long)wide_records, (unsigned long long)keys,
           (unsigned long long)field_reads, (unsigned long long)field_enters,
           (unsigned long long)line_reads, (unsigned long long)pictures);
    if (keys == 0 || field_enters == 0 || pictures == 0 || wide_records == 0)
        fail("the generator never reached keys, an Enter, or a picture");
    printf("tn5250 fuzz OK\n");
    return 0;
}
