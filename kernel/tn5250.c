/*
 * 5250 terminal sessions (2026-12-06): TCP port 5250 speaks the Telnet
 * 5250 interface (the RFC 1205 framing that 5250 emulators such as tn5250
 * and tn5250j use), so an emulator can sign on, run commands and fill in
 * display files.
 *
 * The console stays one text stream: everything it prints also goes
 * through a small ANSI screen model here (24 x 80 characters with
 * attributes; cursor moves, clears and SGR bold/reverse/underline are
 * understood, and so are the colors 31-37 (text) and 41-47 (reverse
 * blocks of that color), which become 5250 color attributes; LF scrolls). Whenever the console waits for input and the
 * emulator is connected, this screen is sent as a 5250 Write To Display
 * with one input field where the console's cursor is (non-display for
 * passwords), followed by Read MDT Fields. The emulator's answer (cursor,
 * AID key, changed fields) becomes typed keys: the field's text and Enter.
 * Display files read through tn5250_read_fields() get all their input
 * fields on one 5250 screen at once, and the AID key (Enter, F3, F7, F8,
 * F12, Page Up / Page Down) comes back as such.
 *
 * Telnet: the server asks for the terminal type (DO TERMINAL-TYPE, then
 * SB SEND) and then for binary mode and end-of-record both ways; records
 * are a 10-byte header (length, 12A0, 0000, 04, flags, 00, opcode) plus
 * 5250 data, ending in IAC EOR, with IAC doubled inside. Text is EBCDIC
 * code page 37 (printable ASCII only; other bytes become blanks).
 *
 * Unlike IBM i there is no device description, no NEW-ENVIRON device name
 * or auto sign-on, no 5250 query, no 27 x 132 mode, no subfile or keyboard
 * shift checks in the emulator (fields are plain alphanumeric; the kernel
 * checks numbers), no help, no system request, no message line handling
 * beyond the text the console prints, and no encryption (telnet only).
 */
#include "open400i.h"

#define IAC 0xFFU
#define DONT 0xFEU
#define DO_ 0xFDU
#define WONT 0xFCU
#define WILL 0xFBU
#define SB 0xFAU
#define SE 0xF0U
#define EOR 0xEFU
#define OPT_BINARY 0U
#define OPT_TERMINAL_TYPE 24U
#define OPT_EOR 25U

#define ROWS 24U
#define COLS 80U
#define RECORD_BYTES 4096U
#define MAX_FIELDS 24U

/* EBCDIC (CCSID 37) for ASCII 0x20-0x7E. */
static const uint8_t to_ebcdic[95] = {
    0x40, 0x5A, 0x7F, 0x7B, 0x5B, 0x6C, 0x50, 0x7D, 0x4D, 0x5D, 0x5C, 0x4E, 0x6B, 0x60, 0x4B, 0x61,
    0xF0, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0x7A, 0x5E, 0x4C, 0x7E, 0x6E, 0x6F,
    0x7C, 0xC1, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xD1, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6,
    0xD7, 0xD8, 0xD9, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xBA, 0xE0, 0xBB, 0xB0, 0x6D,
    0x79, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96,
    0x97, 0x98, 0x99, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xC0, 0x4F, 0xD0, 0xA1,
};

static uint8_t ebcdic(char c)
{
    return c >= 0x20 && c <= 0x7E ? to_ebcdic[c - 0x20] : 0x40U;
}

static char ascii(uint8_t e)
{
    for (uint32_t i = 0; i < 95U; ++i)
        if (to_ebcdic[i] == e) return (char)(0x20 + i);
    return ' ';
}

/* ---- the screen model -------------------------------------------- */

static char cells[ROWS][COLS];
static uint8_t cell_attr[ROWS][COLS]; /* 0, or SGR 1 / 4 / 7 / 31-37 / 41-47 */
static uint32_t cursor_row, cursor_col;   /* from 0 */
static uint8_t current_attr;
static uint32_t escape_state;             /* 0 text, 1 after ESC, 2 in CSI */
static uint32_t escape_params[4];
static uint32_t escape_count;
static int model_ready;

static void clear_row(uint32_t row)
{
    for (uint32_t c = 0; c < COLS; ++c) {
        cells[row][c] = ' ';
        cell_attr[row][c] = 0;
    }
}

static void model_reset(void)
{
    for (uint32_t r = 0; r < ROWS; ++r) clear_row(r);
    cursor_row = cursor_col = 0;
    current_attr = 0;
    escape_state = 0;
    model_ready = 1;
}

