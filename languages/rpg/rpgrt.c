/*
 * rpgrt.c: run-time library for Open400i RPG programs (see rpgrt.h).
 *
 * Built with occ into rpg/librpg.a for Open400i. Built with a host C
 * compiler it serves `make check-rpg-model`: record files are then text
 * files in the folder named by RPG_HOST_FILES (see host_* below).
 */
#include "rpgrt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __OPEN400I__
#include <open400i.h>
#define SYS_RECORD_READ 12
#define SYS_RECORD_READ_KEY 13
#define SYS_RECORD_ADD 14
#define SYS_RECORD_READ_NEXT 15
#define SYS_RECORD_UPDATE 16
#define SYS_RECORD_DELETE 17
#define SYS_RECORD_DESCRIBE 20
#endif

int rpg_line;
char rpg_inlr = '0';
char rpg_in[100];
RpgFile *rpg_last_file;

static const char *program_name = "RPG";
static int program_argc;
static char **program_argv;

#define LIMIT 999999999999999999LL /* 18 digits */
#define I64_MAX 9223372036854775807LL

/* ------------------------------------------------------------------ */
/* Temporary values                                                    */
/* ------------------------------------------------------------------ */

#define TMP_BYTES (1 << 20)
static char tmp_area[TMP_BYTES];
static int tmp_top;

int rpg_tmp_mark(void)
{
    return tmp_top;
}

void rpg_tmp_release(int mark)
{
    tmp_top = mark;
}

char *rpg_tmp(int length)
{
    if (length < 0) length = 0;
    if (tmp_top + length + 1 > TMP_BYTES)
        rpg_error("RPG0901", "temporary storage is full", 0);
    char *p = tmp_area + tmp_top;
    tmp_top += (length + 8) & ~7;
    return p;
}

/* ------------------------------------------------------------------ */
/* Errors and MONITOR                                                  */
/* ------------------------------------------------------------------ */

#define MONITOR_DEPTH 32
static jmp_buf *monitors[MONITOR_DEPTH];
static int monitor_count;
static char last_error[96];

void rpg_mon_push(jmp_buf *handler)
{
    if (monitor_count == MONITOR_DEPTH)
        rpg_error("RPG0902", "MONITOR blocks nested too deeply", 0);
    monitors[monitor_count++] = handler;
}

void rpg_mon_pop(int count)
{
    monitor_count -= count;
    if (monitor_count < 0) monitor_count = 0;
}

const char *rpg_last_error(void)
{
    return last_error;
}

void rpg_error(const char *id, const char *text, const char *detail)
{
    snprintf(last_error, sizeof(last_error), "%s", id);
    if (monitor_count > 0) {
        jmp_buf *handler = monitors[--monitor_count];
        longjmp(*handler, 1);
    }
    printf("%s %s: %s%s%s (statement at line %d)\n", id, program_name, text,
           detail ? ": " : "", detail ? detail : "", rpg_line);
    printf("Program %s ended because of the error.\n", program_name);
    exit(2);
}

/* ------------------------------------------------------------------ */
/* Program start and end                                               */
/* ------------------------------------------------------------------ */

void rpg_begin(const char *program, int argc, char **argv)
{
    program_name = program;
    program_argc = argc;
    program_argv = argv;
    for (int i = 0; i < 100; ++i) rpg_in[i] = '0';
    setvbuf(stdout, 0, _IOLBF, 0);
}

int rpg_parms(void)
{
    return program_argc > 0 ? program_argc - 1 : 0;
}

static void parms_back(void);

