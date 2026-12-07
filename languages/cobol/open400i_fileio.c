/*
 * open400i_fileio.c: COBOL files on Open400i record files (2026-12-07).
 *
 * GnuCOBOL is built for Open400i without an ISAM library. build_cobol.py
 * makes libcob's file layer (fileio.c) send ORGANIZATION INDEXED and
 * RELATIVE files here, and ORGANIZATION SEQUENTIAL files too when their
 * name is a record file (library/file, such as ASSIGN TO "SHOP/ORDERS").
 * Other sequential and all LINE SEQUENTIAL files stay stream files.
 *
 * The record file must exist (CRTPF or CRTLF; SQL CREATE TABLE or CREATE
 * INDEX) and its record length must be the COBOL record's. Each operation
 * is one Open400i system call, so a file is never held open in the kernel:
 *
 *   INDEXED     the file's key (a logical file brings its own) must be the
 *               RECORD KEY: its fields one after another at the key item's
 *               place in the record. READ by key, READ NEXT / PREVIOUS in
 *               key order, START (=, >, >=, <, <=, FIRST, LAST, and a
 *               shorter key for a partial match), WRITE, REWRITE, DELETE.
 *               ALTERNATE RECORD KEY is not supported: use a logical file.
 *   RELATIVE    the RELATIVE KEY is the RRN. READ by RRN or in RRN order,
 *               START, REWRITE, DELETE. WRITE adds at the end: by key only
 *               when the key is the next RRN.
 *   SEQUENTIAL  records in RRN order; WRITE adds, REWRITE changes the record
 *               just read.
 *
 * OPEN OUTPUT and EXTEND add to the file as it is; neither clears it (CLRPFM
 * does). An OPTIONAL file that does not exist opens with status 05 and reads
 * as empty; a missing file is never created here.
 *
 * File status: 00, 10 end, 21 key changed on REWRITE, 22 duplicate key, 23
 * not found, 24 file full or RRN out of range, 30 system error, 35 no such
 * file, 37 no authority, 39 the file does not match the program (record
 * length, key), 71 a field does not hold its type (a number field that is
 * not digits, a date that is not a date).
 *
 * This file is Open400i's own code (MIT License); build_cobol.py compiles
 * it into libcob.a.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "common.h"

/* Open400i system calls (include/open400i_abi.h). */
#define SYS_RECORD_READ 12
#define SYS_RECORD_ADD 14
#define SYS_RECORD_UPDATE 16
#define SYS_RECORD_DELETE 17
#define SYS_RECORD_DESCRIBE 20
#define SYS_RECORD_POSITION 30
enum { POS_FIRST = 1, POS_LAST, POS_EQ, POS_GE, POS_GT, POS_LE, POS_LT, POS_NEXT, POS_PREV };

#define NAME_MAX_BYTES 31
#define RECORD_MAX 128
#define DESCRIBE_MAX (8 + 16 * 8)

struct o4file {
    char name[NAME_MAX_BYTES + 1];
    long name_length;
    int rcdlen;
    int keylen;       /* 0: no key (RRN order) */
    int key_offset;   /* where the key is in the record */
    unsigned slots;   /* slot count at the last describe */
    unsigned rrn;     /* the current record, 0 before the first */
    int pending;      /* START found `rrn`; the next READ returns it */
    unsigned char key[RECORD_MAX]; /* the current record's key */
    unsigned char record[RECORD_MAX];
};

static struct o4file *state(cob_file *f)
{
    return (struct o4file *)f->extfh_ptr;
}

/* Kernel results as file status. */
static int status_of(long result, int missing)
{
    if (result >= 0) return COB_STATUS_00_SUCCESS;
    switch (result) {
    case -2: return COB_STATUS_35_NOT_EXISTS;
    case -13: return COB_STATUS_37_PERMISSION_DENIED;
    case -17: return COB_STATUS_22_KEY_EXISTS;
    case -22: return COB_STATUS_71_BAD_CHAR;
    case -28: return COB_STATUS_24_KEY_BOUNDARY;
    case -61: return missing;
    case -74: return COB_STATUS_39_CONFLICT_ATTRIBUTE;
    default: return COB_STATUS_30_PERMANENT_ERROR;
    }
}

