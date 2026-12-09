/*
 * open400i_call.c: COBOL CALL of another Open400i program (2026-12-07).
 *
 * Open400i has no dynamic loading, so libcob cannot find a program that is
 * not linked into the caller. build_cobol.py adds one call to libcob's
 * resolver (call.c): when a program name is not found, it asks
 * cob_open400i_program(). If the stream file NAME.PGM exists, that returns
 * a function which runs it with the CALL_PROGRAM system call, in the same
 * job, and then copies the values the called program left in its
 * parameters back into the caller's fields. Each parameter travels as text
 * of up to 32 bytes, as with `CALL name PARM(...)`: alphanumeric fields as
 * their bytes, numeric fields as a signed number with a decimal point.
 *
 * This file is Open400i's own code (MIT License); it is compiled into
 * libcob.a by build_cobol.py.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <open400i.h>

#include "config.h"
#include "common.h"

#define PARM_BYTES 32
#define MAX_PARMS 4
#define SLOTS 16

static char slot_names[SLOTS][16];

/* A numeric field as text: optional '-', digits, '.', decimals. */
static int number_text(cob_field *f, char *out)
{
    int digits = COB_FIELD_DIGITS(f), scale = COB_FIELD_SCALE(f);
    unsigned char buffer[64];
    cob_field_attr attr;
    cob_field tmp;
    int n = 0;
    if (digits > 38) digits = 38;
    attr.type = COB_TYPE_NUMERIC_DISPLAY;
    attr.digits = (unsigned short)digits;
    attr.scale = (short)scale;
    attr.flags = COB_FLAG_HAVE_SIGN | COB_FLAG_SIGN_SEPARATE | COB_FLAG_SIGN_LEADING;
    attr.pic = NULL;
    tmp.size = (size_t)digits + 1;
    tmp.data = buffer;
    tmp.attr = &attr;
    cob_move(f, &tmp);
    if (buffer[0] == '-') out[n++] = '-';
    int whole = scale > 0 ? digits - scale : digits;
    int started = 0;
    for (int i = 0; i < digits && n < PARM_BYTES - 1; ++i) {
        char c = (char)buffer[1 + i];
        if (i == whole) {
            if (!started) out[n++] = '0';
            out[n++] = '.';
            started = 1;
        }
        if (!started && c == '0' && i < whole - 1) continue;
        started = 1;
        out[n++] = c;
    }
    return n;
}

/* Text such as "-120.50" back into a numeric field; 0 if it is no number. */
static int number_back(cob_field *f, const char *text, int length)
{
    int digits = COB_FIELD_DIGITS(f), scale = COB_FIELD_SCALE(f);
    char whole[64], frac[64];
    int nw = 0, nf = 0, negative = 0, point = 0, any = 0;
    if (digits > 38) digits = 38;
    for (int i = 0; i < length; ++i) {
        char c = text[i];
        if (c == ' ') continue;
        if ((c == '-' || c == '+') && !any && nw == 0) {
            negative = c == '-';
            continue;
        }
        if (c == '.' || c == ',') {
            if (point) return 0;
            point = 1;
            continue;
        }
        if (c < '0' || c > '9') return 0;
        any = 1;
        if (point) {
            if (nf < 63) frac[nf++] = c;
        } else if (nw < 63) {
            whole[nw++] = c;
        }
    }
    if (!any) return 0;
    unsigned char buffer[64];
    int keep_scale = scale > 0 ? scale : 0;
    int whole_digits = digits - keep_scale;
    buffer[0] = negative ? '-' : '+';
    for (int i = 0; i < whole_digits; ++i) {
        int from = nw - whole_digits + i;
        buffer[1 + i] = (unsigned char)(from >= 0 ? whole[from] : '0');
    }
    for (int i = 0; i < keep_scale; ++i) buffer[1 + whole_digits + i] = (unsigned char)(i < nf ? frac[i] : '0');
    cob_field_attr attr;
    cob_field tmp;
    attr.type = COB_TYPE_NUMERIC_DISPLAY;
    attr.digits = (unsigned short)digits;
    attr.scale = (short)keep_scale;
    attr.flags = COB_FLAG_HAVE_SIGN | COB_FLAG_SIGN_SEPARATE | COB_FLAG_SIGN_LEADING;
    attr.pic = NULL;
    tmp.size = (size_t)digits + 1;
    tmp.data = buffer;
    tmp.attr = &attr;
    cob_move(&tmp, f);
    return 1;
}

