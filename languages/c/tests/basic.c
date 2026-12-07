/* occ language checks: each CHECK prints a line only when it fails; the
 * last line gives the totals. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <limits.h>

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

struct point {
    int x, y;
};

struct mixed {
    char c;
    long l;
    short s;
    unsigned char bytes[3];
    struct point p;
};

union word {
    unsigned int u;
    unsigned char b[4];
};

struct flags {
    unsigned a : 3;
    unsigned b : 5;
    int c : 4;
    unsigned d : 20;
};

typedef int (*binop)(int, int);

enum color { RED, GREEN = 5, BLUE };

static int add2(int a, int b) { return a + b; }
static int sub2(int a, int b) { return a - b; }
static int global_counter = 7;
static int table[5] = {1, 2, 3, 4, 5};
static const char *names[] = {"zero", "one", "two"};
static struct point origin = {3, 4};
static int *table_ptr = &table[2];
char global_text[] = "abc";

static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

static int sum_many(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10;
}

static long vsum(int count, ...)
{
    va_list ap;
    va_start(ap, count);
    long total = 0;
    for (int i = 0; i < count; i++) total += va_arg(ap, long);
    va_end(ap);
    return total;
}

static struct point make_point(int x, int y)
{
    struct point p;
    p.x = x;
    p.y = y;
    return p;
}

static int point_sum(struct point p)
{
    return p.x + p.y;
}

static int count_calls(void)
{
    static int calls;
    return ++calls;
}

static int classify(int v)
{
    switch (v) {
    case 0: return 10;
    case 1:
    case 2: return 20;
    case 3 ... 5: return 30;
    case -1: return 40;
    default: return 50;
    }
}

int main(void)
{
    /* arithmetic and conversions */
    CHECK(1 + 2 * 3, 7);
    CHECK((1 + 2) * 3, 9);
    CHECK(17 / 5, 3);
    CHECK(17 % 5, 2);
    CHECK(-17 / 5, -3);
    CHECK(-17 % 5, -2);
    CHECK(1 << 10, 1024);
    CHECK(-16 >> 2, -4);
    CHECK(0xF0 & 0x3C, 0x30);
    CHECK(0xF0 | 0x0F, 0xFF);
    CHECK(0xFF ^ 0x0F, 0xF0);
    CHECK(~0, -1);
    CHECK(!5, 0);
    CHECK(!0, 1);
    CHECK(3 < 5, 1);
    CHECK(5 <= 5, 1);
    CHECK(6 > 7, 0);
    CHECK(-1 < 0, 1);
    CHECK(-1 < 0U, 0); /* -1 becomes UINT_MAX */
    CHECK((unsigned char)300, 44);
    CHECK((signed char)200, -56);
    CHECK((short)70000, 4464);
    CHECK((unsigned)-1, 4294967295L);
    CHECK((int)4294967297L, 1);
    CHECK(INT_MAX + 1L, 2147483648L);
    CHECK((unsigned)INT_MAX + 1, 2147483648L);
    CHECK(10000000000L / 3, 3333333333L);
    CHECK(0x7fffffffffffffffL > 0, 1);
    CHECK(sizeof(int), 4);
    CHECK(sizeof(long), 8);
    CHECK(sizeof(char *), 8);
    CHECK(sizeof(struct mixed), 32);
    CHECK(sizeof(union word), 4);
    CHECK('A', 65);
    CHECK('\n', 10);
    CHECK('\xff', 255);

    /* logic and control flow */
    int x = 0;
    if (x == 0 && (x = 5)) x++;
    CHECK(x, 6);
    int y = 0;
    if (x == 6 || (y = 9)) y++;
    CHECK(y, 1);
    CHECK(x > 3 ? 100 : 200, 100);
    int total = 0;
    for (int i = 0; i < 10; i++) {
        if (i == 3) continue;
        if (i == 8) break;
        total += i;
    }
    CHECK(total, 25);
    int n = 0;
    while (n < 100) n += 7;
    CHECK(n, 105);
    n = 0;
    do n++; while (n < 3);
    CHECK(n, 3);
    n = 0;