/* A record file name: LIB/NAME, letters, digits and _ only. */
static int record_file_name(const char *name)
{
    size_t length = strlen(name), slash = 0;
    if (length < 3 || length > NAME_MAX_BYTES) return 0;
    for (size_t i = 0; i < length; ++i) {
        char c = name[i];
        if (c == '/') {
            if (slash != 0 || i == 0 || i + 1 == length) return 0;
            slash = i;
        } else if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                     (c >= '0' && c <= '9') || c == '_' || c == '$' || c == '#' || c == '@')) {
            return 0;
        }
    }
    return slash != 0;
}

static long describe(struct o4file *s, unsigned char *out)
{
    return __syscall(SYS_RECORD_DESCRIBE, (long)s->name, s->name_length, (long)out,
                     DESCRIBE_MAX);
}

/* Whether a SEQUENTIAL file's name is a record file. */
int cob_open400i_is_record_file(const char *filename)
{
    if (!record_file_name(filename)) return 0;
    unsigned char out[DESCRIBE_MAX];
    long r = __syscall(SYS_RECORD_DESCRIBE, (long)filename, (long)strlen(filename), (long)out,
                       DESCRIBE_MAX);
    return r >= 0 || r == -13;
}

/*
 * Works out where the file's key is in the record: its fields must follow
 * one another in key order, all ascending. 1 if so (keylen 0: no key).
 */
static int key_layout(struct o4file *s, const unsigned char *d, long fields)
{
    int keylen = (d[2] << 8) | d[3];
    int modern = (d[4] & 6) != 0; /* places in the key are given */
    s->keylen = keylen;
    s->key_offset = 0;
    if (keylen == 0 || !modern) return 1; /* older files: the leading bytes */
    int next = -1, total = 0;
    for (int place = 1; place <= 8; ++place) {
        int found = -1;
        for (long i = 0; i < fields; ++i)
            if ((d[8 + 16 * i + 15] & 0x7F) == place) found = (int)i;
        if (found < 0) break;
        const unsigned char *e = d + 8 + 16 * found;
        if (e[15] & 0x80) return 0; /* descending: not a COBOL key */
        int offset = (e[12] << 8) | e[13];
        if (next >= 0 && offset != next) return 0;
        if (next < 0) s->key_offset = offset;
        next = offset + e[11];
        total += e[11];
    }
    return total == keylen;
}

int cob_open400i_open(cob_file *f, char *filename, const enum cob_open_mode mode,
                      const int sharing)
{
    COB_UNUSED(sharing);
    if (!record_file_name(filename)) return COB_STATUS_31_INCONSISTENT_FILENAME;
    struct o4file *s = calloc(1, sizeof(*s));
    if (s == NULL) return COB_STATUS_30_PERMANENT_ERROR;
    strcpy(s->name, filename);
    s->name_length = (long)strlen(filename);
    unsigned char d[DESCRIBE_MAX];
    long fields = describe(s, d);
    if (fields == -2 && f->flag_optional && mode != COB_OPEN_OUTPUT) {
        free(s);
        f->flag_nonexistent = 1;
        f->open_mode = mode;
        f->flag_end_of_file = 1;
        f->flag_begin_of_file = 1;
        return COB_STATUS_05_SUCCESS_OPTIONAL;
    }
    if (fields < 0) {
        free(s);
        return status_of(fields, COB_STATUS_30_PERMANENT_ERROR);
    }
    s->rcdlen = (d[0] << 8) | d[1];
    s->slots = ((unsigned)d[6] << 8) | d[7];
    int ok = (size_t)s->rcdlen == f->record_max && key_layout(s, d, fields);
    if (ok && f->organization == COB_ORG_INDEXED) {
        /* One key, and it must be the file's. */
        ok = f->nkeys == 1 && s->keylen != 0 && f->keys[0].field != NULL &&
             f->keys[0].field->size == (size_t)s->keylen &&
             f->keys[0].field->data == f->record->data + s->key_offset;
    }
    if (!ok) {
        free(s);
        return COB_STATUS_39_CONFLICT_ATTRIBUTE;
    }
    f->extfh_ptr = s;
    f->open_mode = mode;
    f->flag_nonexistent = 0;
    f->flag_end_of_file = 0;
    f->flag_begin_of_file = 0;
    f->flag_first_read = 1;
    return COB_STATUS_00_SUCCESS;
}

