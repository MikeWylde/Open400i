/*
 * open400i_screen.c: COBOL screens on Open400i display files (2026-12-09).
 *
 *   CALL "O4SCREEN" USING BY CONTENT "LIB/NAME"
 *                         BY CONTENT "ITEM" BY REFERENCE WS-ITEM
 *                         BY CONTENT "QTY"  BY REFERENCE WS-QTY
 *                         ...
 *                         BY REFERENCE WS-KEY.
 *
 * shows the display file LIB/NAME (the screen objects SNDRCVF shows) with
 * MI call 32. After the file name come pairs: a field's name in the
 * display file, then the COBOL item that holds its value. The values go to
 * the screen, and what the operator typed comes back into the items. A
 * last item without a name, if there, gets the key that ended the screen:
 * 0 Enter, 3 F3, 12 F12. RETURN-CODE is 0, or the call's negative error
 * code (-2 no such display file, -13 not authorized, -22 not valid).
 *
 * libcob's resolver finds O4SCREEN through cob_open400i_program() in
 * open400i_call.c. This file is Open400i's own code (MIT License);
 * build_cobol.py compiles it into libcob.a.
 */
#include <stdio.h>
#include <string.h>

#include <open400i.h>

#include "config.h"
#include "common.h"

extern int cob_open400i_number_text(cob_field *f, char *out, int capacity);
extern int cob_open400i_number_back(cob_field *f, const char *text, int length);

#define VALUE_BYTES 32
#define NAME_BYTES 10

/* A field's characters without trailing blanks, upper case, at most max. */
static int field_word(cob_field *f, char *out, int max, int upper)
{
    int n = f ? (int)f->size : 0;
    while (n > 0 && (f->data[n - 1] == ' ' || f->data[n - 1] == 0)) --n;
    if (n > max) n = max;
    for (int i = 0; i < n; ++i) {
        char c = (char)f->data[i];
        if (upper && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out[i] = c;
    }
    out[n] = 0;
    return n;
}

/* The value of `name` in the lines; NULL when it is not there. */
static const char *find_value(const char *lines, int n, const char *name, int *length)
{
    size_t name_length = strlen(name);
    for (int i = 0; i < n;) {
        int end = i;
        while (end < n && lines[end] != '\n') ++end;
        if ((size_t)(end - i) > name_length && memcmp(lines + i, name, name_length) == 0 &&
            lines[i + (int)name_length] == '=') {
            *length = end - i - (int)name_length - 1;
            return lines + i + name_length + 1;
        }
        i = end + 1;
    }
    return NULL;
}

static int o4screen_entry(void)
{
    cob_global *g = cob_get_global_ptr();
    int count = g->cob_call_params;
    cob_field **params = g->cob_current_module ? g->cob_current_module->cob_procedure_params : NULL;
    if (!params || count < 1 || !params[0]) {
        fprintf(stderr, "O4SCREEN needs the display file's name\n");
        return -22;
    }
    char file[40];
    field_word(params[0], file, 34, 1);
    int pairs = (count - 1) / 2;
    cob_field *key = (count - 1) % 2 ? params[count - 1] : NULL;
    static char lines[4096];
    int n = 0;
    for (int p = 0; p < pairs; ++p) {
        cob_field *f = params[2 + 2 * p];
        char name[NAME_BYTES + 1];
        if (field_word(params[1 + 2 * p], name, NAME_BYTES, 1) == 0 || !f) continue;
        char value[VALUE_BYTES];
        int length;
        if (COB_FIELD_IS_NUMERIC(f)) {
            length = cob_open400i_number_text(f, value, VALUE_BYTES);
        } else {
            length = (int)f->size;
            while (length > 0 && f->data[length - 1] == ' ') --length;
            if (length > VALUE_BYTES) length = VALUE_BYTES;
            memcpy(value, f->data, (size_t)length);
        }
        if (n + (int)strlen(name) + length + 2 > (int)sizeof(lines)) break;
        n += sprintf(lines + n, "%s=", name);
        memcpy(lines + n, value, (size_t)length);
        n += length;
        lines[n++] = '\n';
    }
    fflush(stdout);
    long r = __syscall(32, (long)file, (long)strlen(file), (long)lines, (long)n, (long)sizeof(lines));
    if (r < 0) return (int)r;
    n = (int)((unsigned long)r >> 16);
    int pressed = (int)(r & 0xFFFF);
    for (int p = 0; p < pairs; ++p) {
        cob_field *f = params[2 + 2 * p];
        char name[NAME_BYTES + 1];
        int length;
        if (field_word(params[1 + 2 * p], name, NAME_BYTES, 1) == 0 || !f) continue;
        const char *value = find_value(lines, n, name, &length);
        if (!value) continue;
        if (COB_FIELD_IS_NUMERIC(f)) {
            if (length == 0 || !cob_open400i_number_back(f, value, length)) cob_open400i_number_back(f, "0", 1);
        } else {
            size_t keep = (size_t)length < f->size ? (size_t)length : f->size;
            memcpy(f->data, value, keep);
            if (keep < f->size) memset(f->data + keep, ' ', f->size - keep);
        }
    }
    if (key) {
        char text[4];
        int length = sprintf(text, "%d", pressed);
        if (COB_FIELD_IS_NUMERIC(key)) {
            cob_open400i_number_back(key, text, length);
        } else {
            memset(key->data, ' ', key->size);
            memcpy(key->data, text, (size_t)length < key->size ? (size_t)length : key->size);
        }
    }
    return 0;
}

/* For libcob's resolver: the entry point of CALL "O4SCREEN". */
void *cob_open400i_screen_entry(const char *name)
{
    return strcmp(name, "O4SCREEN") == 0 ? (void *)o4screen_entry : NULL;
}
