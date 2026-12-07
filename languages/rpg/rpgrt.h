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

typedef struct {
    const char *name;      /* record file, LIB/FILE */
    const char *rpgname;   /* the name the program uses */
    int rcdlen;
    int keylen;
    char rec[RPG_RECORD_MAX];
    int rrn;               /* record read last (0: none) */
    int eof;
    int found;
    int positioned;        /* 1 after SETLL: next READ starts at key */
    char key[RPG_RECORD_MAX];
    int keyset;            /* key holds the last key read (keyed reads) */
} RpgFile;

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
void rpg_put_snum(char *p, int length, long long value, const char *name);
void rpg_put_text(char *p, int length, RpgStr value);
void rpg_f_read(RpgFile *f);
void rpg_f_chain(RpgFile *f, const char *key);
void rpg_f_setll(RpgFile *f, const char *key, int mode);
void rpg_f_write(RpgFile *f);
void rpg_f_update(RpgFile *f);
void rpg_f_delete(RpgFile *f, const char *key);

#define RPG_SETLL_KEY 0
#define RPG_SETLL_START 1
#define RPG_SETLL_END 2

#endif
