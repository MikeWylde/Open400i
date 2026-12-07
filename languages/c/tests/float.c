/* occ floating-point and library checks, run inside Open400i. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

static int failures, checks;

#define CHECK(expr, want)                                                   \
    do {                                                                    \
        long got_ = (long)(expr);                                           \
        checks++;                                                           \
        if (got_ != (long)(want)) {                                         \
            failures++;                                                     \
            printf("FAIL line %d: %s = %ld, want %ld\n", __LINE__, #expr,   \
                   got_, (long)(want));                                     \
        }                                                                   \
    } while (0)

#define CHECKS(expr, want)                                                  \
    do {                                                                    \
        const char *got_ = (expr);                                          \
        checks++;                                                           \
        if (strcmp(got_, want) != 0) {                                      \
            failures++;                                                     \
            printf("FAIL line %d: %s = \"%s\", want \"%s\"\n", __LINE__,    \
                   #expr, got_, want);                                      \
        }                                                                   \
    } while (0)

struct vec {
    double x, y;
    float w;
};

static double scale(double v, float by) { return v * by; }
static float halve(float f) { return f / 2; }
static double mix(int a, double b, long c, float d, double e)
{
    return a + b + c + d + e;
}
static double many(double a, double b, double c, double d, double e, double f, double g,
                   double h, double i, double j, double k, double l, double m, double n,
                   double o)
{
    return a + b + c + d + e + f + g + h + i + j + k + l + m + n + o;
}
static struct vec make_vec(double x, double y)
{
    struct vec v = {x, y, 1.5f};
    return v;
}
static double dot(struct vec a, struct vec b) { return a.x * b.x + a.y * b.y; }

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static char text[64];
static const char *fmt(const char *format, double v)
{
    snprintf(text, sizeof(text), format, v);
    return text;
}

double global_d = 2.5;
float global_f = 0.25f;
double table[3] = {1.0, 0.5, 0.125};

int main(void)
{
    double a = 1.5, b = 2.25;
    CHECK(a + b == 3.75, 1);
    CHECK(a * b * 100, 337);
    CHECK((b - a) * 4, 3);
    CHECK(b / a * 1000, 1500);
    CHECK(a < b, 1);
    CHECK(a >= b, 0);
    CHECK(-a < 0, 1);
    CHECK((int)-2.75, -2);
    CHECK((long)1e15, 1000000000000000L);
    CHECK((unsigned char)200.7, 200);
    double from_int = 7;
    CHECK(from_int / 2 * 10, 35);
    long big = 9007199254740993L;
    CHECK((long)(double)big, 9007199254740992L);
    float f = 0.1f;
    CHECK(f * 10 == 1.0f, 1);
    CHECK(sizeof(f), 4);
    CHECK(sizeof(1.0), 8);
    CHECK(halve(5.0f) * 10, 25);
    CHECK(scale(3.0, 0.5f) * 10, 15);
    CHECK(mix(1, 2.5, 3, 0.5f, 4) * 10, 110);
    CHECK(many(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15), 120);
    struct vec u = make_vec(1, 2), v = make_vec(3, 4);
    CHECK(dot(u, v), 11);
    CHECK(u.w * 2, 3);
    CHECK(global_d * global_f * 100, 62);
    CHECK(table[1] + table[2] == 0.625, 1);
    double acc = 0;
    for (int i = 1; i <= 100; i++) acc += 1.0 / i;
    CHECK(acc * 1000, 5187);
    a += 1;
    a *= 2;
    CHECK(a, 5);
    CHECK(a ? 1 : 0, 1);
    CHECK(0.0 ? 1 : 0, 0);
    CHECK(!0.0, 1);
    CHECK(a == 5 && b, 1);
    double arr[5] = {3.5, -1, 2, 10, 0};
    qsort(arr, 5, sizeof(double), cmp_double);
    CHECK(arr[0], -1);
    CHECK(arr[4], 10);

    /* math library */
    CHECK(sqrt(2.0) * 1000000, 1414213);
    CHECK(fabs(-3.5) * 2, 7);
    CHECK(floor(-2.5), -3);
    CHECK(ceil(2.1), 3);
    CHECK(pow(2, 10), 1024);
    CHECK(fmod(10.5, 3) * 10, 15);
    CHECK(exp(1.0) * 100000, 271828);
    CHECK(log(10.0) * 100000, 230258);
    CHECK(sin(0.5) * 100000, 47942);
    CHECK(cos(0.5) * 100000, 87758);
    CHECK(atan(1.0) * 4 * 100000, 314159);

    /* conversions to and from text */
    CHECKS(fmt("%.2f", 3.14159), "3.14");
    CHECKS(fmt("%f", -0.5), "-0.500000");
    CHECKS(fmt("%8.3f", 2.0), "   2.000");
    CHECKS(fmt("%e", 12345.678), "1.234568e+04");
    CHECKS(fmt("%g", 0.0001), "0.0001");
    CHECKS(fmt("%g", 100000.0), "100000");
    CHECKS(fmt("%g", 1e20), "1e+20");
    CHECK(atof("12.5") * 2, 25);
    CHECK(strtod("-1.25e2", NULL), -125);
    double parsed = 0;
    sscanf("x=6.5", "x=%lf", &parsed);
    CHECK(parsed * 2, 13);

    printf("occ float checks: %d run, %d failed\n", checks, failures);
    return failures != 0;
}