static void line_feed(void)
{
    if (cursor_row + 1U < ROWS) {
        ++cursor_row;
        return;
    }
    for (uint32_t r = 1; r < ROWS; ++r)
        for (uint32_t c = 0; c < COLS; ++c) {
            cells[r - 1U][c] = cells[r][c];
            cell_attr[r - 1U][c] = cell_attr[r][c];
        }
    clear_row(ROWS - 1U);
}

static void csi_final(char final)
{
    uint32_t p0 = escape_count > 0 ? escape_params[0] : 0;
    if (final == 'H' || final == 'f') {
        uint32_t row = p0 == 0 ? 1U : p0;
        uint32_t col = escape_count > 1 && escape_params[1] != 0 ? escape_params[1] : 1U;
        cursor_row = row > ROWS ? ROWS - 1U : row - 1U;
        cursor_col = col > COLS ? COLS - 1U : col - 1U;
    } else if (final == 'J') {
        if (p0 == 2U) for (uint32_t r = 0; r < ROWS; ++r) clear_row(r);
    } else if (final == 'K') {
        uint32_t from = p0 == 2U ? 0 : cursor_col;
        for (uint32_t c = from; c < COLS; ++c) {
            cells[cursor_row][c] = ' ';
            cell_attr[cursor_row][c] = 0;
        }
    } else if (final == 'm') {
        if (escape_count == 0) current_attr = 0;
        for (uint32_t i = 0; i < escape_count; ++i) {
            uint32_t p = escape_params[i];
            if (p == 0 || p == 24U || p == 22U || p == 27U || p == 39U || p == 49U) current_attr = 0;
            else if (p == 1U || p == 4U || p == 7U || (p >= 31U && p <= 37U) || (p >= 41U && p <= 47U))
                current_attr = (uint8_t)p;
        }
    } else if (final == 'A' && cursor_row > 0) {
        --cursor_row;
    } else if (final == 'B' && cursor_row + 1U < ROWS) {
        ++cursor_row;
    } else if (final == 'C' && cursor_col + 1U < COLS) {
        ++cursor_col;
    } else if (final == 'D' && cursor_col > 0) {
        --cursor_col;
    }
}

/* Console output: updates the screen model. */
/* While a separate session runs (2026-12-14), the 5250 screen follows the
 * main console only: these calls do nothing and tn5250_active() is 0. */
static int tn5250_suspended;

void tn5250_suspend(int on)
{
    tn5250_suspended = on;
}

void tn5250_output(const char *bytes, uint64_t length)
{
    if (tn5250_suspended) return;
    if (!model_ready) model_reset();
    for (uint64_t i = 0; i < length; ++i) {
        char c = bytes[i];
        if (escape_state == 1U) {
            if (c == '[') {
                escape_state = 2;
                escape_count = 0;
                escape_params[0] = 0;
            } else {
                escape_state = 0;
            }
            continue;
        }
        if (escape_state == 2U) {
            if (c >= '0' && c <= '9') {
                if (escape_count == 0) escape_count = 1;
                if (escape_count <= 4U)
                    escape_params[escape_count - 1U] =
                        escape_params[escape_count - 1U] * 10U + (uint32_t)(c - '0');
            } else if (c == ';') {
                if (escape_count == 0) escape_count = 1;
                if (escape_count < 4U) escape_params[escape_count++] = 0;
            } else if (c == '?') {
                /* private mode (cursor shown): ignored */
            } else {
                if (c != 'h' && c != 'l') csi_final(c);
                escape_state = 0;
            }
            continue;
        }
        if (c == 27) {
            escape_state = 1;
        } else if (c == '\n') {
            cursor_col = 0;
            line_feed();
        } else if (c == '\r') {
            cursor_col = 0;
        } else if (c == '\b') {
            if (cursor_col > 0) --cursor_col;
        } else if (c >= 0x20 && c <= 0x7E) {
            if (cursor_col >= COLS) {
                cursor_col = 0;
                line_feed();
            }
            cells[cursor_row][cursor_col] = c;
            cell_attr[cursor_row][cursor_col] = current_attr;
            ++cursor_col;
        }
    }
}

/* ---- telnet and records ------------------------------------------ */

enum { T_DATA, T_IAC, T_OPTION, T_SB, T_SB_IAC };