int cob_open400i_close(cob_file *f, const int opt)
{
    COB_UNUSED(opt);
    free(f->extfh_ptr);
    f->extfh_ptr = NULL;
    f->open_mode = COB_OPEN_CLOSED;
    return COB_STATUS_00_SUCCESS;
}

/* Makes record `rrn` (copied in s->record) the current one and gives it to COBOL. */
static int deliver(cob_file *f, struct o4file *s, long rrn)
{
    s->rrn = (unsigned)rrn;
    s->pending = 0;
    memcpy(f->record->data, s->record, (size_t)s->rcdlen);
    if (s->keylen != 0) memcpy(s->key, s->record + s->key_offset, (size_t)s->keylen);
    if (f->organization == COB_ORG_RELATIVE && f->keys != NULL && f->keys[0].field != NULL)
        cob_set_int(f->keys[0].field, (int)rrn);
    return COB_STATUS_00_SUCCESS;
}

static long position(struct o4file *s, int op, int parts, const void *key, long key_length,
                     unsigned from)
{
    return __syscall(SYS_RECORD_POSITION, (long)s->name,
                     s->name_length | ((long)op << 16) | ((long)parts << 24), (long)key,
                     key_length | ((long)from << 32), (long)s->record, RECORD_MAX);
}

static long read_rrn(struct o4file *s, unsigned rrn)
{
    return __syscall(SYS_RECORD_READ, (long)s->name, s->name_length, (long)rrn,
                     (long)s->record, RECORD_MAX);
}

/* The next (step 1) or previous (-1) live record in RRN order. */
static long step_rrn(struct o4file *s, unsigned from, int step)
{
    unsigned char d[DESCRIBE_MAX];
    long r = describe(s, d);
    if (r < 0) return r;
    s->slots = ((unsigned)d[6] << 8) | d[7];
    long rrn = (long)from + step;
    if (step < 0 && (from == 0 || rrn > (long)s->slots)) rrn = (long)s->slots;
    for (; rrn >= 1 && rrn <= (long)s->slots; rrn += step) {
        r = read_rrn(s, (unsigned)rrn);
        if (r >= 0) return rrn;
        if (r != -61) return r;
    }
    return -61;
}

int cob_open400i_read_next(cob_file *f, const int read_opts)
{
    struct o4file *s = state(f);
    int backward = (read_opts & (COB_READ_PREVIOUS | COB_READ_LAST)) != 0;
    long rrn;
    if (s->pending && !(read_opts & (COB_READ_FIRST | COB_READ_LAST))) {
        rrn = read_rrn(s, s->rrn);
        if (rrn >= 0) return deliver(f, s, (long)s->rrn);
        s->pending = 0; /* deleted since START: go on from there */
    }
    int first = (read_opts & (COB_READ_FIRST | COB_READ_LAST)) != 0 || s->rrn == 0;
    if (s->keylen != 0 && f->organization == COB_ORG_INDEXED) {
        if (first) rrn = position(s, backward ? POS_LAST : POS_FIRST, 0, NULL, 0, 0);
        else rrn = position(s, backward ? POS_PREV : POS_NEXT, 0, s->key, s->keylen, s->rrn);
    } else {
        rrn = step_rrn(s, first ? 0 : s->rrn, backward ? -1 : 1);
    }
    if (rrn < 0) return status_of(rrn, COB_STATUS_10_END_OF_FILE);
    return deliver(f, s, rrn);
}