/* For open400i_sql.c: numbers as text and back. */
int cob_open400i_number_text(cob_field *f, char *out, int capacity)
{
    char text[PARM_BYTES];
    int n = number_text(f, text);
    if (n > capacity) n = capacity;
    memcpy(out, text, (size_t)n);
    return n;
}

int cob_open400i_number_back(cob_field *f, const char *text, int length)
{
    return number_back(f, text, length);
}

static int call_slot(int slot)
{
    cob_global *g = cob_get_global_ptr();
    int count = g->cob_call_params;
    cob_field **params = g->cob_current_module ? g->cob_current_module->cob_procedure_params : NULL;
    char values[MAX_PARMS][PARM_BYTES];
    unsigned long list[MAX_PARMS][3];
    if (count > MAX_PARMS) count = MAX_PARMS;
    if (!params) count = 0;
    for (int i = 0; i < count; ++i) {
        cob_field *f = params[i];
        int n = 0;
        if (f && COB_FIELD_IS_NUMERIC(f)) {
            n = number_text(f, values[i]);
        } else if (f) {
            n = f->size < PARM_BYTES ? (int)f->size : PARM_BYTES;
            memcpy(values[i], f->data, (size_t)n);
        }
        list[i][0] = (unsigned long)values[i];
        list[i][1] = (unsigned long)n;
        list[i][2] = PARM_BYTES;
    }
    fflush(stdout);
    const char *name = slot_names[slot];
    long status = __syscall(28, (long)name, (long)strlen(name), (long)list, (long)count);
    if (status < 0) {
        fprintf(stderr, "libcob: program %s could not be called (%ld)\n", name, status);
        return 1;
    }
    for (int i = 0; i < count; ++i) {
        cob_field *f = params[i];
        int n = (int)list[i][1];
        if (!f) continue;
        if (COB_FIELD_IS_NUMERIC(f)) {
            number_back(f, values[i], n);
        } else {
            size_t keep = (size_t)n < f->size ? (size_t)n : f->size;
            memcpy(f->data, values[i], keep);
            /* a shorter value: the rest of a field that was passed whole is blanks */
            if (keep < f->size && f->size <= PARM_BYTES) memset(f->data + keep, ' ', f->size - keep);
        }
    }
    /* RETURN-CODE: 0, or the called program's status (0x10000 + status,
     * 0x20000 + run status when it was stopped). */
    return (int)status;
}

#define SLOT(k) static int call_##k(void) { return call_slot(k); }
SLOT(0) SLOT(1) SLOT(2) SLOT(3) SLOT(4) SLOT(5) SLOT(6) SLOT(7)
SLOT(8) SLOT(9) SLOT(10) SLOT(11) SLOT(12) SLOT(13) SLOT(14) SLOT(15)

void *cob_open400i_program(const char *name)
{
    static int (*const calls[SLOTS])(void) = {
        call_0, call_1, call_2, call_3, call_4, call_5, call_6, call_7,
        call_8, call_9, call_10, call_11, call_12, call_13, call_14, call_15};
    char upper[16], file[24];
    int n = 0;
    extern void *cob_open400i_sql_entry(const char *);
    void *sql = cob_open400i_sql_entry(name); /* CALL "O4SQL": embedded SQL */
    if (sql) return sql;
    extern void *cob_open400i_screen_entry(const char *);
    void *screen = cob_open400i_screen_entry(name); /* CALL "O4SCREEN": a display file */
    if (screen) return screen;
    for (; name[n]; ++n) {
        char c = name[n];
        if (n >= 10) return NULL;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return NULL;
        upper[n] = c;
    }
    if (n == 0) return NULL;
    upper[n] = 0;
    snprintf(file, sizeof(file), "%s.PGM", upper);
    if (access(file, R_OK) != 0) return NULL;
    for (int k = 0; k < SLOTS; ++k) {
        if (strcmp(slot_names[k], upper) == 0) return (void *)calls[k];
        if (slot_names[k][0] == 0) {
            strcpy(slot_names[k], upper);
            return (void *)calls[k];
        }
    }
    return NULL;
}