static uint32_t session_seen;      /* net_remote_connections() at our start */
static int session_active;
static int negotiated;
static uint32_t telnet_state;
static uint8_t telnet_command;
static uint8_t sb_buffer[64];
static uint32_t sb_length;
static int client_will_eor, client_will_binary;
static char terminal_type[24];
static uint8_t record[RECORD_BYTES];
static uint32_t record_length;
static int record_ready;
static uint32_t screens_sent, records_received;

static int message_light; /* the emulator's message-waiting indicator */

void tn5250_set_message_light(int on)
{
    if (tn5250_suspended) return;
    message_light = on;
}

static void send_bytes(const uint8_t *bytes, uint32_t length)
{
    net_remote_send_raw((const char *)bytes, length);
}

static void send_command(uint8_t command, uint8_t option)
{
    uint8_t b[3] = {IAC, command, option};
    send_bytes(b, 3);
}

static void session_start(void)
{
    session_active = 1;
    negotiated = 0;
    telnet_state = T_DATA;
    client_will_eor = client_will_binary = 0;
    terminal_type[0] = '\0';
    record_length = 0;
    record_ready = 0;
    send_command(DO_, OPT_TERMINAL_TYPE);
}

static void subnegotiation(void)
{
    if (sb_length >= 2U && sb_buffer[0] == OPT_TERMINAL_TYPE && sb_buffer[1] == 0U) {
        uint32_t n = 0;
        for (uint32_t i = 2; i < sb_length && n + 1U < sizeof(terminal_type); ++i)
            terminal_type[n++] = (char)sb_buffer[i];
        terminal_type[n] = '\0';
        send_command(DO_, OPT_EOR);
        send_command(WILL, OPT_EOR);
        send_command(DO_, OPT_BINARY);
        send_command(WILL, OPT_BINARY);
    }
}

static void option(uint8_t command, uint8_t opt)
{
    if (command == WILL) {
        if (opt == OPT_TERMINAL_TYPE) {
            uint8_t b[6] = {IAC, SB, OPT_TERMINAL_TYPE, 1U, IAC, SE};
            send_bytes(b, 6);
        } else if (opt == OPT_EOR) {
            client_will_eor = 1;
        } else if (opt == OPT_BINARY) {
            client_will_binary = 1;
        } else {
            send_command(DONT, opt);
        }
    } else if (command == DO_) {
        if (opt != OPT_EOR && opt != OPT_BINARY) send_command(WONT, opt);
    }
    if (client_will_eor && client_will_binary) negotiated = 1;
}

static void receive(uint8_t byte)
{
    switch (telnet_state) {
    case T_DATA:
        if (byte == IAC) telnet_state = T_IAC;
        else if (record_length < RECORD_BYTES) record[record_length++] = byte;
        return;
    case T_IAC:
        telnet_state = T_DATA;
        if (byte == IAC) {
            if (record_length < RECORD_BYTES) record[record_length++] = IAC;
        } else if (byte == EOR) {
            record_ready = 1;
        } else if (byte == WILL || byte == WONT || byte == DO_ || byte == DONT) {
            telnet_command = byte;
            telnet_state = T_OPTION;
        } else if (byte == SB) {
            sb_length = 0;
            telnet_state = T_SB;
        }
        return;
    case T_OPTION:
        telnet_state = T_DATA;
        option(telnet_command, byte);
        return;
    case T_SB:
        if (byte == IAC) telnet_state = T_SB_IAC;
        else if (sb_length < sizeof(sb_buffer)) sb_buffer[sb_length++] = byte;
        return;
    default: /* T_SB_IAC */
        if (byte == SE) {
            telnet_state = T_DATA;
            subnegotiation();
        } else {
            if (sb_length < sizeof(sb_buffer)) sb_buffer[sb_length++] = byte;
            telnet_state = T_SB;
        }
        return;
    }
}

/* Reads what arrived; 1 while the session is still connected. */
static int poll_session(void)
{
    net_poll();
    if (net_remote_mode() != 2) {
        session_active = 0;
        return 0;
    }
    if (!session_active || net_remote_connections() != session_seen) {
        session_seen = net_remote_connections();
        session_start();
    }
    uint8_t byte;
    while (!record_ready && net_remote_recv_raw(&byte)) receive(byte);
    return 1;
}

/* ---- building a screen ------------------------------------------- */

static uint8_t out[RECORD_BYTES * 2U];
static uint32_t out_length;

