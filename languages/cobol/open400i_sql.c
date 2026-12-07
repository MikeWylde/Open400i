/*
 * open400i_sql.c: embedded SQL for COBOL (2026-12-07).
 *
 * The SQL precompiler (languages/sql/sqlpre.c) turns each EXEC SQL into
 *
 *   CALL "O4SQL" USING SQLCODE SQLSTATE SQLERRMC SQLROWS header vars...
 *
 * and libcob's resolver finds O4SQL here (open400i_call.c asks
 * cob_open400i_sql_entry). The INTO variables come first, then the input
 * variables, one per ? in the statement. A numeric field travels as its
 * number, any other field as its characters (quoted in the statement).
 * languages/sql/o4sql.h does the rest.
 *
 * This file is Open400i's own code (MIT License); build_cobol.py compiles
 * it into libcob.a.
 */
#include <stdio.h>
#include <string.h>

#include <open400i.h>

#include "config.h"
#include "common.h"

#include "../sql/o4sql.h"

extern int cob_open400i_number_text(cob_field *f, char *out, int capacity);
extern int cob_open400i_number_back(cob_field *f, const char *text, int length);

static void put_text(cob_field *f, const char *text, int length)
{
    if (!f) return;
    if (COB_FIELD_IS_NUMERIC(f)) {
        if (!cob_open400i_number_back(f, text, length)) cob_open400i_number_back(f, "0", 1);
        return;
    }
    size_t n = (size_t)length < f->size ? (size_t)length : f->size;
    memcpy(f->data, text, n);
    memset(f->data + n, ' ', f->size - n);
}

static void put_number(cob_field *f, long value)
{
    char text[24];
    int n = snprintf(text, sizeof(text), "%ld", value);
    put_text(f, text, n);
}

static int o4sql_entry(void)
{
    cob_global *g = cob_get_global_ptr();
    int count = g->cob_call_params;
    cob_field **params = g->cob_current_module ? g->cob_current_module->cob_procedure_params : NULL;
    static O4SqlResult r;
    if (!params || count < 5 || !params[4]) {
        fprintf(stderr, "libcob: O4SQL called without the precompiler's parameters\n");
        return 1;
    }
    cob_field *header = params[4];
    const char *h = (const char *)header->data;
    int nout = 0;
    for (size_t i = 2; i < header->size && h[i] >= '0' && h[i] <= '9'; ++i) nout = nout * 10 + h[i] - '0';
    int nvars = count - 5;
    if (nout > nvars) nout = nvars;
    static O4SqlIn in[O4SQL_OUT_MAX];
    static char texts[O4SQL_OUT_MAX][48];
    int nin = 0;
    for (int i = 5 + nout; i < count && nin < O4SQL_OUT_MAX; ++i, ++nin) {
        cob_field *f = params[i];
        if (f && COB_FIELD_IS_NUMERIC(f)) {
            in[nin].text = texts[nin];
            in[nin].length = cob_open400i_number_text(f, texts[nin], (int)sizeof(texts[nin]));
            in[nin].quote = 0;
        } else {
            in[nin].text = f ? (const char *)f->data : "";
            in[nin].length = f ? (int)f->size : 0;
            in[nin].quote = 1;
        }
    }
    o4sql_run(h, (int)header->size, in, nin, &r);
    put_number(params[0], r.code);
    put_text(params[1], r.state, 5);
    put_text(params[2], r.message, (int)strlen(r.message));
    put_number(params[3], r.rows);
    if (r.code == 0)
        for (int i = 0; i < nout && i < r.nvalues; ++i) put_text(params[5 + i], r.values[i], r.lengths[i]);
    return 0;
}

/* For libcob's resolver: the entry point of CALL "O4SQL". */
void *cob_open400i_sql_entry(const char *name)
{
    return strcmp(name, "O4SQL") == 0 ? (void *)o4sql_entry : NULL;
}
