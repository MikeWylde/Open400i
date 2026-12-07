/* Host checks for kernel/decimal.c (2026-12-06): parsing, formatting,
 * scaling, the four operations against 64-bit integer arithmetic, and the
 * edges (truncation toward zero, overflow, division by zero). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "open400i.h"

#define CHECK(condition, code, text) do { \
    if (!(condition)) { fprintf(stderr, "decimal model %d: %s\n", code, text); return code; } \
} while (0)

/* Evaluates "a op b" into a value fitted to digits/scale; returns the text
 * or "OVERFLOW", "DIV0", "BAD". */
static const char *calc(const char *a, char op, const char *b, uint32_t digits, uint32_t scale)
{
    static char out[64];
    struct open400i_decimal x, y, r;
    if (!open400i_decimal_parse(a, &x) || !open400i_decimal_parse(b, &y)) return "BAD";
    int done = open400i_decimal_operate(&x, op, &y, scale, &r);
    if (done < 0) return "DIV0";
    if (done == 0 || !open400i_decimal_fit(&r, digits, scale)) return "OVERFLOW";
    open400i_decimal_format(&r, out);
    return out;
}

static const char *fit(const char *a, uint32_t digits, uint32_t scale)
{
    static char out[64];
    struct open400i_decimal x;
    if (!open400i_decimal_parse(a, &x)) return "BAD";
    if (!open400i_decimal_fit(&x, digits, scale)) return "OVERFLOW";
    open400i_decimal_format(&x, out);
    return out;
}