static void put(uint8_t b)
{
    if (out_length < sizeof(out)) out[out_length++] = b;
}

struct field {
    uint32_t row, col, width; /* from 1 */
    int hidden;
    const char *text;
    uint32_t length;
};

static struct field fields[MAX_FIELDS];
static uint32_t field_count;

/*
 * 5250 attribute bytes on a color display: 0x20 green, 0x22 white, 0x28
 * red, 0x30 turquoise, 0x32 yellow, 0x38 pink, 0x3A blue; +1 is reverse
 * image, +4 underline. Turquoise reverse uses the underlined form 0x35,
 * which has no column separators; yellow reverse (0x33) keeps them.
 */
static uint8_t attribute_for(uint8_t sgr)
{
    static const uint8_t text[7] = {0x28U, 0x20U, 0x32U, 0x3AU, 0x38U, 0x30U, 0x22U};
    static const uint8_t block[7] = {0x29U, 0x21U, 0x33U, 0x3BU, 0x39U, 0x35U, 0x23U};
    if (sgr >= 31U && sgr <= 37U) return text[sgr - 31U];
    if (sgr >= 41U && sgr <= 47U) return block[sgr - 41U];
    return sgr == 1U ? 0x22U : sgr == 7U ? 0x21U : sgr == 4U ? 0x24U : 0x20U;
}

/* Attributes under which a blank cell is still seen (reverse, underline). */
static int attribute_shows_blanks(uint8_t sgr)
{
    return sgr == 4U || sgr == 7U || (sgr >= 41U && sgr <= 47U);
}

static void sba(uint32_t row, uint32_t col)
{
    put(0x11);
    put((uint8_t)row);
    put((uint8_t)col);
}

/* Ends a screen with Read MDT Fields, frames it and sends it. */
static void finish_screen(void)
{
    put(0x04);
    put(0x52); /* read MDT fields */
    put(0x00);
    put(0x00);
    uint32_t length = out_length;
    out[0] = (uint8_t)(length >> 8);
    out[1] = (uint8_t)length;
    out[2] = 0x12;
    out[3] = 0xA0;
    out[4] = 0;
    out[5] = 0;
    out[6] = 0x04;
    out[7] = 0;
    out[8] = 0;
    out[9] = 0x03; /* put/get */
    /* IAC doubling, then IAC EOR. */
    static uint8_t wire[RECORD_BYTES * 4U];
    uint32_t n = 0;
    for (uint32_t i = 0; i < length && n + 4U < sizeof(wire); ++i) {
        wire[n++] = out[i];
        if (out[i] == IAC) wire[n++] = IAC;
    }
    wire[n++] = IAC;
    wire[n++] = EOR;
    send_bytes(wire, n);
    ++screens_sent;
}

/* Sends the model plus the input fields, then Read MDT Fields. */
static void send_screen(void)
{
    out_length = 10;
    put(0x04);
    put(0x40); /* clear unit */
    put(0x04);
    put(0x11); /* write to display */
    put(0x00); /* CC1: no reset */
    /* CC2: unlock the keyboard (and show the cursor); 0x01 / 0x02 turn the
     * emulator's message-waiting light on / off. */
    put(message_light ? 0x09U : 0x0AU);
    for (uint32_t r = 0; r < ROWS; ++r) {
        uint32_t last = COLS;
        while (last > 0 && cells[r][last - 1U] == ' ' && cell_attr[r][last - 1U] == 0) --last;
        if (last == 0) continue;
        sba(r + 1U, 1U);
        uint8_t shown = 0;
        for (uint32_t c = 0; c < last; ++c) {
            /* A 5250 attribute takes a position: a blank that is not
             * itself seen carries the change (to the next cell's attribute
             * when that differs, else to its own). */
            uint8_t here = cell_attr[r][c];
            if (cells[r][c] == ' ' && !attribute_shows_blanks(here)) {
                uint8_t target = here;
                if (c + 1U < COLS && cell_attr[r][c + 1U] != here) target = cell_attr[r][c + 1U];
                if (target != shown) {
                    shown = target;
                    put(attribute_for(shown));
                    continue;
                }
            }
            put(ebcdic(cells[r][c]));
        }
        if (shown != 0 && last < COLS) put(0x20);
    }
    for (uint32_t f = 0; f < field_count; ++f) {
        const struct field *field = &fields[f];
        if (field->col > 1U) sba(field->row, field->col - 1U);
        else sba(field->row - 1U, COLS);
        put(0x1D);           /* start of field */
        put(0x40);           /* FFW: input field, alphanumeric */
        put(0x00);
        put(field->hidden ? 0x27U : 0x24U); /* non-display, or underlined */
        put((uint8_t)(field->width >> 8));
        put((uint8_t)field->width);
        for (uint32_t i = 0; i < field->width; ++i)
            put(i < field->length ? ebcdic(field->text[i]) : 0x00U);
        if (field->col + field->width <= COLS) put(0x20); /* end the underline */
    }
    if (field_count != 0) {
        /* Insert cursor after the text, or on the last position of a full
         * field (2026-12-11: it used to go one past, off the screen for a
         * full field ending in column 80; found by tests/tn5250_fuzz.c). */
        uint32_t at = fields[0].length < fields[0].width ? fields[0].length
                      : fields[0].width != 0 ? fields[0].width - 1U : 0U;
        put(0x13);
        put((uint8_t)fields[0].row);
        put((uint8_t)(fields[0].col + at));
    }
    finish_screen();
}

