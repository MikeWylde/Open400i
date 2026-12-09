/*
 * rpgrt.h: the run-time library for programs written in Open400i RPG.
 *
 * rpgc turns an RPG source into C that calls these functions; occ links the
 * result with rpg/librpg.a. Numbers are 64-bit integers scaled by a power of
 * ten that rpgc knows at compile time (at most 18 digits). Character values
 * in expressions are RpgStr views: a pointer and a length, either into a
 * variable or into a temporary area that is released statement by
 * statement.
 */
#ifndef RPGRT_H
#define RPGRT_H

#include <setjmp.h>
#include <string.h>

typedef struct {
    const char *p;
    int len;
} RpgStr;

#define RPG_RECORD_MAX 128

#define RPG_KEY_PARTS 8

typedef struct {
    const char *name;      /* record file, LIB/FILE (physical or logical) */
    const char *rpgname;   /* the name the program uses */
    int rcdlen;
    int keylen;            /* 0: no key, the file is read in RRN order */
    int nparts;            /* key fields, in key order: */
    short keyoff[RPG_KEY_PARTS]; /* where each is in the record */
    short keyplen[RPG_KEY_PARTS]; /* and its length */
    char rec[RPG_RECORD_MAX];
    int rrn;               /* record read last; 0 before the first, RPG_AT_END after the last */
    int eof;
    int found;
    int equal;             /* %EQUAL: SETLL found the very key */
    int pending;           /* SETLL/SETGT done; the next read starts there */
    char pkey[RPG_RECORD_MAX]; /* SETLL/SETGT key, parts and length */
    int pkeylen;
    int pparts;
    int prrn;              /* SETLL/SETGT record number (file without a key) */
    char key[RPG_RECORD_MAX]; /* the key of the record read last */
} RpgFile;

#define RPG_AT_END 0x7fffffff

extern int rpg_line;
extern char rpg_inlr;
extern char rpg_in[100];
extern RpgFile *rpg_last_file;

/* Calling another program (DCL-PR ... EXTPGM): each parameter travels
 * as text of up to RPG_PARM_BYTES bytes, and the called program's final
 * value comes back in it. */
#define RPG_PARM_BYTES 32
typedef struct {
    char d[RPG_PARM_BYTES];
    int len;
} RpgParm;
void rpg_parm_set(RpgParm *parm, RpgStr value);
RpgStr rpg_parm_get(RpgParm *parm);
void rpg_call(const char *program, RpgParm *parms, int count);
void rpg_parm_bind_num(int index, long long *variable, int scale);

/* Program start and end. */
void rpg_begin(const char *program, int argc, char **argv);
int rpg_parms(void);
int rpg_end(void);

/* Temporary values. */
int rpg_tmp_mark(void);
void rpg_tmp_release(int mark);
char *rpg_tmp(int length);

/* Errors and MONITOR. */
void rpg_error(const char *id, const char *text, const char *detail);
void rpg_mon_push(jmp_buf *handler);
void rpg_mon_pop(int count);
const char *rpg_last_error(void);

/* Character values. */
RpgStr rpg_s(const char *p, int len);
RpgStr rpg_lit(const char *p);
RpgStr rpg_cat(RpgStr a, RpgStr b);
int rpg_cmp(RpgStr a, RpgStr b);
void rpg_set_char(char *target, int length, RpgStr value);
void rpg_set_vchar(int *length, char *target, int capacity, RpgStr value);
RpgStr rpg_fixlen(RpgStr value, int length);
RpgStr rpg_maxlen(RpgStr value, int length);
RpgStr rpg_trim(RpgStr s);
RpgStr rpg_triml(RpgStr s);
RpgStr rpg_trimr(RpgStr s);
RpgStr rpg_subst(RpgStr s, long long start, long long length, int has_length);
long long rpg_scan(RpgStr needle, RpgStr haystack, long long start);
RpgStr rpg_replace(RpgStr with, RpgStr s, long long start, long long length, int has_length);
RpgStr rpg_xlate(RpgStr from, RpgStr to, RpgStr s);
RpgStr rpg_upper(RpgStr s);
RpgStr rpg_lower(RpgStr s);
RpgStr rpg_char_num(long long value, int scale);
RpgStr rpg_char_ind(int on);
RpgStr rpg_editc(long long value, int digits, int scale, char code);
RpgStr rpg_editw(long long value, const char *word, int length);

/* Dates: day numbers (days since 1970-01-01). Formats 'I' *ISO, 'J' *JIS,
 * 'U' *USA, 'E' *EUR, 'Y' *YMD, 'M' *MDY, 'D' *DMY; units 'D', 'M', 'Y'. */