/* The RELATIVE KEY as an RRN; 0 if it is none. */
static unsigned relative_key(cob_file *f)
{
    if (f->keys == NULL || f->keys[0].field == NULL) return 0;
    int k = cob_get_int(f->keys[0].field);
    return k > 0 ? (unsigned)k : 0U;
}

int cob_open400i_read(cob_file *f, cob_field *key, const int read_opts)
{
    COB_UNUSED(read_opts);
    struct o4file *s = state(f);
    long rrn;
    if (f->organization == COB_ORG_RELATIVE) {
        unsigned k = relative_key(f);
        rrn = k == 0 ? -61 : read_rrn(s, k);
        if (rrn >= 0) rrn = (long)k;
    } else {
        if (key == NULL || key->size != (size_t)s->keylen) return COB_STATUS_21_KEY_INVALID;
        rrn = position(s, POS_EQ, 0, key->data, s->keylen, 0);
    }
    if (rrn < 0) return status_of(rrn, COB_STATUS_23_KEY_NOT_EXISTS);
    return deliver(f, s, rrn);
}

int cob_open400i_start(cob_file *f, const int cond, cob_field *key)
{
    struct o4file *s = state(f);
    long rrn;
    if (f->organization == COB_ORG_RELATIVE || s->keylen == 0 ||
        f->organization != COB_ORG_INDEXED) {
        unsigned k = relative_key(f);
        rrn = -61;
        if (cond == COB_FI) rrn = step_rrn(s, 0, 1);
        else if (cond == COB_LA) rrn = step_rrn(s, 0, -1);
        else if (cond == COB_EQ) { rrn = k == 0 ? -61 : read_rrn(s, k); if (rrn >= 0) rrn = (long)k; }
        else if (cond == COB_GE) rrn = step_rrn(s, k == 0 ? 0 : k - 1, 1);
        else if (cond == COB_GT) rrn = step_rrn(s, k, 1);
        else if (cond == COB_LE) rrn = step_rrn(s, k + 1, -1);
        else if (cond == COB_LT) rrn = k <= 1 ? -61 : step_rrn(s, k, -1);
        if (rrn < 0) return status_of(rrn, COB_STATUS_23_KEY_NOT_EXISTS);
    } else {
        /* A key of the full length, or a shorter one: its first bytes. */
        size_t n = key == NULL ? 0 : key->size;
        if (key != NULL && (key->data < f->record->data + s->key_offset ||
                            n > (size_t)s->keylen)) return COB_STATUS_21_KEY_INVALID;
        unsigned char wanted[RECORD_MAX];
        if (n != 0) memcpy(wanted, key->data, n);
        /* A shorter key: blanks sort first, 0xFF last, so GE/LT find the
         * first record that starts with it and GT/LE the last one. */
        int high = cond == COB_GT || cond == COB_LE;
        memset(wanted + n, high ? 0xFF : ' ', (size_t)s->keylen - n);
        int op = cond == COB_FI ? POS_FIRST : cond == COB_LA ? POS_LAST
               : cond == COB_EQ || cond == COB_GE ? POS_GE : cond == COB_GT ? POS_GT
               : cond == COB_LE ? POS_LE : cond == COB_LT ? POS_LT : 0;
        if (op == 0) return COB_STATUS_21_KEY_INVALID;
        rrn = position(s, op, 0, wanted, s->keylen, 0);
        if (rrn >= 0 && cond == COB_EQ && memcmp(s->record + s->key_offset, wanted, n) != 0)
            rrn = -61;
        if (rrn < 0) return status_of(rrn, COB_STATUS_23_KEY_NOT_EXISTS);
        memcpy(s->key, s->record + s->key_offset, (size_t)s->keylen);
    }
    s->rrn = (unsigned)rrn;
    s->pending = 1;
    return COB_STATUS_00_SUCCESS;
}