/*
 * Parses the emulator's answer: AID and changed fields. Field text goes to
 * answers[f] / answer_length[f] with changed[f] set. Returns the AID byte,
 * or 0 if the record is not an answer.
 */
static char answers[MAX_FIELDS][COLS + 1U];
static uint32_t answer_length[MAX_FIELDS];
static int changed[MAX_FIELDS];

static uint8_t take_answer(void)
{
    record_ready = 0;
    uint32_t length = record_length;
    record_length = 0;
    ++records_received;
    if (length < 13U || record[2] != 0x12 || record[3] != 0xA0) return 0;
    uint32_t at = 6U + record[6];
    if (at + 3U > length) return 0;
    uint8_t aid = record[at + 2U];
    at += 3U;
    for (uint32_t f = 0; f < field_count; ++f) {
        changed[f] = 0;
        answer_length[f] = 0;
    }
    while (at + 3U <= length && record[at] == 0x11) {
        uint32_t row = record[at + 1U], col = record[at + 2U];
        at += 3U;
        int which = -1;
        for (uint32_t f = 0; f < field_count; ++f)
            if (fields[f].row == row && fields[f].col == col) which = (int)f;
        while (at < length && record[at] != 0x11) {
            if (which >= 0 && answer_length[which] < fields[which].width &&
                record[at] != 0x00)
                answers[which][answer_length[which]++] = ascii(record[at]);
            ++at;
        }
        if (which >= 0) changed[which] = 1;
    }
    return aid;
}

/* ---- console input ----------------------------------------------- */

static char keys[COLS + 4U];
static uint32_t key_count, key_next;
static int awaiting;
static int masked_hint;

/* Queues keys as if typed (the sign-on display hands its fields to the
 * console's line prompts this way). */
void tn5250_push_keys(const char *text, uint32_t length)
{
    key_count = key_next = 0;
    for (uint32_t i = 0; i < length && key_count < sizeof(keys); ++i)
        keys[key_count++] = text[i];
}

int tn5250_hint_masked(int masked)
{
    int previous = masked_hint;
    if (tn5250_suspended) return previous;
    masked_hint = masked;
    return previous;
}

/* One key for the console from the 5250 session, if any (0 otherwise). */
int tn5250_input_char(uint8_t *byte)
{
    if (key_next < key_count) {
        *byte = (uint8_t)keys[key_next++];
        return 1;
    }
    if (!poll_session() || !negotiated) return 0;
    if (!awaiting) {
        if (!model_ready) model_reset();
        uint32_t row = cursor_row + 1U, col = cursor_col + 1U;
        if (col + 8U > COLS) {
            tn5250_output("\n", 1);
            row = cursor_row + 1U;
            col = 1U;
        }
        if (col == 1U && row == 1U) col = 2U;
        fields[0].row = row;
        fields[0].col = col;
        fields[0].width = COLS - col;
        fields[0].hidden = masked_hint;
        fields[0].text = "";
        fields[0].length = 0;
        field_count = 1;
        send_screen();
        awaiting = 1;
        return 0;
    }
    if (!record_ready) return 0;
    uint8_t aid = take_answer();
    if (aid == 0) return 0;
    awaiting = 0;
    if (aid != 0xF1U) return 0; /* only Enter answers a console prompt */
    key_count = key_next = 0;
    uint32_t n = changed[0] ? answer_length[0] : 0;
    while (n > 0 && answers[0][n - 1U] == ' ') --n;
    for (uint32_t i = 0; i < n; ++i) keys[key_count++] = answers[0][i];
    keys[key_count++] = '\r';
    *byte = (uint8_t)keys[key_next++];
    return 1;
}

