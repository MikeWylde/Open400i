/*
 * A small order-entry screen (2026-12-09) for MI call 32: shows the display
 * file DEMO/ORDSCR (made by CRTOBJ; see check-program-screen) with an item
 * and a quantity to type. Enter checks them and shows the screen again with
 * a message; F3 or F12 ends the program, which then writes the last values
 * it took. Exit status: 0 after F3 or F12, 3 when the call failed.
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

/* The value of NAME in the "NAME=value" lines, copied to out; its length. */
static uint64_t field(const char *lines, uint64_t length, const char *name, char *out,
                      uint64_t capacity)
{
    uint64_t i = 0;
    while (i < length) {
        uint64_t n = 0;
        while (name[n] != '\0' && i + n < length && lines[i + n] == name[n]) ++n;
        int match = name[n] == '\0' && i + n < length && lines[i + n] == '=';
        uint64_t start = i + n + 1U;
        while (i < length && lines[i] != '\n') ++i;
        ++i;
        if (!match) continue;
        uint64_t got = 0;
        for (uint64_t k = start; k < i - 1U && got + 1U < capacity; ++k) out[got++] = lines[k];
        out[got] = '\0';
        return got;
    }
    out[0] = '\0';
    return 0;
}

static uint64_t append(char *lines, uint64_t at, const char *text)
{
    while (*text != '\0') lines[at++] = *text++;
    return at;
}

int main(void)
{
    static const char screen[] = "DEMO/ORDSCR";
    static char item[40], qty[40], message[40] = "Type an item and a quantity.";
    long orders = 0;
    for (;;) {
        static char lines[512];
        uint64_t length = 0;
        length = append(lines, length, "ITEM=");
        length = append(lines, length, item);
        length = append(lines, length, "\nQTY=");
        length = append(lines, length, qty);
        length = append(lines, length, "\nMSG=");
        length = append(lines, length, message);
        length = append(lines, length, "\n");
        long key = open400i_screen(screen, sizeof(screen) - 1U, lines, &length, sizeof(lines));
        if (key < 0) {
            write_text("Screen call failed: ");
            write_number(key);
            write_text("\n");
            open400i_exit(3);
        }
        (void)field(lines, length, "ITEM", item, sizeof(item));
        (void)field(lines, length, "QTY", qty, sizeof(qty));
        if (key == 3 || key == 12) break;
        if (item[0] == '\0' || qty[0] == '\0' || qty[0] == '0') {
            uint64_t n = 0;
            const char *text = "Item and quantity are needed.";
            while (text[n] != '\0') { message[n] = text[n]; ++n; }
            message[n] = '\0';
            continue;
        }
        ++orders;
        uint64_t n = 0;
        const char *text = "Order taken: ";
        while (text[n] != '\0') { message[n] = text[n]; ++n; }
        for (uint64_t k = 0; item[k] != '\0' && n < 30U; ++k) message[n++] = item[k];
        message[n] = '\0';
    }
    write_text("Orders taken: ");
    write_number(orders);
    write_text(", last item ");
    write_text(item);
    write_text(", quantity ");
    write_text(qty);
    write_text("\n");
    open400i_exit(0);
    return 0;
}