int rpg_end(void)
{
    parms_back();
    fflush(stdout);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Character values                                                    */
/* ------------------------------------------------------------------ */

RpgStr rpg_s(const char *p, int len)
{
    RpgStr s;
    s.p = p;
    s.len = len;
    return s;
}

RpgStr rpg_lit(const char *p)
{
    return rpg_s(p, (int)strlen(p));
}

RpgStr rpg_cat(RpgStr a, RpgStr b)
{
    char *p = rpg_tmp(a.len + b.len);
    memcpy(p, a.p, (size_t)a.len);
    memcpy(p + a.len, b.p, (size_t)b.len);
    return rpg_s(p, a.len + b.len);
}

/* Compares as if the shorter value were padded with blanks. */
int rpg_cmp(RpgStr a, RpgStr b)
{
    int n = a.len > b.len ? a.len : b.len;
    for (int i = 0; i < n; ++i) {
        unsigned char x = i < a.len ? (unsigned char)a.p[i] : ' ';
        unsigned char y = i < b.len ? (unsigned char)b.p[i] : ' ';
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

void rpg_set_char(char *target, int length, RpgStr value)
{
    int n = value.len < length ? value.len : length;
    memmove(target, value.p, (size_t)n);
    for (int i = n; i < length; ++i) target[i] = ' ';
}

void rpg_set_vchar(int *length, char *target, int capacity, RpgStr value)
{
    int n = value.len < capacity ? value.len : capacity;
    memmove(target, value.p, (size_t)n);
    *length = n;
}

RpgStr rpg_fixlen(RpgStr value, int length)
{
    char *p = rpg_tmp(length);
    rpg_set_char(p, length, value);
    return rpg_s(p, length);
}

RpgStr rpg_maxlen(RpgStr value, int length)
{
    if (value.len > length) value.len = length;
    char *p = rpg_tmp(value.len);
    memcpy(p, value.p, (size_t)value.len);
    return rpg_s(p, value.len);
}

RpgStr rpg_triml(RpgStr s)
{
    while (s.len > 0 && s.p[0] == ' ') {
        ++s.p;
        --s.len;
    }
    return s;
}

RpgStr rpg_trimr(RpgStr s)
{
    while (s.len > 0 && s.p[s.len - 1] == ' ') --s.len;
    return s;
}

RpgStr rpg_trim(RpgStr s)
{
    return rpg_trimr(rpg_triml(s));
}

RpgStr rpg_subst(RpgStr s, long long start, long long length, int has_length)
{
    if (start < 1 || start > s.len + 1)
        rpg_error("RPG0100", "%SUBST start is outside the value", 0);
    if (!has_length) length = s.len - start + 1;
    if (length < 0 || start - 1 + length > s.len)
        rpg_error("RPG0100", "%SUBST length goes past the end of the value", 0);
    return rpg_s(s.p + start - 1, (int)length);
}

long long rpg_scan(RpgStr needle, RpgStr haystack, long long start)
{
    if (start < 1 || start > haystack.len + 1)
        rpg_error("RPG0100", "%SCAN start is outside the value", 0);
    if (needle.len == 0) return 0;
    for (long long i = start - 1; i + needle.len <= haystack.len; ++i)
        if (memcmp(haystack.p + i, needle.p, (size_t)needle.len) == 0) return i + 1;
    return 0;
}

RpgStr rpg_replace(RpgStr with, RpgStr s, long long start, long long length, int has_length)
{
    if (start < 1 || start > s.len + 1)
        rpg_error("RPG0100", "%REPLACE start is outside the value", 0);
    if (!has_length) length = with.len;
    if (length < 0 || start - 1 + length > s.len) length = s.len - (start - 1);
    int head = (int)(start - 1), tail = s.len - head - (int)length;
    char *p = rpg_tmp(head + with.len + tail);
    memcpy(p, s.p, (size_t)head);
    memcpy(p + head, with.p, (size_t)with.len);
    memcpy(p + head + with.len, s.p + head + length, (size_t)tail);
    return rpg_s(p, head + with.len + tail);
}

RpgStr rpg_xlate(RpgStr from, RpgStr to, RpgStr s)
{
    char *p = rpg_tmp(s.len);
    for (int i = 0; i < s.len; ++i) {
        char c = s.p[i];
        for (int k = 0; k < from.len; ++k)
            if (from.p[k] == c) {
                if (k < to.len) c = to.p[k];
                break;
            }
        p[i] = c;
    }
    return rpg_s(p, s.len);
}

RpgStr rpg_upper(RpgStr s)
{
    char *p = rpg_tmp(s.len);
    for (int i = 0; i < s.len; ++i) {
        char c = s.p[i];
        p[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
    }
    return rpg_s(p, s.len);
}

RpgStr rpg_lower(RpgStr s)
{
    char *p = rpg_tmp(s.len);
    for (int i = 0; i < s.len; ++i) {
        char c = s.p[i];
        p[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    }
    return rpg_s(p, s.len);
}

/* -123.45, 0.50, 7: no leading zeros, all decimal places. */
RpgStr rpg_char_num(long long value, int scale)
{
    char digits[24];
    int n = 0;
    int negative = value < 0;
    unsigned long long magnitude = negative ? 0ULL - (unsigned long long)value
                                            : (unsigned long long)value;
    do {
        digits[n++] = (char)('0' + (int)(magnitude % 10ULL));
        magnitude /= 10ULL;
    } while (magnitude != 0 || n <= scale);
    char *p = rpg_tmp(n + 2);
    int at = 0;
    if (negative) p[at++] = '-';
    while (n > 0) {
        if (n == scale) p[at++] = '.';
        p[at++] = digits[--n];
    }
    return rpg_s(p, at);
}

RpgStr rpg_char_ind(int on)
{
    return rpg_s(on ? "1" : "0", 1);
}

/*
 * %EDITC: a number laid out for a report, always the same width for one
 * variable. Codes 1-4 have no sign, J-M a trailing minus, A-D a trailing
 * CR, N-Q a minus in front of the first digit; 1, J, A, N and 3, L, C, P
 * print a zero value, the others leave it blank; 1, 2, J, K, A, B, N, O put
 * commas between thousands. X gives every digit with no point; Z the
 * digits without leading zeros, point or sign.
 */
RpgStr rpg_editc(long long value, int digits, int scale, char code)
{
    if (code >= 'a' && code <= 'z') code = (char)(code - 'a' + 'A');
    const char *codes = "1234JKLMABCDNOQPXZ";
    if (!strchr(codes, code) || code == 0) rpg_error("RPG0130", "unknown %EDITC code", 0);
    int negative = value < 0;
    unsigned long long magnitude = negative ? 0ULL - (unsigned long long)value
                                            : (unsigned long long)value;
    char d[24];
    for (int i = digits - 1; i >= 0; --i) {
        d[i] = (char)('0' + (int)(magnitude % 10ULL));
        magnitude /= 10ULL;
    }
    if (code == 'X') {
        char *p = rpg_tmp(digits);
        memcpy(p, d, (size_t)digits);
        return rpg_s(p, digits);
    }
    if (code == 'Z') {
        char *p = rpg_tmp(digits);
        int seen = 0;
        for (int i = 0; i < digits; ++i) {
            if (d[i] != '0' || i == digits - 1) seen = 1;
            p[i] = seen ? d[i] : ' ';
        }
        if (value == 0) memset(p, ' ', (size_t)digits);
        return rpg_s(p, digits);
    }
    int group = strchr("12JKABNO", code) != 0;
    int zero_shown = strchr("13JLACNP", code) != 0;
    int sign = strchr("JKLM", code) ? 1 : strchr("ABCD", code) ? 2 : strchr("NOPQ", code) ? 3 : 0;
    int whole = digits - scale;
    char *p = rpg_tmp(digits + digits / 3 + 4);
    int n = 0;
    if (sign == 3) p[n++] = ' ';
    int significant = 0;
    int first = -1;
    for (int i = 0; i < whole; ++i) {
        if (d[i] != '0') significant = 1;
        if (group && i > 0 && (whole - i) % 3 == 0) p[n++] = significant ? ',' : ' ';
        if (significant && first < 0) first = n;
        p[n++] = significant ? d[i] : ' ';
    }
    if (scale > 0) {
        if (first < 0) first = n;
        p[n++] = '.';
        for (int i = whole; i < digits; ++i) p[n++] = d[i];
    } else if (!significant) {
        p[n - 1] = '0';
        first = n - 1;
    }
    if (sign == 1) p[n++] = negative ? '-' : ' ';
    if (sign == 2) {
        p[n++] = negative ? 'C' : ' ';
        p[n++] = negative ? 'R' : ' ';
    }
    if (sign == 3 && negative) p[first - 1] = '-';
    if (value == 0 && !zero_shown) memset(p, ' ', (size_t)n);
    return rpg_s(p, n);
}

/* ------------------------------------------------------------------ */
/* Dates                                                               */
/* ------------------------------------------------------------------ */

/*
 * A date value is a day number: days since 1970-01-01 in the proleptic
 * Gregorian calendar (negative before it). A DATE variable holds its date
 * as ten characters, yyyy-mm-dd. The conversions follow the usual
 * days-from-civil arithmetic with 400-year eras.
 */
static long long days_from_civil(long long y, long long m, long long d)
{
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(long long z, int *y, int *m, int *d)
{
    z += 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    long long doe = z - era * 146097;
    long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long long mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*m <= 2));
}

static int month_days(int y, int m)
{
    static const int days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return days[m - 1];
}

#define DATE_LOW (-719162LL)  /* 0001-01-01 */
#define DATE_HIGH 2932896LL   /* 9999-12-31 */

static long long date_check(long long days)
{
    if (days < DATE_LOW || days > DATE_HIGH)
        rpg_error("RPG0113", "the date is outside 0001-01-01 to 9999-12-31", 0);
    return days;
}

static long long date_make(int y, int m, int d, const char *text, int length)
{
    if (y < 1 || y > 9999 || m < 1 || m > 12 || d < 1 || d > month_days(y, m)) {
        char detail[40];
        int n = length < 30 ? length : 30;
        memcpy(detail, text, (size_t)n);
        detail[n] = 0;
        rpg_error("RPG0112", "the value is not a valid date", detail);
    }
    return days_from_civil(y, m, d);
}

/* Digits of p[at..at+count), or -1. */
static int digits_at(const char *p, int at, int count)
{
    int v = 0;
    for (int i = 0; i < count; ++i) {
        char c = p[at + i];
        if (c < '0' || c > '9') return -1;
        v = v * 10 + (c - '0');
    }
    return v;
}

/* Two-digit years: 40-99 are 1940-1999, 00-39 are 2000-2039. */
static int century(int yy)
{
    return yy < 0 ? -1 : yy >= 40 ? 1900 + yy : 2000 + yy;
}

long long rpg_date_get(const char *p)
{
    return rpg_date_str(rpg_s(p, 10), 'I');
}

void rpg_date_put(char *p, long long days)
{
    RpgStr s = rpg_date_fmt(date_check(days), 'I');
    memcpy(p, s.p, 10);
}

/* Formats: I *ISO yyyy-mm-dd, J *JIS yyyy-mm-dd, U *USA mm/dd/yyyy,
 * E *EUR dd.mm.yyyy, Y *YMD yy/mm/dd, M *MDY mm/dd/yy, D *DMY dd/mm/yy. */
RpgStr rpg_date_fmt(long long days, int format)
{
    int y, m, d;
    civil_from_days(date_check(days), &y, &m, &d);
    char *p = rpg_tmp(10);
    int yy = y % 100;
    switch (format) {
    case 'U': sprintf(p, "%02d/%02d/%04d", m, d, y); return rpg_s(p, 10);
    case 'E': sprintf(p, "%02d.%02d.%04d", d, m, y); return rpg_s(p, 10);
    case 'Y': sprintf(p, "%02d/%02d/%02d", yy, m, d); return rpg_s(p, 8);
    case 'M': sprintf(p, "%02d/%02d/%02d", m, d, yy); return rpg_s(p, 8);
    case 'D': sprintf(p, "%02d/%02d/%02d", d, m, yy); return rpg_s(p, 8);
    }
    sprintf(p, "%04d-%02d-%02d", y, m, d);
    return rpg_s(p, 10);
}

long long rpg_date_str(RpgStr s, int format)
{
    const char *p = s.p;
    int n = s.len;
    while (n > 0 && p[n - 1] == ' ') --n;
    int y = -1, m = -1, d = -1;
    int sep = n == 10 ? 1 : 0;
    if (format == 'Y' || format == 'M' || format == 'D') {
        if (n == 8) sep = 1;
        else if (n != 6) sep = -1;
        int w = sep ? 3 : 2;
        if (sep >= 0) {
            int a = digits_at(p, 0, 2), b = digits_at(p, w, 2), c = digits_at(p, 2 * w, 2);
            if (format == 'Y') y = century(a), m = b, d = c;
            else if (format == 'M') m = a, d = b, y = century(c);
            else d = a, m = b, y = century(c);
        }
    } else if (n == 10 || n == 8) {
        if (format == 'U' || format == 'E') {
            int a = digits_at(p, 0, 2), b = digits_at(p, sep ? 3 : 2, 2);
            y = digits_at(p, sep ? 6 : 4, 4);
            if (format == 'U') m = a, d = b;
            else d = a, m = b;
        } else {
            y = digits_at(p, 0, 4);
            m = digits_at(p, sep ? 5 : 4, 2);
            d = digits_at(p, sep ? 8 : 6, 2);
        }
    }
    return date_make(y, m, d, p, s.len);
}

long long rpg_date_num(long long value, int format)
{
    char text[24];
    int width = format == 'Y' || format == 'M' || format == 'D' ? 6 : 8;
    if (value < 0) value = -value * 1000000000LL; /* never a date */
    snprintf(text, sizeof(text), "%0*lld", width, value);
    return rpg_date_str(rpg_s(text, (int)strlen(text)), format);
}

long long rpg_date_tonum(long long days, int format)
{
    RpgStr s = rpg_date_fmt(days, format);
    long long v = 0;
    for (int i = 0; i < s.len; ++i)
        if (s.p[i] >= '0' && s.p[i] <= '9') v = v * 10 + (s.p[i] - '0');
    return v;
}

long long rpg_date_today(void)
{
    time_t now = time(0);
    if (now < 0) rpg_error("RPG0114", "the system has no clock", 0);
    return (long long)now / 86400;
}

/* unit 'D' days, 'M' months, 'Y' years. Adding months keeps the day of
 * the month, or uses the month's last day when it is shorter. */
long long rpg_date_add(long long days, long long count, int unit)
{
    if (unit == 'D') return date_check(rpg_add(days, count));
    if (unit == 'Y') count = rpg_mul(count, 12, 0);
    int y, m, d;
    civil_from_days(date_check(days), &y, &m, &d);
    long long months = (long long)y * 12 + (m - 1) + count;
    if (months < 12 || months > 9999LL * 12 + 11)
        rpg_error("RPG0113", "the date is outside 0001-01-01 to 9999-12-31", 0);
    y = (int)(months / 12);
    m = (int)(months % 12) + 1;
    if (d > month_days(y, m)) d = month_days(y, m);
    return days_from_civil(y, m, d);
}

/* Whole days, months or years from b to a (negative when a is earlier). */
long long rpg_date_diff(long long a, long long b, int unit)
{
    if (unit == 'D') return a - b;
    int ya, ma, da, yb, mb, db;
    civil_from_days(a, &ya, &ma, &da);
    civil_from_days(b, &yb, &mb, &db);
    long long months = ((long long)ya * 12 + ma) - ((long long)yb * 12 + mb);
    if (a >= b && months > 0 && da < db) --months;
    if (a < b && months < 0 && da > db) ++months;
    return unit == 'Y' ? months / 12 : months;
}

long long rpg_date_part(long long days, int unit)
{
    int y, m, d;
    civil_from_days(date_check(days), &y, &m, &d);
    return unit == 'Y' ? y : unit == 'M' ? m : d;
}

/* ------------------------------------------------------------------ */
/* Calling other programs                                              */
/* ------------------------------------------------------------------ */

void rpg_parm_set(RpgParm *parm, RpgStr value)
{
    int n = value.len < RPG_PARM_BYTES ? value.len : RPG_PARM_BYTES;
    memcpy(parm->d, value.p, (size_t)n);
    parm->len = n;
}

RpgStr rpg_parm_get(RpgParm *parm)
{
    return rpg_s(parm->d, parm->len);
}

/*
 * This program's own parameters, kept so that rpg_end can hand their
 * final values back to a calling program: CHAR and VARCHAR variables by
 * address, numbers through rpg_parm_bind_num.
 */
static struct {
    int kind; /* 0 none, 'C' CHAR, 'V' VARCHAR, 'N' number */
    char *text;
    int *length;
    int size;
    long long *number;
    int scale;
} own_parms[4];

static void parms_back(void)
{
    for (int i = 0; i < 4 && i < rpg_parms(); ++i) {
        char buffer[RPG_PARM_BYTES];
        RpgStr v;
        switch (own_parms[i].kind) {
        case 'C': v = rpg_s(own_parms[i].text, own_parms[i].size); break;
        case 'V': v = rpg_s(own_parms[i].text, *own_parms[i].length); break;
        case 'N': v = rpg_char_num(*own_parms[i].number, own_parms[i].scale); break;
        default: continue;
        }
        int n = v.len < RPG_PARM_BYTES ? v.len : RPG_PARM_BYTES;
        memcpy(buffer, v.p, (size_t)n);
#ifdef __OPEN400I__
        __syscall(29, (long)i, (long)buffer, (long)n);
#else
        const char *back = getenv("RPG_HOST_BACK");
        FILE *f = back ? fopen(back, "a") : 0;
        if (f) {
            fprintf(f, "%d %d\n", i, n);
            fwrite(buffer, 1, (size_t)n, f);
            fputc('\n', f);
            fclose(f);
        }
#endif
    }
}

void rpg_parm_bind_num(int index, long long *variable, int scale)
{
    if (index < 0 || index >= 4) return;
    own_parms[index].kind = 'N';
    own_parms[index].number = variable;
    own_parms[index].scale = scale;
}

#ifndef __OPEN400I__
#include <sys/wait.h>
#include <unistd.h>
#endif

void rpg_call(const char *program, RpgParm *parms, int count)
{
    char name[16];
    int n = 0;
    while (program[n] && n < 10) {
        char c = program[n];
        name[n++] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
    }
    name[n] = 0;
    fflush(stdout);
#ifdef __OPEN400I__
    /* CALL_PROGRAM (28): {address, length, capacity} for each parameter;
     * the called program's values come back with their new lengths. */
    unsigned long vec[4][3];
    for (int i = 0; i < count; ++i) {
        vec[i][0] = (unsigned long)parms[i].d;
        vec[i][1] = (unsigned long)parms[i].len;
        vec[i][2] = RPG_PARM_BYTES;
    }
    long status = __syscall(28, (long)name, (long)n, (long)vec, (long)count);
    if (status == -2) rpg_error("RPG0211", "the program to call was not found", name);
    if (status < 0) rpg_error("RPG0212", "the program could not be called", name);
    if (status > 0) rpg_error("RPG0202", "the called program ended with an error", name);
    for (int i = 0; i < count; ++i)
        parms[i].len = vec[i][1] < RPG_PARM_BYTES ? (int)vec[i][1] : RPG_PARM_BYTES;
#else
    /* Host model: the program is NAME (lower case) in RPG_HOST_PROGRAMS,
     * run with the parameters as arguments; it writes their final values
     * to the file named by RPG_HOST_BACK. */
    const char *dir = getenv("RPG_HOST_PROGRAMS");
    char path[512], back[512], args[4][RPG_PARM_BYTES + 1];
    char lower[16];
    for (int i = 0; i <= n; ++i) lower[i] = name[i] >= 'A' && name[i] <= 'Z' ? (char)(name[i] + 32) : name[i];
    snprintf(path, sizeof(path), "%s/%s", dir ? dir : ".", lower);
    snprintf(back, sizeof(back), "%s/.back-%d", dir ? dir : ".", (int)getpid());
    remove(back);
    if (access(path, X_OK) != 0) rpg_error("RPG0211", "the program to call was not found", name);
    char *argv[6];
    argv[0] = path;
    for (int i = 0; i < count; ++i) {
        memcpy(args[i], parms[i].d, (size_t)parms[i].len);
        args[i][parms[i].len] = 0;
        argv[i + 1] = args[i];
    }
    argv[count + 1] = 0;
    pid_t pid = fork();
    if (pid == 0) {
        setenv("RPG_HOST_BACK", back, 1);
        execv(path, argv);
        _exit(127);
    }
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) < 0) rpg_error("RPG0212", "the program could not be called", name);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        remove(back);
        rpg_error("RPG0202", "the called program ended with an error", name);
    }
    FILE *f = fopen(back, "r");
    int index, length;
    while (f && fscanf(f, "%d %d", &index, &length) == 2) {
        fgetc(f);
        char buffer[RPG_PARM_BYTES];
        if (length < 0 || length > RPG_PARM_BYTES || fread(buffer, 1, (size_t)length, f) != (size_t)length) break;
        fgetc(f);
        if (index >= 0 && index < count) {
            memcpy(parms[index].d, buffer, (size_t)length);
            parms[index].len = length;
        }
    }
    if (f) fclose(f);
    remove(back);
#endif
}

static void keep_parm(int index, int kind, char *text, int *length, int size)
{
    if (index < 0 || index >= 4) return;
    own_parms[index].kind = kind;
    own_parms[index].text = text;
    own_parms[index].length = length;
    own_parms[index].size = size;
}

/*
 * %EDITW: the edit word's digit part runs up to its first letter or '-'.
 * There, blanks (and a '*' in the first place, which also makes '*' the
 * fill character) are digit positions, filled from the right with the
 * number's digits (decimal places included; the point is a constant of
 * the word). Zeros on the left are suppressed up to the first nonzero
 * digit, or up to the word's first '0', which is a digit position too and
 * ends suppression there. A constant (',', '.', '/'...) in the suppressed
 * part becomes the fill character; '&' is always a blank. The rest of the
 * word shows as written, except that "CR" and "-" right after the digit
 * part show only for a negative number.
 */
RpgStr rpg_editw(long long value, const char *word, int length)
{
    int negative = value < 0;
    unsigned long long m = negative ? 0ULL - (unsigned long long)value : (unsigned long long)value;
    int body = 0, positions = 0, zero_at = -1;
    while (body < length && word[body] != '-' && !((word[body] | 0x20) >= 'a' && (word[body] | 0x20) <= 'z')) {
        char ch = word[body];
        if (ch == ' ' || (body == 0 && ch == '*')) ++positions;
        else if (ch == '0' && zero_at < 0) zero_at = body, ++positions;
        ++body;
    }
    char digits[64];
    for (int i = positions - 1; i >= 0; --i) {
        digits[i] = (char)('0' + (int)(m % 10ULL));
        m /= 10ULL;
    }
    if (m != 0) rpg_error("RPG0103", "the value has more digits than the edit word", 0);
    char fill = word[0] == '*' ? '*' : ' ';
    char *p = rpg_tmp(length);
    int next = 0, shown = 0;
    for (int i = 0; i < body; ++i) {
        char ch = word[i];
        int digit = ch == ' ' || (i == 0 && ch == '*') || i == zero_at;
        if (digit) {
            char d = digits[next++];
            if (d != '0' || i == zero_at || next == positions) shown = 1;
            p[i] = shown ? d : fill;
        } else if (ch == '&') {
            p[i] = ' ';
        } else {
            p[i] = shown ? ch : fill;
        }
    }
    int i = body;
    if (i + 1 < length && word[i] == 'C' && word[i + 1] == 'R') {
        p[i] = negative ? 'C' : ' ';
        p[i + 1] = negative ? 'R' : ' ';
        i += 2;
    } else if (i < length && word[i] == '-') {
        p[i] = negative ? '-' : ' ';
        ++i;
    }
    for (; i < length; ++i) p[i] = word[i] == '&' ? ' ' : word[i];
    return rpg_s(p, length);
}

long long rpg_check(RpgStr allowed, RpgStr s, long long start)
{
    if (start < 1 || start > s.len + 1) rpg_error("RPG0100", "%CHECK start is outside the value", 0);
    for (long long i = start - 1; i < s.len; ++i)
        if (!memchr(allowed.p, s.p[i], (size_t)allowed.len)) return i + 1;
    return 0;
}

long long rpg_checkr(RpgStr allowed, RpgStr s, long long start)
{
    if (start == 0) start = s.len;
    if (start < 1 || start > s.len) return 0;
    for (long long i = start - 1; i >= 0; --i)
        if (!memchr(allowed.p, s.p[i], (size_t)allowed.len)) return i + 1;
    return 0;
}

RpgStr rpg_scanrpl(RpgStr from, RpgStr to, RpgStr s)
{
    if (from.len == 0) return s;
    int count = 0;
    for (int i = 0; i + from.len <= s.len;)
        if (memcmp(s.p + i, from.p, (size_t)from.len) == 0) {
            ++count;
            i += from.len;
        } else {
            ++i;
        }
    int length = s.len + count * (to.len - from.len);
    char *p = rpg_tmp(length);
    int n = 0;
    for (int i = 0; i < s.len;) {
        if (i + from.len <= s.len && memcmp(s.p + i, from.p, (size_t)from.len) == 0) {
            memcpy(p + n, to.p, (size_t)to.len);
            n += to.len;
            i += from.len;
        } else {
            p[n++] = s.p[i++];
        }
    }
    return rpg_s(p, n);
}

/* A number written as text (blanks around, maybe a sign and a point). */
long long rpg_num_str(RpgStr s, int scale)
{
    s = rpg_trim(s);
    int i = 0, negative = 0, decimals = -1, digits = 0;
    long long value = 0;
    if (i < s.len && (s.p[i] == '-' || s.p[i] == '+')) negative = s.p[i++] == '-';
    for (; i < s.len; ++i) {
        char c = s.p[i];
        if ((c == '.' || c == ',') && decimals < 0) {
            decimals = 0;
            continue;
        }
        if (c < '0' || c > '9') {
            char shown[40];
            snprintf(shown, sizeof(shown), "'%.*s'", s.len > 30 ? 30 : s.len, s.p);
            rpg_error("RPG0105", "the value is not a number", shown);
        }
        if (decimals >= 0) {
            if (decimals == scale) continue; /* extra decimal places are cut */
            ++decimals;
        }
        if (++digits > 18) rpg_error("RPG0103", "the number has more than 18 digits", 0);
        value = value * 10 + (c - '0');
    }
    if (digits == 0) rpg_error("RPG0105", "the value is not a number", "blank");
    if (decimals < 0) decimals = 0;
    value = rpg_up(value, scale - decimals);
    return negative ? -value : value;
}

void rpg_dsply(RpgStr s)
{
    printf("DSPLY  %.*s\n", s.len, s.p);
}

/* DSPLY with a response: shows the text, then reads one line (console
 * input on Open400i, stdin on the host). */
RpgStr rpg_dsply_reply(RpgStr s)
{
    rpg_dsply(s);
    fflush(stdout);
    char *line = rpg_tmp(256);
    int n;
#ifdef __OPEN400I__
    n = (int)__syscall(27, (long)line, 255L);
    if (n < 0) n = 0;
#else
    if (!fgets(line, 256, stdin)) line[0] = 0;
    n = (int)strcspn(line, "\r\n");
#endif
    return rpg_s(line, n);
}

/* ------------------------------------------------------------------ */
/* Numbers                                                             */
/* ------------------------------------------------------------------ */

static void overflow(void)
{
    rpg_error("RPG0103", "the result has more than 18 digits", 0);
}

long long rpg_add(long long a, long long b)
{
    long long r = a + b;
    if (r > LIMIT || r < -LIMIT) overflow();
    return r;
}

long long rpg_sub(long long a, long long b)
{
    long long r = a - b;
    if (r > LIMIT || r < -LIMIT) overflow();
    return r;
}

long long rpg_neg(long long a)
{
    return -a;
}

long long rpg_abs(long long a)
{
    return a < 0 ? -a : a;
}

long long rpg_up(long long value, int places)
{
    while (places-- > 0) {
        if (value > LIMIT / 10 || value < -(LIMIT / 10)) overflow();
        value *= 10;
    }
    return value;
}

long long rpg_down(long long value, int places)
{
    while (places-- > 0) value /= 10;
    return value;
}

long long rpg_round(long long value, int places)
{
    if (places <= 0) return rpg_up(value, -places);
    while (places-- > 1) value /= 10;
    long long last = value % 10;
    value /= 10;
    if (last >= 5) ++value;
    if (last <= -5) --value;
    return value;
}

/* 128-bit helpers on four 32-bit limbs, most significant first. */
typedef struct {
    unsigned long long limb[4];
} Wide;

static Wide wide_from(unsigned long long v)
{
    Wide w;
    w.limb[0] = 0;
    w.limb[1] = 0;
    w.limb[2] = v >> 32;
    w.limb[3] = v & 0xffffffffULL;
    return w;
}

static Wide wide_mul_small(Wide w, unsigned long long m)
{
    unsigned long long carry = 0;
    for (int i = 3; i >= 0; --i) {
        unsigned long long t = w.limb[i] * m + carry;
        w.limb[i] = t & 0xffffffffULL;
        carry = t >> 32;
    }
    if (carry != 0) overflow();
    return w;
}

static Wide wide_div_small(Wide w, unsigned long long d)
{
    unsigned long long r = 0;
    for (int i = 0; i < 4; ++i) {
        unsigned long long cur = (r << 32) | w.limb[i];
        w.limb[i] = cur / d;
        r = cur % d;
    }
    return w;
}

static Wide wide_mul(unsigned long long a, unsigned long long b)
{
    Wide w = wide_from(0);
    unsigned long long a1 = a >> 32, a0 = a & 0xffffffffULL;
    unsigned long long b1 = b >> 32, b0 = b & 0xffffffffULL;
    unsigned long long p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    unsigned long long mid = (p00 >> 32) + (p01 & 0xffffffffULL) + (p10 & 0xffffffffULL);
    w.limb[3] = p00 & 0xffffffffULL;
    w.limb[2] = mid & 0xffffffffULL;
    unsigned long long high = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
    w.limb[1] = high & 0xffffffffULL;
    w.limb[0] = high >> 32;
    return w;
}

static long long wide_result(Wide w, int negative)
{
    if (w.limb[0] != 0 || w.limb[1] != 0) overflow();
    unsigned long long v = (w.limb[2] << 32) | w.limb[3];
    if (v > (unsigned long long)LIMIT) overflow();
    return negative ? -(long long)v : (long long)v;
}

/* a * b, then `drop` decimal places cut off. */
long long rpg_mul(long long a, long long b, int drop)
{
    int negative = (a < 0) != (b < 0);
    Wide w = wide_mul((unsigned long long)rpg_abs(a), (unsigned long long)rpg_abs(b));
    while (drop-- > 0) w = wide_div_small(w, 10);
    return wide_result(w, negative);
}

/* a * 10^raise / b, truncated. */
long long rpg_div(long long a, long long b, int raise)
{
    if (b == 0) rpg_error("RPG0102", "division by zero", 0);
    int negative = (a < 0) != (b < 0);
    Wide w = wide_from((unsigned long long)rpg_abs(a));
    while (raise-- > 0) w = wide_mul_small(w, 10);
    unsigned long long d = (unsigned long long)rpg_abs(b);
    Wide q = wide_from(0);
    unsigned long long r = 0;
    for (int bit = 127; bit >= 0; --bit) {
        unsigned long long limb = w.limb[3 - bit / 32];
        r = (r << 1) | ((limb >> (bit % 32)) & 1ULL);
        if (r >= d) {
            r -= d;
            q.limb[3 - bit / 32] |= 1ULL << (bit % 32);
        }
    }
    return wide_result(q, negative);
}

long long rpg_rem(long long a, long long b)
{
    if (b == 0) rpg_error("RPG0102", "division by zero", 0);
    return a % b;
}

long long rpg_idiv(long long a, long long b)
{
    if (b == 0) rpg_error("RPG0102", "division by zero", 0);
    return a / b;
}

long long rpg_fit(long long value, int digits, const char *name)
{
    if (digits < 19) {
        long long limit = 1;
        for (int i = 0; i < digits; ++i) limit *= 10;
        if (value >= limit || value <= -limit)
            rpg_error("RPG0103", "the value does not fit in the target", name);
    }
    return value;
}

long long rpg_ix(long long index, int dim)
{
    if (index < 1 || index > dim) {
        char shown[32];
        snprintf(shown, sizeof(shown), "%lld of %d", index, dim);
        rpg_error("RPG0121", "array index out of range", shown);
    }
    return index;
}

static void bad_data(void)
{
    rpg_error("RPG0107", "a number subfield holds bytes that are not a number", 0);
}

long long rpg_get_num(const char *p, char store, int digits, int bytes)
{
    const unsigned char *u = (const unsigned char *)p;
    long long value = 0;
    if (store == 'I') {
        unsigned long long raw = 0;
        for (int i = 0; i < bytes; ++i) raw = (raw << 8) | u[i];
        if (bytes < 8 && (u[0] & 0x80)) raw |= ~0ULL << (bytes * 8);
        return (long long)raw;
    }
    if (store == 'P') {
        int n = digits / 2 + 1;
        for (int i = 0; i < n; ++i) {
            int high = u[i] >> 4, low = u[i] & 15;
            if (high > 9) bad_data();
            value = value * 10 + high;
            if (i < n - 1) {
                if (low > 9) bad_data();
                value = value * 10 + low;
            } else {
                if (low < 10) bad_data();
                if (low == 0xD || low == 0xB) value = -value;
            }
        }
        return value;
    }
    int negative = 0;
    for (int i = 0; i < digits; ++i) {
        char c = p[i];
        if (i == digits - 1 && c >= 'p' && c <= 'y') {
            negative = 1;
            c = (char)('0' + (c - 'p'));
        }
        if (c < '0' || c > '9') bad_data();
        value = value * 10 + (c - '0');
    }
    return negative ? -value : value;
}

void rpg_put_num(char *p, char store, int digits, int bytes, long long value)
{
    unsigned char *u = (unsigned char *)p;
    if (store == 'I') {
        unsigned long long raw = (unsigned long long)value;
        for (int i = bytes - 1; i >= 0; --i) {
            u[i] = (unsigned char)(raw & 0xff);
            raw >>= 8;
        }
        return;
    }
    int negative = value < 0;
    unsigned long long m = negative ? 0ULL - (unsigned long long)value : (unsigned long long)value;
    if (store == 'P') {
        int n = digits / 2 + 1;
        u[n - 1] = (unsigned char)(((m % 10) << 4) | (negative ? 0xD : 0xF));
        m /= 10;
        for (int i = n - 2; i >= 0; --i) {
            int low = (int)(m % 10);
            m /= 10;
            int high = (int)(m % 10);
            m /= 10;
            u[i] = (unsigned char)((high << 4) | low);
        }
        return;
    }
    for (int i = digits - 1; i >= 0; --i) {
        p[i] = (char)('0' + (int)(m % 10));
        m /= 10;
    }
    if (negative) p[digits - 1] = (char)('p' + (p[digits - 1] - '0'));
}

/* ------------------------------------------------------------------ */
/* Program parameters                                                  */
/* ------------------------------------------------------------------ */

static RpgStr parameter(int index)
{
    if (index + 1 < program_argc && program_argv[index + 1])
        return rpg_lit(program_argv[index + 1]);
    return rpg_s("", 0);
}

static void parms_back(void);
static void keep_parm(int index, int kind, char *text, int *length, int size);

void rpg_parm_char(int index, char *target, int length)
{
    rpg_set_char(target, length, parameter(index));
    keep_parm(index, 'C', target, 0, length);
}

void rpg_parm_vchar(int index, int *length, char *target, int capacity)
{
    rpg_set_vchar(length, target, capacity, parameter(index));
    keep_parm(index, 'V', target, length, capacity);
}

long long rpg_parm_num(int index, int scale)
{
    RpgStr s = rpg_trim(parameter(index));
    return s.len == 0 ? 0 : rpg_num_str(s, scale);
}

/* ------------------------------------------------------------------ */
/* Record files                                                        */
/* ------------------------------------------------------------------ */

long long rpg_get_snum(const char *p, int length)
{
    long long value = 0;
    int negative = 0;
    for (int i = 0; i < length; ++i) {
        if (p[i] == '-') negative = 1;
        else if (p[i] >= '0' && p[i] <= '9') value = value * 10 + (p[i] - '0');
    }
    return negative ? -value : value;
}

void rpg_put_snum(char *p, int length, long long value, const char *name)
{
    char digits[24];
    int n = 0;
    unsigned long long magnitude = value < 0 ? 0ULL - (unsigned long long)value
                                             : (unsigned long long)value;
    do {
        digits[n++] = (char)('0' + (int)(magnitude % 10ULL));
        magnitude /= 10ULL;
    } while (magnitude != 0);
    if (n + (value < 0 ? 1 : 0) > length)
        rpg_error("RPG0103", "the value does not fit in the record field", name);
    int at = 0;
    if (value < 0) p[at++] = '-';
    while (at + n < length) p[at++] = '0';
    while (n > 0) p[at++] = digits[--n];
}

void rpg_put_text(char *p, int length, RpgStr value)
{
    rpg_set_char(p, length, value);
}

#ifdef __OPEN400I__
static int sys_describe(const char *name, unsigned char *out, int capacity)
{
    return (int)__syscall(SYS_RECORD_DESCRIBE, (long)name, (long)strlen(name), (long)out,
                          (long)capacity);
}

static int sys_read(const char *name, int rrn, char *out, int capacity)
{
    return (int)__syscall(SYS_RECORD_READ, (long)name, (long)strlen(name), (long)rrn,
                          (long)out, (long)capacity);
}

static int sys_read_key(int call, const char *name, const char *key, int key_length, char *out,
                        int capacity)
{
    return (int)__syscall(call == 0 ? SYS_RECORD_READ_KEY : SYS_RECORD_READ_NEXT, (long)name,
                          (long)strlen(name), (long)key, (long)key_length, (long)out,
                          (long)capacity);
}

static int sys_add(const char *name, const char *data, int length)
{
    return (int)__syscall(SYS_RECORD_ADD, (long)name, (long)strlen(name), (long)data,
                          (long)length);
}

static int sys_update(const char *name, int rrn, const char *data, int length)
{
    return (int)__syscall(SYS_RECORD_UPDATE, (long)name, (long)strlen(name), (long)rrn,
                          (long)data, (long)length);
}

static int sys_delete(const char *name, int rrn)
{
    return (int)__syscall(SYS_RECORD_DELETE, (long)name, (long)strlen(name), (long)rrn);
}
#else
/*
 * Host stand-in for record files: LIB/FILE is the text file LIB.FILE.pf in
 * $RPG_HOST_FILES (or the current folder). Line 1: the key length and the
 * fields as NAME:TYPE:LENGTH; then one line per slot, '1' (live) or '0'
 * (deleted) followed by the record.
 */
#define HOST_SLOTS 512
static struct {
    char path[256];
    int keylen, rcdlen, nfields, slots;
    char fname[16][11];
    char ftype[16];
    int flen[16];
    char status[HOST_SLOTS];
    char data[HOST_SLOTS][RPG_RECORD_MAX];
} host;

static int host_load(const char *name)
{
    const char *dir = getenv("RPG_HOST_FILES");
    snprintf(host.path, sizeof(host.path), "%s/", dir ? dir : ".");
    size_t at = strlen(host.path);
    for (const char *p = name; *p && at + 4 < sizeof(host.path); ++p)
        host.path[at++] = *p == '/' ? '.' : *p;
    strcpy(host.path + at, ".pf");
    FILE *f = fopen(host.path, "r");
    if (!f) return -2;
    char line[512];
    host.nfields = host.rcdlen = host.slots = 0;
    if (!fgets(line, sizeof(line), f)) {
        fclose(f);
        return -74;
    }
    char *tok = strtok(line, " \n");
    host.keylen = tok ? atoi(tok) : 0;
    while ((tok = strtok(0, " \n")) != 0 && host.nfields < 16) {
        char *c1 = strchr(tok, ':');
        char *c2 = c1 ? strchr(c1 + 1, ':') : 0;
        if (!c2) break;
        int i = host.nfields++;
        memset(host.fname[i], ' ', 10);
        host.fname[i][10] = 0;
        memcpy(host.fname[i], tok, (size_t)(c1 - tok) > 10 ? 10 : (size_t)(c1 - tok));
        host.ftype[i] = c1[1];
        host.flen[i] = atoi(c2 + 1);
        host.rcdlen += host.flen[i];
    }
    while (fgets(line, sizeof(line), f) && host.slots < HOST_SLOTS) {
        size_t n = strcspn(line, "\n");
        host.status[host.slots] = line[0] == '1';
        memset(host.data[host.slots], ' ', RPG_RECORD_MAX);
        if (n > 1) memcpy(host.data[host.slots], line + 1, n - 1 > (size_t)host.rcdlen ? (size_t)host.rcdlen : n - 1);
        ++host.slots;
    }
    fclose(f);
    return 0;
}

static int host_save(void)
{
    FILE *f = fopen(host.path, "w");
    if (!f) return -5;
    fprintf(f, "%d", host.keylen);
    for (int i = 0; i < host.nfields; ++i) {
        int n = 10;
        while (n > 0 && host.fname[i][n - 1] == ' ') --n;
        fprintf(f, " %.*s:%c:%d", n, host.fname[i], host.ftype[i], host.flen[i]);
    }
    fprintf(f, "\n");
    for (int s = 0; s < host.slots; ++s)
        fprintf(f, "%c%.*s\n", host.status[s] ? '1' : '0', host.rcdlen, host.data[s]);
    fclose(f);
    return 0;
}

static int sys_describe(const char *name, unsigned char *out, int capacity)
{
    int r = host_load(name);
    if (r) return r;
    if (capacity < 8 + 16 * host.nfields) return -75;
    out[0] = (unsigned char)(host.rcdlen >> 8);
    out[1] = (unsigned char)host.rcdlen;
    out[2] = 0;
    out[3] = (unsigned char)host.keylen;
    out[4] = 0;
    out[5] = (unsigned char)host.nfields;
    out[6] = (unsigned char)(host.slots >> 8);
    out[7] = (unsigned char)host.slots;
    int offset = 0;
    for (int i = 0; i < host.nfields; ++i) {
        unsigned char *e = out + 8 + 16 * i;
        memcpy(e, host.fname[i], 10);
        e[10] = (unsigned char)host.ftype[i];
        e[11] = (unsigned char)host.flen[i];
        e[12] = (unsigned char)(offset >> 8);
        e[13] = (unsigned char)offset;
        e[14] = e[15] = 0;
        offset += host.flen[i];
    }
    return host.nfields;
}

static int sys_read(const char *name, int rrn, char *out, int capacity)
{
    int r = host_load(name);
    if (r) return r;
    if (rrn < 1 || rrn > host.slots || !host.status[rrn - 1]) return -61;
    if (capacity < host.rcdlen) return -75;
    memcpy(out, host.data[rrn - 1], (size_t)host.rcdlen);
    return host.rcdlen;
}

static int host_find(const char *key, int greater)
{
    int best = 0;
    for (int s = 1; s <= host.slots; ++s) {
        if (!host.status[s - 1]) continue;
        int c = key ? memcmp(host.data[s - 1], key, (size_t)host.keylen) : 1;
        if (!greater) {
            if (c == 0) return s;
            continue;
        }
        if (c <= 0) continue;
        if (best == 0 || memcmp(host.data[s - 1], host.data[best - 1], (size_t)host.keylen) < 0)
            best = s;
    }
    return best;
}

static int sys_read_key(int call, const char *name, const char *key, int key_length, char *out,
                        int capacity)
{
    int r = host_load(name);
    if (r) return r;
    if (host.keylen == 0 || key_length > host.keylen) return -22;
    char padded[RPG_RECORD_MAX];
    memset(padded, ' ', sizeof(padded));
    memcpy(padded, key, (size_t)key_length);
    int s = host_find(call == 1 && key_length == 0 ? 0 : padded, call == 1);
    if (s == 0) return -61;
    memcpy(out, host.data[s - 1], (size_t)host.rcdlen);
    (void)capacity;
    return s;
}

static int host_checks(const char *rec, int self)
{
    int offset = 0;
    for (int i = 0; i < host.nfields; ++i) {
        if (host.ftype[i] == 'S') {
            for (int k = 0; k < host.flen[i]; ++k) {
                char c = rec[offset + k];
                if (!((c >= '0' && c <= '9') || (k == 0 && c == '-'))) return -22;
            }
        }
        offset += host.flen[i];
    }
    if (host.keylen)
        for (int s = 1; s <= host.slots; ++s)
            if (s != self && host.status[s - 1] &&
                memcmp(host.data[s - 1], rec, (size_t)host.keylen) == 0)
                return -17;
    return 0;
}

static int sys_add(const char *name, const char *data, int length)
{
    int r = host_load(name);
    if (r) return r;
    if (length > host.rcdlen) return -90;
    if (host.slots == HOST_SLOTS) return -28;
    char rec[RPG_RECORD_MAX];
    memset(rec, ' ', sizeof(rec));
    memcpy(rec, data, (size_t)length);
    if ((r = host_checks(rec, 0)) != 0) return r;
    memcpy(host.data[host.slots], rec, sizeof(rec));
    host.status[host.slots++] = 1;
    host_save();
    return host.slots;
}

static int sys_update(const char *name, int rrn, const char *data, int length)
{
    int r = host_load(name);
    if (r) return r;
    if (rrn < 1 || rrn > host.slots || !host.status[rrn - 1]) return -61;
    char rec[RPG_RECORD_MAX];
    memset(rec, ' ', sizeof(rec));
    memcpy(rec, data, (size_t)length);
    if ((r = host_checks(rec, rrn)) != 0) return r;
    memcpy(host.data[rrn - 1], rec, sizeof(rec));
    host_save();
    return 0;
}

static int sys_delete(const char *name, int rrn)
{
    int r = host_load(name);
    if (r) return r;
    if (rrn < 1 || rrn > host.slots || !host.status[rrn - 1]) return -61;
    host.status[rrn - 1] = 0;
    host_save();
    return 0;
}
#endif

static void file_error(RpgFile *f, const char *what, int code)
{
    char detail[64];
    snprintf(detail, sizeof(detail), "%s (%s), code %d", f->rpgname, f->name, code);
    const char *id = "RPG1211";
    const char *text = "the file operation failed";
    if (code == -2) text = "the record file does not exist";
    else if (code == -13) text = "not authorized to the record file";
    else if (code == -17) { id = "RPG1021"; text = "a record with that key already exists"; }
    else if (code == -22) text = "the record does not fit the file's fields";
    else if (code == -28) text = "the record file is full";
    else if (code == -74) text = "not a record file";
    (void)what;
    rpg_error(id, text, detail);
}

/* Sequential and keyed reads; positions after the record read. */
void rpg_f_read(RpgFile *f)
{
    rpg_last_file = f;
    int r;
    if (f->keylen > 0) {
        if (f->positioned) {
            r = sys_read_key(0, f->name, f->key, f->keylen, f->rec, RPG_RECORD_MAX);
            if (r == -61) r = sys_read_key(1, f->name, f->key, f->keylen, f->rec, RPG_RECORD_MAX);
        } else {
            r = sys_read_key(1, f->name, f->key, f->keyset ? f->keylen : 0, f->rec,
                             RPG_RECORD_MAX);
        }
        f->positioned = 0;
        if (r > 0) {
            memcpy(f->key, f->rec, (size_t)f->keylen);
            f->keyset = 1;
        }
    } else {
        unsigned char desc[8 + 16 * 8];
        int slots = -1;
        r = -61;
        for (int rrn = f->rrn + 1;; ++rrn) {
            r = sys_read(f->name, rrn, f->rec, RPG_RECORD_MAX);
            if (r != -61) {
                if (r > 0) r = rrn;
                break;
            }
            /* A deleted record or the end: the description has the slot count. */
            if (slots < 0) {
                int d = sys_describe(f->name, desc, (int)sizeof(desc));
                slots = d < 0 ? 0 : (desc[6] << 8) | desc[7];
            }
            if (rrn >= slots) break;
        }
        if (r == -61) f->rrn = 0x7fffffff;
    }
    if (r == -61) {
        f->eof = 1;
        f->found = 0;
        return;
    }
    if (r < 0) file_error(f, "READ", r);
    f->rrn = r;
    f->eof = 0;
    f->found = 1;
}

void rpg_f_chain(RpgFile *f, const char *key)
{
    rpg_last_file = f;
    int r = sys_read_key(0, f->name, key, f->keylen, f->rec, RPG_RECORD_MAX);
    if (r == -61) {
        f->found = 0;
        return;
    }
    if (r < 0) file_error(f, "CHAIN", r);
    f->rrn = r;
    f->found = 1;
    f->eof = 0;
    f->positioned = 0;
    memcpy(f->key, f->rec, (size_t)f->keylen);
    f->keyset = 1;
}

void rpg_f_setll(RpgFile *f, const char *key, int mode)
{
    rpg_last_file = f;
    f->eof = 0;
    if (f->keylen == 0) {
        f->rrn = mode == RPG_SETLL_END ? 0x7fffffff : 0;
        return;
    }
    f->positioned = 0;
    f->keyset = 0;
    if (mode == RPG_SETLL_START) return;
    if (mode == RPG_SETLL_END) {
        memset(f->key, 0xff, (size_t)f->keylen);
        f->keyset = 1;
        return;
    }
    memcpy(f->key, key, (size_t)f->keylen);
    f->positioned = 1;
    char probe[RPG_RECORD_MAX];
    int r = sys_read_key(0, f->name, key, f->keylen, probe, RPG_RECORD_MAX);
    if (r == -61) r = sys_read_key(1, f->name, key, f->keylen, probe, RPG_RECORD_MAX);
    f->found = r > 0;
}

void rpg_f_write(RpgFile *f)
{
    rpg_last_file = f;
    int r = sys_add(f->name, f->rec, f->rcdlen);
    if (r < 0) file_error(f, "WRITE", r);
}

void rpg_f_update(RpgFile *f)
{
    rpg_last_file = f;
    if (f->rrn <= 0 || f->rrn == 0x7fffffff)
        rpg_error("RPG1221", "UPDATE without a record read first", f->rpgname);
    int r = sys_update(f->name, f->rrn, f->rec, f->rcdlen);
    if (r < 0) file_error(f, "UPDATE", r);
}

void rpg_f_delete(RpgFile *f, const char *key)
{
    rpg_last_file = f;
    if (key) {
        char rec[RPG_RECORD_MAX];
        int r = sys_read_key(0, f->name, key, f->keylen, rec, RPG_RECORD_MAX);
        f->found = r > 0;
        if (r == -61) return;
        if (r < 0) file_error(f, "DELETE", r);
        r = sys_delete(f->name, r);
        if (r < 0) file_error(f, "DELETE", r);
        return;
    }
    if (f->rrn <= 0 || f->rrn == 0x7fffffff)
        rpg_error("RPG1221", "DELETE without a record read first", f->rpgname);
    int r = sys_delete(f->name, f->rrn);
    if (r < 0) file_error(f, "DELETE", r);
}