int cob_open400i_write(cob_file *f, const int opt)
{
    COB_UNUSED(opt);
    struct o4file *s = state(f);
    if (f->organization == COB_ORG_RELATIVE && f->access_mode != COB_ACCESS_SEQUENTIAL) {
        /* WRITE by RRN: only the next one, since a deleted slot stays empty. */
        unsigned char d[DESCRIBE_MAX];
        long r = describe(s, d);
        if (r < 0) return status_of(r, COB_STATUS_30_PERMANENT_ERROR);
        unsigned slots = ((unsigned)d[6] << 8) | d[7];
        unsigned k = relative_key(f);
        if (k >= 1 && k <= slots && read_rrn(s, k) >= 0) return COB_STATUS_22_KEY_EXISTS;
        if (k != slots + 1) return COB_STATUS_24_KEY_BOUNDARY;
    }
    long rrn = __syscall(SYS_RECORD_ADD, (long)s->name, s->name_length, (long)f->record->data,
                         (long)s->rcdlen);
    if (rrn < 0) return status_of(rrn, COB_STATUS_30_PERMANENT_ERROR);
    if (f->organization == COB_ORG_RELATIVE && f->keys != NULL && f->keys[0].field != NULL)
        cob_set_int(f->keys[0].field, (int)rrn);
    return COB_STATUS_00_SUCCESS;
}

/* The record REWRITE or DELETE works on: the one just read when the file
 * is read in order, else the one the key (or RELATIVE KEY) names. */
static long target(cob_file *f, struct o4file *s)
{
    if (f->access_mode == COB_ACCESS_SEQUENTIAL) {
        if (s->rrn == 0 || !f->flag_read_done) return -43;
        if (f->organization == COB_ORG_INDEXED &&
            memcmp(f->record->data + s->key_offset, s->key, (size_t)s->keylen) != 0) return -21;
        return (long)s->rrn;
    }
    if (f->organization == COB_ORG_RELATIVE) {
        unsigned k = relative_key(f);
        long r = k == 0 ? -61 : read_rrn(s, k);
        return r < 0 ? r : (long)k;
    }
    if (f->organization == COB_ORG_INDEXED) {
        unsigned char saved[RECORD_MAX];
        memcpy(saved, s->record, sizeof(saved));
        long r = position(s, POS_EQ, 0, f->record->data + s->key_offset, s->keylen, 0);
        memcpy(s->record, saved, sizeof(saved));
        return r;
    }
    return s->rrn == 0 ? -43 : (long)s->rrn;
}

static int target_status(long r)
{
    if (r == -43) return COB_STATUS_43_READ_NOT_DONE;
    if (r == -21) return COB_STATUS_21_KEY_INVALID;
    return status_of(r, COB_STATUS_23_KEY_NOT_EXISTS);
}

int cob_open400i_rewrite(cob_file *f, const int opt)
{
    COB_UNUSED(opt);
    struct o4file *s = state(f);
    long rrn = target(f, s);
    if (rrn < 0) return target_status(rrn);
    long r = __syscall(SYS_RECORD_UPDATE, (long)s->name, s->name_length, rrn,
                       (long)f->record->data, (long)s->rcdlen);
    if (r < 0) return status_of(r, COB_STATUS_23_KEY_NOT_EXISTS);
    return COB_STATUS_00_SUCCESS;
}

int cob_open400i_delete(cob_file *f)
{
    struct o4file *s = state(f);
    long rrn = target(f, s);
    if (rrn < 0) return target_status(rrn);
    long r = __syscall(SYS_RECORD_DELETE, (long)s->name, s->name_length, rrn);
    if (r < 0) return status_of(r, COB_STATUS_23_KEY_NOT_EXISTS);
    return COB_STATUS_00_SUCCESS;
}