/*
 * Display files (kernel.c, SNDRCVF): every input field at once. Each
 * entry's text and length are the current value and receive the new one
 * when the operator changed the field. Returns 0 Enter, -3 F3, -7 F7 or
 * Page Up, -8 F8 or Page Down, -12 F12, and -3 when the session ends.
 */
/* Fields of the next tn5250_read_fields() call that are non-display. */
static uint32_t hidden_mask;
static int extra_keys;   /* F5, F6, F11 end a read (work-with screens) */
static int prompt_keys;  /* F4 ends a read (the menus' command line) */

void tn5250_extra_keys(int on)
{
    extra_keys = on;
}

void tn5250_prompt_key(int on)
{
    prompt_keys = on;
}

void tn5250_hide_fields(uint32_t mask)
{
    hidden_mask = mask;
}

/*
 * One long input field (menus: the command line). text holds width bytes:
 * its first *length are shown and receive the new value. Same results as
 * tn5250_read_fields.
 */
int tn5250_read_line(uint32_t row, uint32_t col, uint32_t width, char *text,
                     uint32_t *length)
{
    if (width > COLS - 1U) width = COLS - 1U;
    if (row == 1U && col == 1U) col = 2U;
    if (col + width > COLS + 1U) width = COLS + 1U - col;
    if (*length > width) *length = width;
    uint32_t connection = net_remote_connections();
    for (;;) {
        fields[0].row = row;
        fields[0].col = col;
        fields[0].width = width;
        fields[0].hidden = 0;
        fields[0].text = text;
        fields[0].length = *length;
        field_count = 1;
        awaiting = 0;
        key_count = key_next = 0;
        while (!negotiated) {
            if (!poll_session()) return -3;
        }
        send_screen();
        uint8_t aid = 0;
        while (aid == 0) {
            if (!poll_session() || net_remote_connections() != connection) return -3;
            if (record_ready) aid = take_answer();
        }
        if (changed[0]) {
            uint32_t n = answer_length[0];
            for (uint32_t i = 0; i < n; ++i) text[i] = answers[0][i];
            while (n > 0 && text[n - 1U] == ' ') --n;
            *length = n;
        }
        if (aid == 0xF1U) return 0;
        if (aid == 0x33U) return -3;
        if (aid == 0x3CU) return -12;
        if (aid == 0x37U || aid == 0xF4U) return -7;
        if (aid == 0x38U || aid == 0xF5U) return -8;
        if (prompt_keys && aid == 0x34U) return -4;
        if ((prompt_keys || extra_keys) && aid == 0x31U) return -1;
        if (prompt_keys && aid == 0x39U) return -9;
        if (extra_keys && aid == 0x35U) return -5;
        if (extra_keys && aid == 0x36U) return -6;
        if (extra_keys && aid == 0x3BU) return -11;
    }
}

int tn5250_read_fields(const uint32_t *rows, const uint32_t *cols, const uint32_t *widths,
                       char texts[][40], uint32_t *lengths, uint32_t count)
{
    uint32_t hidden = hidden_mask;
    hidden_mask = 0;
    if (count > MAX_FIELDS) count = MAX_FIELDS;
    uint32_t connection = net_remote_connections();
    for (;;) {
        for (uint32_t f = 0; f < count; ++f) {
            fields[f].row = rows[f];
            fields[f].col = cols[f];
            fields[f].width = widths[f];
            /* A 5250 field needs an attribute position before it. */
            if (rows[f] == 1U && cols[f] == 1U) {
                fields[f].col = 2U;
                if (fields[f].width > COLS - 1U) fields[f].width = COLS - 1U;
            }
            fields[f].hidden = (int)((hidden >> f) & 1U);
            fields[f].text = texts[f];
            fields[f].length = lengths[f];
        }
        field_count = count;
        awaiting = 0;
        key_count = key_next = 0;
        while (!negotiated) {
            if (!poll_session()) return -3;
        }
        send_screen();
        uint8_t aid = 0;
        while (aid == 0) {
            /* A new connection ends the screen as F3 (the console then
             * asks for the password before going on). */
            if (!poll_session() || net_remote_connections() != connection) return -3;
            if (record_ready) aid = take_answer();
        }
        for (uint32_t f = 0; f < count; ++f) {
            if (!changed[f]) continue;
            for (uint32_t i = 0; i < answer_length[f] && i < widths[f] && i < sizeof(texts[f]); ++i)
                texts[f][i] = answers[f][i];
            uint32_t n = answer_length[f];
            while (n > 0 && texts[f][n - 1U] == ' ') --n;
            lengths[f] = n;
        }
        if (aid == 0xF1U) return 0;
        if (aid == 0x33U) return -3;
        if (aid == 0x3CU) return -12;
        if (aid == 0x37U || aid == 0xF4U) return -7;
        if (aid == 0x38U || aid == 0xF5U) return -8;
        if (extra_keys && aid == 0x31U) return -1;
        if (extra_keys && aid == 0x35U) return -5;
        if (extra_keys && aid == 0x36U) return -6;
        if (extra_keys && aid == 0x3BU) return -11;
        /* other keys: show the screen again */
    }
}