int main(void)
{
    CHECK(strcmp(fit("12.5", 9, 2), "12.50") == 0, 1, "12.5 at 2 places");
    CHECK(strcmp(fit("-0.004", 5, 2), "0.00") == 0, 2, "negative zero must print 0.00");
    CHECK(strcmp(fit("-7.999", 5, 2), "-7.99") == 0, 3, "truncation toward zero");
    CHECK(strcmp(fit("1234567", 7, 2), "OVERFLOW") == 0, 4, "integer part too long");
    CHECK(strcmp(fit("12345.67", 7, 2), "12345.67") == 0, 5, "exact fit");
    CHECK(strcmp(fit(".5", 3, 1), "BAD") == 0 && strcmp(fit("5.", 3, 1), "BAD") == 0 &&
          strcmp(fit("1.2.3", 5, 2), "BAD") == 0 && strcmp(fit("", 5, 2), "BAD") == 0 &&
          strcmp(fit("-", 5, 2), "BAD") == 0 && strcmp(fit("1e3", 5, 0), "BAD") == 0,
          6, "malformed numbers accepted");
    CHECK(strcmp(fit("999999999999999", 15, 0), "999999999999999") == 0 &&
          strcmp(fit("0.000000000000001", 15, 15), "0.000000000000001") == 0, 7,
          "15-digit limits");
    CHECK(strcmp(fit("1", 16, 0), "OVERFLOW") == 0 && strcmp(fit("1", 3, 4), "OVERFLOW") == 0,
          8, "bad LEN accepted");
    CHECK(strcmp(calc("10.00", '/', "3", 9, 2), "3.33") == 0 &&
          strcmp(calc("-10", '/', "3", 9, 4), "-3.3333") == 0 &&
          strcmp(calc("2", '/', "3", 9, 0), "0") == 0 &&
          strcmp(calc("1", '/', "0.00", 9, 2), "DIV0") == 0, 9, "division");
    CHECK(strcmp(calc("1.25", '*', "1.25", 9, 2), "1.56") == 0 &&
          strcmp(calc("-1.25", '*', "4", 9, 2), "-5.00") == 0 &&
          strcmp(calc("0.1", '+', "0.2", 5, 1), "0.3") == 0 &&
          strcmp(calc("0.1", '-', "0.25", 5, 2), "-0.15") == 0, 10, "+ - *");
    CHECK(strcmp(calc("999999999999999", '*', "999999999999999", 15, 0), "OVERFLOW") == 0 &&
          strcmp(calc("999999999999999", '+', "1", 15, 0), "OVERFLOW") == 0 &&
          strcmp(calc("999999999999999", '*', "999999999999999", 30, 0), "OVERFLOW") == 0,
          11, "overflow not reported");
    CHECK(strcmp(calc("0.000000000000001", '/', "999999999999999", 15, 15),
                 "0.000000000000000") == 0, 12, "tiny quotient");
    {
        struct open400i_decimal a, b;
        open400i_decimal_parse("10.5", &a);
        open400i_decimal_parse("9.75", &b);
        CHECK(open400i_decimal_compare(&a, &b) == 1 && open400i_decimal_compare(&b, &a) == -1 &&
              open400i_decimal_compare(&a, &a) == 0, 13, "compare");
        open400i_decimal_parse("-0.0", &a);
        open400i_decimal_parse("0", &b);
        CHECK(open400i_decimal_compare(&a, &b) == 0, 14, "-0.0 must equal 0");
    }
    /* Random operands up to 6 digits with 0-3 places, checked against
     * integer arithmetic on the scaled values. */
    srand(400);
    for (int n = 0; n < 200000; ++n) {
        long long av = rand() % 2000001 - 1000000, bv = rand() % 2000001 - 1000000;
        unsigned as = (unsigned)(rand() % 4), bs = (unsigned)(rand() % 4), ts = (unsigned)(rand() % 4);
        char at[32], bt[32];
        long long p[8] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000};
        snprintf(at, sizeof(at), "%s%lld.%0*lld", av < 0 ? "-" : "", llabs(av) / p[as] , (int)as,
                 llabs(av) % p[as]);
        snprintf(bt, sizeof(bt), "%s%lld.%0*lld", bv < 0 ? "-" : "", llabs(bv) / p[bs], (int)bs,
                 llabs(bv) % p[bs]);
        if (as == 0) snprintf(at, sizeof(at), "%lld", av);
        if (bs == 0) snprintf(bt, sizeof(bt), "%lld", bv);
        char ops[4] = {'+', '-', '*', '/'};
        char op = ops[n % 4];
        /* Exact result scaled to 10^ts, truncated toward zero. */
        long long expect;
        int div0 = 0;
        if (op == '+' || op == '-') {
            long long x = av * p[3 - as], y = bv * p[3 - bs]; /* scale 3 */
            long long s = op == '+' ? x + y : x - y;
            expect = s / p[3 - ts];
        } else if (op == '*') {
            __int128 s = (__int128)av * bv; /* scale as+bs */
            int k = (int)(as + bs) - (int)ts;
            expect = k >= 0 ? (long long)(s / p[k]) : (long long)(s * p[-k]);
        } else {
            if (bv == 0) { div0 = 1; expect = 0; }
            else {
                /* av/10^as / (bv/10^bs) * 10^ts = av * 10^(ts+bs) / (bv * 10^as) */
                __int128 num = (__int128)av * p[ts] * p[bs];
                __int128 den = (__int128)bv * p[as];
                expect = (long long)(num / den);
            }
        }
        const char *got = calc(at, op, bt, 15, ts);
        char want[48];
        if (div0) snprintf(want, sizeof(want), "DIV0");
        else {
            struct open400i_decimal w = {0, 0, 0};
            w.negative = expect < 0;
            w.magnitude = (unsigned long long)llabs(expect);
            w.scale = ts;
            open400i_decimal_format(&w, want);
        }
        if (strcmp(got, want) != 0) {
            fprintf(stderr, "decimal model 20: %s %c %s at %u places = %s, expected %s\n",
                    at, op, bt, ts, got, want);
            return 20;
        }
    }
    puts("Decimal parse, format, fit, + - * /, compare, and 200000 random operations OK");
    return 0;
}