long long rpg_date_get(const char *p);
void rpg_date_put(char *p, long long days);
RpgStr rpg_date_fmt(long long days, int format);
long long rpg_date_str(RpgStr s, int format);
long long rpg_date_num(long long value, int format);
long long rpg_date_tonum(long long days, int format);
long long rpg_date_today(void);
long long rpg_date_add(long long days, long long count, int unit);
long long rpg_date_diff(long long a, long long b, int unit);
long long rpg_date_part(long long days, int unit);
long long rpg_check(RpgStr allowed, RpgStr s, long long start);
long long rpg_checkr(RpgStr allowed, RpgStr s, long long start);
RpgStr rpg_scanrpl(RpgStr from, RpgStr to, RpgStr s);
long long rpg_num_str(RpgStr s, int scale);
void rpg_dsply(RpgStr s);
RpgStr rpg_dsply_reply(RpgStr s);

/* Numbers. */
long long rpg_add(long long a, long long b);
long long rpg_sub(long long a, long long b);
long long rpg_neg(long long a);
long long rpg_up(long long value, int places);
long long rpg_down(long long value, int places);
long long rpg_round(long long value, int places);
long long rpg_mul(long long a, long long b, int drop);
long long rpg_div(long long a, long long b, int raise);
long long rpg_rem(long long a, long long b);
long long rpg_idiv(long long a, long long b);
long long rpg_abs(long long a);
long long rpg_fit(long long value, int digits, const char *name);
long long rpg_ix(long long index, int dim);

/* Numbers stored inside a data structure's bytes: 'Z' zoned (one ASCII digit
 * per digit; a negative number has its last digit as a letter p-y), 'P'
 * packed (two digits per byte, last half-byte F or D for the sign), 'I'
 * binary (big-endian, `bytes` long). */
long long rpg_get_num(const char *p, char store, int digits, int bytes);
void rpg_put_num(char *p, char store, int digits, int bytes, long long value);

/* Program parameters (CALL ... PARM()). */
void rpg_parm_char(int index, char *target, int length);
void rpg_parm_vchar(int index, int *length, char *target, int capacity);
long long rpg_parm_num(int index, int scale);

/* Record files. A record's fields are text: A fields blank-padded, S fields
 * digits with leading zeros and maybe a leading '-'. */
long long rpg_get_snum(const char *p, int length);
/* DUMP, and the dump after an unhandled error (2026-12-09). */
extern void (*rpg_dump_hook)(void);
void rpg_dump(const char *why);
void rpg_dump_num(const char *name, long long value, int scale);
void rpg_dump_char(const char *name, const char *p, int length);
void rpg_dump_more(const char *name, int count);
void rpg_dump_indicators(void);
/* EXFMT (2026-12-09): a display file shown with NAME=value lines. */
int rpg_scr_put_char(char *lines, int n, const char *name, const char *value, int length);
int rpg_scr_put_num(char *lines, int n, const char *name, long long value);
int rpg_exfmt(const char *file, char *lines, int *n, int capacity);
void rpg_scr_get_char(const char *lines, int n, const char *name, char *value, int length);
long long rpg_scr_get_num(const char *lines, int n, const char *name, long long old, int digits);
void rpg_put_snum(char *p, int length, long long value, const char *name);
void rpg_put_text(char *p, int length, RpgStr value);
/* Keys are the key fields one after another, in key order; `parts` of
 * them (keylen bytes) take part, which allows partial keys. */
void rpg_f_read(RpgFile *f);
void rpg_f_readp(RpgFile *f);
void rpg_f_reade(RpgFile *f, const char *key, int keylen, int parts);
void rpg_f_readpe(RpgFile *f, const char *key, int keylen, int parts);
void rpg_f_chain(RpgFile *f, const char *key, int keylen, int parts);
void rpg_f_chain_rrn(RpgFile *f, long long rrn);
void rpg_f_setll(RpgFile *f, const char *key, int keylen, int parts, int mode);
void rpg_f_setgt(RpgFile *f, const char *key, int keylen, int parts, int mode);
void rpg_f_set_rrn(RpgFile *f, long long rrn, int greater);
void rpg_f_write(RpgFile *f);
void rpg_f_update(RpgFile *f);
void rpg_f_delete(RpgFile *f, const char *key, int keylen, int parts);

/* Embedded SQL (the O4SQL statement, languages/sql): the inputs, one
 * per ? in the statement, then the run, then the status and the values
 * of the row read. */
void rpg_sql_begin(void);
void rpg_sql_num(long long value, int scale);
void rpg_sql_text(RpgStr value);
void rpg_sql_run(const char *header);
long long rpg_sql_code(void);
long long rpg_sql_rows(void);
RpgStr rpg_sql_state(void);
RpgStr rpg_sql_message(void);
int rpg_sql_has_row(void);
RpgStr rpg_sql_value(int i);
long long rpg_sql_number(RpgStr text, int scale);

#define RPG_SETLL_KEY 0
#define RPG_SETLL_START 1
#define RPG_SETLL_END 2

#endif