/*
 * Pictures on a 27 x 132 screen (2026-12-07), for codes taller than 24
 * rows (QR codes). Only an emulator that named a 27 x 132 terminal type
 * (IBM-3477-FC/FG, IBM-3180-2; tn5250j's 27 x 132 setting) gets one:
 * Clear Unit Alternate switches it to that size, and the next ordinary
 * screen (Clear Unit) switches back. light[y * stride + x] marks the light
 * modules of a size x size square, drawn from row 1, column 2, two
 * reverse-image white blanks per module; a 5250 attribute takes a cell,
 * which here is always a cell of a dark module. texts go in column
 * 2 * size + 6, one every two rows from row 2. Returns 0 after a key, -1
 * if the terminal cannot show it, -3 if the session ended.
 */
int tn5250_wide(void)
{
    const char *t = terminal_type;
    for (uint32_t i = 0; t[i] != '\0'; ++i)
        if ((t[i] == '3' && t[i + 1] == '4' && t[i + 2] == '7' && t[i + 3] == '7') ||
            (t[i] == '3' && t[i + 1] == '1' && t[i + 2] == '8' && t[i + 3] == '0'))
            return 1;
    return 0;
}

int tn5250_wide_blocks(const uint8_t *light, uint32_t size, uint32_t stride,
                       const char *const *texts, uint32_t text_count)
{
    if (!tn5250_wide() || size > 27U || 2U * size + 6U > 132U) return -1;
    uint32_t connection = net_remote_connections();
    while (!negotiated) {
        if (!poll_session()) return -3;
    }
    out_length = 10;
    put(0x04);
    put(0x20); /* clear unit alternate: 27 x 132 */
    put(0x00);
    put(0x04);
    put(0x11); /* write to display */
    put(0x00);
    put(message_light ? 0x09U : 0x0AU);
    for (uint32_t y = 0; y < size; ++y) {
        const uint8_t *row = light + y * stride;
        sba(y + 1U, 1U);
        put(row[0] ? 0x23U : 0x20U); /* column 1 */
        for (uint32_t x = 0; x < size; ++x) {
            if (row[x]) {
                put(0x40);
                put(0x40);
            } else {
                int light_before = x > 0 && row[x - 1U];
                int light_after = x + 1U < size && row[x + 1U];
                put(light_before ? 0x20U : 0x40U);
                put(light_after ? 0x23U : 0x40U);
            }
        }
        if (row[size - 1U]) put(0x20);
    }
    for (uint32_t i = 0; i < text_count; ++i) {
        uint32_t col = 2U * size + 6U;
        sba(2U + 2U * i, col - 1U);
        put(0x20);
        for (uint32_t k = 0; texts[i][k] != '\0' && col + k <= 132U; ++k)
            put(ebcdic(texts[i][k]));
    }
    field_count = 0;
    awaiting = 0;
    key_count = key_next = 0;
    finish_screen();
    uint8_t aid = 0;
    while (aid == 0) {
        if (!poll_session() || net_remote_connections() != connection) return -3;
        if (record_ready) aid = take_answer();
    }
    return 0;
}

int tn5250_active(void)
{
    return !tn5250_suspended && net_remote_mode() == 2;
}

void tn5250_counts(uint32_t *screens, uint32_t *records, const char **type)
{
    *screens = screens_sent;
    *records = records_received;
    *type = terminal_type;
}