again:
    n++;
    if (n < 4) goto again;
    CHECK(n, 4);
    CHECK(classify(0), 10);
    CHECK(classify(2), 20);
    CHECK(classify(4), 30);
    CHECK(classify(-1), 40);
    CHECK(classify(99), 50);

    /* pointers and arrays */
    int a[4] = {10, 20, 30};
    int *p = a;
    CHECK(a[3], 0);
    CHECK(*(p + 2), 30);
    CHECK(p[1] + 1, 21);
    p++;
    CHECK(*p, 20);
    CHECK(&a[3] - &a[0], 3);
    CHECK(sizeof(a), 16);
    CHECK(*table_ptr, 3);
    char buf[16];
    strcpy(buf, "hello");
    CHECK(strlen(buf), 5);
    CHECK(buf[4], 'o');
    char *s = buf;
    *s++ = 'J';
    CHECK(buf[0], 'J');
    CHECK(*s, 'e');
    CHECK(strcmp(names[2], "two"), 0);
    CHECK(global_text[2], 'c');
    CHECK(sizeof(global_text), 4);
    int grid[2][3] = {{1, 2, 3}, {4, 5, 6}};
    CHECK(grid[1][2], 6);
    CHECK(sizeof(grid[0]), 12);

    /* structs, unions, bitfields */
    struct mixed m;
    memset(&m, 0, sizeof(m));
    m.c = 'q';
    m.l = 1234567890123L;
    m.s = -5;
    m.p.y = 8;
    struct mixed copy = m;
    CHECK(copy.l, 1234567890123L);
    CHECK(copy.s, -5);
    CHECK(copy.p.y, 8);
    struct mixed *mp = &copy;
    mp->p.x = 11;
    CHECK(copy.p.x, 11);
    CHECK(origin.x * 10 + origin.y, 34);
    union word w;
    w.u = 0x11223344;
    CHECK(w.b[0], 0x11); /* big-endian */
    CHECK(w.b[3], 0x44);
    struct flags f;
    memset(&f, 0, sizeof(f));
    f.a = 5;
    f.b = 31;
    f.c = -3;
    f.d = 0xABCDE;
    CHECK(f.a, 5);
    CHECK(f.b, 31);
    CHECK(f.c, -3);
    CHECK(f.d, 0xABCDE);
    f.b += 1;
    CHECK(f.b, 0);
    CHECK(f.a, 5);
    struct point q = make_point(6, 7);
    CHECK(q.x * q.y, 42);
    CHECK(point_sum(q), 13);
    CHECK(point_sum(make_point(1, 2)), 3);
    struct point arr[2] = {{1, 2}, {3, 4}};
    CHECK(arr[1].y, 4);
    struct point lit = (struct point){.y = 9, .x = 1};
    CHECK(lit.x + lit.y, 10);

    /* functions */
    CHECK(fib(15), 610);
    binop ops[2] = {add2, sub2};
    CHECK(ops[0](4, 3), 7);
    CHECK(ops[1](4, 3), 1);
    binop fp = &sub2;
    CHECK((*fp)(10, 4), 6);
    CHECK(sum_many(1, 1, 1, 1, 1, 1, 1, 1, 1, 1), 55);
    CHECK(vsum(4, 1L, 2L, 3L, 40L), 46);
    count_calls();
    count_calls();
    CHECK(count_calls(), 3);
    CHECK(global_counter++, 7);
    CHECK(global_counter, 8);
    CHECK(--global_counter, 7);
    enum color c = BLUE;
    CHECK(c, 6);
    CHECK(GREEN, 5);

    /* assignment operators */
    int v = 10;
    v += 5;
    v -= 3;
    v *= 4;
    v /= 6;
    v %= 5;
    v <<= 3;
    v >>= 1;
    v |= 1;
    v &= 0xD;
    v ^= 3;
    CHECK(v, 14);
    long big = 1;
    for (int i = 0; i < 40; i++) big *= 2;
    CHECK(big, 1099511627776L);
    unsigned u = 0;
    u--;
    CHECK(u, 4294967295L);
    CHECK(u / 2, 2147483647L);
    CHECK(u >> 31, 1);

    /* library */
    char out[64];
    snprintf(out, sizeof(out), "[%5d|%-4s|%x|%05ld|%c|%%]", 42, "ab", 255, 7L, 'z');
    CHECK(strcmp(out, "[   42|ab  |ff|00007|z|%]"), 0);
    CHECK(atoi("-123"), -123);
    CHECK(strtol("0x1f", NULL, 0), 31);
    char *heap = malloc(100);
    CHECK(heap != NULL, 1);
    memcpy(heap, "xyz", 4);
    heap = realloc(heap, 1000);
    CHECK(strcmp(heap, "xyz"), 0);
    free(heap);
    const char *hay = "open400i system";
    CHECK(strstr(hay, "400") - hay, 4);

    printf("occ checks: %d run, %d failed\n", checks, failures);
    return failures != 0;
}
