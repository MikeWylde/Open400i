/*
 * The occ C library for Open400i programs: compiled together with every
 * program (occ adds it unless -nostdlib is given). Original code, kept
 * small: console output through the WRITE system call, files that are
 * Open400i stream files (a path is a stream-file name such as hello.c;
 * reads load the whole file, writes are stored when the file is flushed or
 * closed; objects are reached through <open400i.h>), a first-fit heap that
 * grows with the MEMORY system call, program parameters as argv, and the
 * usual string, conversion, formatting and math functions.
 */
#include <stddef.h>
#include <stdarg.h>
#include <stdint.h>
#include <limits.h>
#include <errno.h>
#include <ctype.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <open400i.h>

int errno;

/* ---- strings and memory ---- */
void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    while (n >= 8 && (((unsigned long)d | (unsigned long)s) & 7) == 0) {
        *(unsigned long *)d = *(const unsigned long *)s;
        d += 8;
        s += 8;
        n -= 8;
    }
    while (n--) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (d == s || n == 0) return dst;
    if (d < s || d >= s + n) return memcpy(dst, src, n);
    while (n--) d[n] = s[n];
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = dst;
    while (n--) *d++ = (unsigned char)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = s;
    for (size_t i = 0; i < n; i++)
        if (p[i] == (unsigned char)c) return (void *)(p + i);
    return NULL;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

size_t strnlen(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

char *strcpy(char *dst, const char *src)
{
    char *d = dst;
    while ((*d++ = *src++) != 0) {
    }
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n)
{
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = 0;
    return dst;
}

char *strcat(char *dst, const char *src)
{
    strcpy(dst + strlen(dst), src);
    return dst;
}

char *strncat(char *dst, const char *src, size_t n)
{
    char *d = dst + strlen(dst);
    size_t i = 0;
    for (; i < n && src[i]; i++) d[i] = src[i];
    d[i] = 0;
    return dst;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] || !a[i]) return (unsigned char)a[i] - (unsigned char)b[i];
    }
    return 0;
}

int strcasecmp(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) {
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

int strncasecmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[i]);
        if (x != y || !x) return x - y;
    }
    return 0;
}

int strcoll(const char *a, const char *b)
{
    return strcmp(a, b);
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}

char *strrchr(const char *s, int c)
{
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c) last = s;
        if (!*s) return (char *)last;
    }
}

char *strstr(const char *s, const char *t)
{
    size_t n = strlen(t);
    if (n == 0) return (char *)s;
    for (; *s; s++)
        if (*s == *t && strncmp(s, t, n) == 0) return (char *)s;
    return NULL;
}

size_t strspn(const char *s, const char *accept)
{
    size_t n = 0;
    while (s[n] && strchr(accept, s[n])) n++;
    return n;
}

size_t strcspn(const char *s, const char *reject)
{
    size_t n = 0;
    while (s[n] && !strchr(reject, s[n])) n++;
    return n;
}

char *strpbrk(const char *s, const char *accept)
{
    for (; *s; s++)
        if (strchr(accept, *s)) return (char *)s;
    return NULL;
}

char *strtok(char *s, const char *delim)
{
    static char *saved;
    if (!s) s = saved;
    if (!s) return NULL;
    s += strspn(s, delim);
    if (!*s) {
        saved = NULL;
        return NULL;
    }
    char *end = s + strcspn(s, delim);
    if (*end) {
        *end = 0;
        saved = end + 1;
    } else {
        saved = NULL;
    }
    return s;
}

char *strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

char *strndup(const char *s, size_t n)
{
    size_t len = strnlen(s, n);
    char *p = malloc(len + 1);
    if (p) {
        memcpy(p, s, len);
        p[len] = 0;
    }
    return p;
}

char *strerror(int err)
{
    switch (err) {
    case 0: return "no error";
    case ENOENT: return "no such object";
    case EACCES: return "no authority";
    case ENOMEM: return "out of memory";
    case EINVAL: return "invalid argument";
    case EFBIG: return "object too large";
    case ENOSPC: return "no space";
    case EBADF: return "bad file";
    case ERANGE: return "result out of range";
    default: return "error";
    }
}

/* ---- ctype (ASCII) ---- */
int isdigit(int c) { return c >= '0' && c <= '9'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int isalpha(int c) { return islower(c) || isupper(c); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isblank(int c) { return c == ' ' || c == '\t'; }
int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
int isprint(int c) { return c >= 32 && c < 127; }
int isgraph(int c) { return c > 32 && c < 127; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int tolower(int c) { return isupper(c) ? c + 32 : c; }
int toupper(int c) { return islower(c) ? c - 32 : c; }

/* ---- heap ---- */
/* Memory comes from the MEMORY system call in steps of at least 1 MiB; a
 * kernel without it leaves the 256 KiB static area. */
#define __HEAP_STEP (1024 * 1024)
static unsigned long __heap_static[256 * 1024 / 8];
static char *__heap_next;
static char *__heap_end;

static int __heap_grow(size_t need)
{
    size_t step = need > __HEAP_STEP ? need : __HEAP_STEP;
    long got = __syscall(OPEN400I_SYS_MEMORY, (long)step);
    if (got > 0) {
        if ((char *)got != __heap_end) __heap_next = (char *)got;
        __heap_end = (char *)got + ((step + 4095) & ~(size_t)4095);
        return 1;
    }
    if (__heap_next == NULL) {
        __heap_next = (char *)__heap_static;
        __heap_end = (char *)__heap_static + sizeof(__heap_static);
        return (size_t)(__heap_end - __heap_next) >= need;
    }
    return 0;
}

/* Each block starts with a header: its usable size; free blocks are kept
 * in a list through their first word. */
struct __block {
    unsigned long size;
    struct __block *next_free;
};
static struct __block *__free_list;

void *malloc(size_t size)
{
    if (size == 0) size = 1;
    size = (size + 15) & ~(size_t)15;
    struct __block **link = &__free_list;
    for (struct __block *b = __free_list; b; b = b->next_free) {
        if (b->size >= size) {
            *link = b->next_free;
            return (char *)b + 16;
        }
        link = &b->next_free;
    }
    if (__heap_next == NULL || (size_t)(__heap_end - __heap_next) < size + 16) {
        if (!__heap_grow(size + 16)) {
            errno = ENOMEM;
            return NULL;
        }
    }
    struct __block *b = (struct __block *)__heap_next;
    b->size = size;
    __heap_next += size + 16;
    return (char *)b + 16;
}

void free(void *p)
{
    if (!p) return;
    struct __block *b = (struct __block *)((char *)p - 16);
    b->next_free = __free_list;
    __free_list = b;
}

void *calloc(size_t count, size_t size)
{
    size_t total = count * size;
    if (size && total / size != count) return NULL;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *p, size_t size)
{
    if (!p) return malloc(size);
    struct __block *b = (struct __block *)((char *)p - 16);
    if (b->size >= size) return p;
    void *q = malloc(size);
    if (!q) return NULL;
    memcpy(q, p, b->size);
    free(p);
    return q;
}

/* ---- program end ---- */
static void (*__atexit_fns[32])(void);
static int __atexit_count;

int atexit(void (*fn)(void))
{
    if (__atexit_count >= 32) return -1;
    __atexit_fns[__atexit_count++] = fn;
    return 0;
}

void _Exit(int status)
{
    __syscall(OPEN400I_SYS_EXIT, status);
    for (;;) {
    }
}

/* The program's parameters (CALL ... PARM(...)) as argv[1..]. */
int main(int argc, char **argv);
void __occ_entry(void)
{
    static char values[4][33];
    static char *argv[6];
    int argc = 0;
    argv[argc++] = "program";
    for (int i = 0; i < 4; i++) {
        long n = open400i_parameter(i, values[i], 32);
        if (n < 0) break;
        values[i][n] = 0;
        argv[argc++] = values[i];
    }
    argv[argc] = NULL;
    exit(main(argc, argv));
}

void exit(int status)
{
    while (__atexit_count > 0) __atexit_fns[--__atexit_count]();
    fflush(NULL);
    _Exit(status);
}

void abort(void)
{
    fputs("abort() called\n", stderr);
    exit(134);
}

void __assert_fail(const char *expr, const char *file, int line)
{
    fprintf(stderr, "%s:%d: assertion failed: %s\n", file, line, expr);
    abort();
}

int system(const char *command)
{
    (void)command;
    return -1;
}

/* ---- numbers ---- */
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
long long llabs(long long x) { return x < 0 ? -x : x; }

div_t div(int a, int b)
{
    div_t r;
    r.quot = a / b;
    r.rem = a % b;
    return r;
}

ldiv_t ldiv(long a, long b)
{
    ldiv_t r;
    r.quot = a / b;
    r.rem = a % b;
    return r;
}

static unsigned long __rand_state = 1;

int rand(void)
{
    __rand_state = __rand_state * 6364136223846793005UL + 1442695040888963407UL;
    return (int)((__rand_state >> 33) & 0x7fffffff);
}

void srand(unsigned seed)
{
    __rand_state = seed;
}

unsigned long long strtoull(const char *s, char **end, int base)
{
    const char *p = s;
    while (isspace((unsigned char)*p)) p++;
    int negative = 0;
    if (*p == '+' || *p == '-') negative = *p++ == '-';
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && isxdigit((unsigned char)p[2])) {
        p += 2;
        base = 16;
    } else if (base == 0 && p[0] == '0') {
        base = 8;
    } else if (base == 0) {
        base = 10;
    }
    unsigned long long value = 0;
    const char *start = p;
    for (;; p++) {
        int d;
        if (isdigit((unsigned char)*p)) d = *p - '0';
        else if (isalpha((unsigned char)*p)) d = tolower((unsigned char)*p) - 'a' + 10;
        else break;
        if (d >= base) break;
        value = value * (unsigned)base + (unsigned)d;
    }
    if (p == start) p = s;
    if (end) *end = (char *)p;
    return negative ? -value : value;
}

unsigned long strtoul(const char *s, char **end, int base)
{
    return strtoull(s, end, base);
}

long long strtoll(const char *s, char **end, int base)
{
    return (long long)strtoull(s, end, base);
}

long strtol(const char *s, char **end, int base)
{
    return (long)strtoull(s, end, base);
}

int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
long long atoll(const char *s) { return strtoll(s, NULL, 10); }

double strtod(const char *s, char **end)
{
    const char *p = s;
    while (isspace((unsigned char)*p)) p++;
    int negative = 0;
    if (*p == '+' || *p == '-') negative = *p++ == '-';
    double value = 0;
    int exponent = 0, digits = 0;
    while (isdigit((unsigned char)*p)) {
        value = value * 10 + (*p++ - '0');
        digits++;
    }
    if (*p == '.') {
        p++;
        while (isdigit((unsigned char)*p)) {
            value = value * 10 + (*p++ - '0');
            exponent--;
            digits++;
        }
    }
    if (!digits) {
        if (end) *end = (char *)s;
        return 0;
    }
    if (*p == 'e' || *p == 'E') {
        const char *q = p + 1;
        int sign = 1, e = 0;
        if (*q == '+' || *q == '-') sign = *q++ == '-' ? -1 : 1;
        if (isdigit((unsigned char)*q)) {
            while (isdigit((unsigned char)*q)) e = e * 10 + (*q++ - '0');
            exponent += sign * e;
            p = q;
        }
    }
    double scale = 1, factor = 10;
    int n = exponent < 0 ? -exponent : exponent;
    while (n) {
        if (n & 1) scale *= factor;
        factor *= factor;
        n >>= 1;
    }
    value = exponent < 0 ? value / scale : value * scale;
    if (end) *end = (char *)p;
    return negative ? -value : value;
}

float strtof(const char *s, char **end) { return (float)strtod(s, end); }
double atof(const char *s) { return strtod(s, NULL); }

void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
    /* Insertion sort for small n, else a simple quicksort. */
    char *a = base;
    char *tmp = malloc(size);
    if (!tmp) return;
    if (n < 2) {
        free(tmp);
        return;
    }
    if (n <= 16) {
        for (size_t i = 1; i < n; i++) {
            memcpy(tmp, a + i * size, size);
            size_t j = i;
            while (j > 0 && cmp(a + (j - 1) * size, tmp) > 0) {
                memcpy(a + j * size, a + (j - 1) * size, size);
                j--;
            }
            memcpy(a + j * size, tmp, size);
        }
        free(tmp);
        return;
    }
    size_t mid = n / 2;
    memcpy(tmp, a + mid * size, size);
    memcpy(a + mid * size, a + (n - 1) * size, size);
    memcpy(a + (n - 1) * size, tmp, size);
    size_t store = 0;
    for (size_t i = 0; i + 1 < n; i++) {
        if (cmp(a + i * size, a + (n - 1) * size) < 0) {
            memcpy(tmp, a + i * size, size);
            memcpy(a + i * size, a + store * size, size);
            memcpy(a + store * size, tmp, size);
            store++;
        }
    }
    memcpy(tmp, a + store * size, size);
    memcpy(a + store * size, a + (n - 1) * size, size);
    memcpy(a + (n - 1) * size, tmp, size);
    free(tmp);
    qsort(a, store, size, cmp);
    qsort(a + (store + 1) * size, n - store - 1, size, cmp);
}

void *bsearch(const void *key, const void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
    const char *a = base;
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        int c = cmp(key, a + mid * size);
        if (c == 0) return (void *)(a + mid * size);
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return NULL;
}

/* ---- files ---- */
#define __FILE_READ 1
#define __FILE_WRITE 2
#define __FILE_CONSOLE 4
#define __FILE_MAX_BYTES (32L * 1024 * 1024)

struct __occ_file {
    int flags;
    int eof;
    int error;
    int unget;
    char name[64];
    unsigned char *data;
    long length;
    long position;
    long capacity;
};

static struct __occ_file __stdin_file = {__FILE_READ | __FILE_CONSOLE, 0, 0, -1};
static struct __occ_file __stdout_file = {__FILE_WRITE | __FILE_CONSOLE, 0, 0, -1};
static struct __occ_file __stderr_file = {__FILE_WRITE | __FILE_CONSOLE, 0, 0, -1};
FILE *stdin = &__stdin_file;
FILE *stdout = &__stdout_file;
FILE *stderr = &__stderr_file;
static FILE *__open_files[16];
static void __fd_forget(FILE *f);

static long __console_write(const void *p, long n)
{
    const char *s = p;
    long done = 0;
    while (done < n) {
        long chunk = n - done > 4096 ? 4096 : n - done;
        long r = open400i_write(s + done, chunk);
        if (r < 0) return done ? done : -1;
        done += chunk;
    }
    return done;
}

/* Loads the whole stream file into f->data; the result of FILE_READ. */
static long __file_load(FILE *f, size_t name_length)
{
    long size = open400i_file_read(f->name, name_length, 0, 0, 0);
    if (size < 0) return size;
    f->capacity = size + 1;
    f->data = malloc((size_t)f->capacity);
    if (!f->data) return -12;
    long n = size ? open400i_file_read(f->name, name_length, f->data, size, 0) : 0;
    if (n < 0) return n;
    f->length = n;
    return n;
}

/* Room for `need` bytes in a file being written (up to 4 MiB). */
static int __file_reserve(FILE *f, long need)
{
    if (need <= f->capacity) return 1;
    if (need > __FILE_MAX_BYTES) return 0;
    long capacity = f->capacity ? f->capacity : 4096;
    while (capacity < need) capacity *= 2;
    if (capacity > __FILE_MAX_BYTES) capacity = __FILE_MAX_BYTES;
    unsigned char *data = realloc(f->data, (size_t)capacity);
    if (!data) return 0;
    if (capacity > f->capacity) memset(data + f->capacity, 0, (size_t)(capacity - f->capacity));
    f->data = data;
    f->capacity = capacity;
    return 1;
}

/*
 * Stream files have no directories to walk: "/x", "./x" and "x" all name the
 * stream file x (so "/tmp/a" is "tmp/a").
 */
static const char *__path(const char *path)
{
    for (;;) {
        if (path[0] == '/') path++;
        else if (path[0] == '.' && path[1] == '/') path += 2;
        else return path;
    }
}

FILE *fopen(const char *path, const char *mode)
{
    path = __path(path);
    size_t name_length = strlen(path);
    if (name_length == 0 || name_length > 63) {
        errno = EINVAL;
        return NULL;
    }
    FILE *f = calloc(1, sizeof(FILE));
    if (!f) return NULL;
    memcpy(f->name, path, name_length);
    f->unget = -1;
    if (mode[0] == 'r' || mode[0] == 'a') {
        f->flags = mode[0] == 'r' ? __FILE_READ | (strchr(mode, '+') ? __FILE_WRITE : 0)
                                  : __FILE_WRITE | (strchr(mode, '+') ? __FILE_READ : 0);
        long n = __file_load(f, name_length);
        if (n < 0 && !(mode[0] == 'a' && n == -2)) {
            errno = n == -13 ? EACCES : n == -12 ? ENOMEM : ENOENT;
            free(f->data);
            free(f);
            return NULL;
        }
        if (mode[0] == 'a') f->position = f->length;
    } else if (mode[0] == 'w') {
        f->flags = __FILE_WRITE | (strchr(mode, '+') ? __FILE_READ : 0);
    } else {
        errno = EINVAL;
        free(f->data);
        free(f);
        return NULL;
    }
    for (int i = 0; i < 16; i++)
        if (!__open_files[i]) {
            __open_files[i] = f;
            break;
        }
    return f;
}

int fflush(FILE *f)
{
    if (!f) {
        for (int i = 0; i < 16; i++)
            if (__open_files[i]) fflush(__open_files[i]);
        return 0;
    }
    if ((f->flags & __FILE_CONSOLE) || !(f->flags & __FILE_WRITE)) return 0;
    long r = open400i_file_write(f->name, strlen(f->name), f->data, f->length);
    if (r < 0) {
        f->error = 1;
        errno = r == -13 ? EACCES : ENOSPC;
        return EOF;
    }
    return 0;
}

int fclose(FILE *f)
{
    if (f->flags & __FILE_CONSOLE) return 0;
    int r = fflush(f);
    for (int i = 0; i < 16; i++)
        if (__open_files[i] == f) __open_files[i] = NULL;
    __fd_forget(f);
    free(f->data);
    free(f);
    return r;
}

FILE *freopen(const char *path, const char *mode, FILE *f)
{
    (void)path;
    (void)mode;
    (void)f;
    return NULL;
}

size_t fwrite(const void *p, size_t size, size_t n, FILE *f)
{
    size_t total = size * n;
    if (total == 0) return 0;
    if (!(f->flags & __FILE_WRITE)) {
        f->error = 1;
        return 0;
    }
    if (f->flags & __FILE_CONSOLE) {
        long w = __console_write(p, (long)total);
        return w < 0 ? 0 : (size_t)w / size;
    }
    if (!__file_reserve(f, f->position + (long)total)) {
        f->error = 1;
        errno = EFBIG;
        if (f->position >= f->capacity) return 0;
        total = (size_t)(f->capacity - f->position);
    }
    memcpy(f->data + f->position, p, total);
    f->position += (long)total;
    if (f->position > f->length) f->length = f->position;
    return total / size;
}

/* stdin: one console line at a time (INPUT system call), with its '\n'. */
static int __console_fill(FILE *f)
{
    static unsigned char line[257];
    long n = __syscall(27, (long)line, 255L);
    if (n < 0) return 0;
    line[n++] = '\n';
    f->data = line;
    f->length = n;
    f->position = 0;
    return 1;
}

size_t fread(void *p, size_t size, size_t n, FILE *f)
{
    size_t total = size * n;
    if (total == 0) return 0;
    if (f == stdin && f->unget < 0 && f->position >= f->length && !__console_fill(f)) {
        f->eof = 1;
        return 0;
    }
    if (!(f->flags & __FILE_READ) || ((f->flags & __FILE_CONSOLE) && f != stdin)) {
        f->eof = 1;
        return 0;
    }
    unsigned char *out = p;
    size_t done = 0;
    if (f->unget >= 0 && total) {
        out[done++] = (unsigned char)f->unget;
        f->unget = -1;
    }
    long left = f->length - f->position;
    size_t take = total - done;
    if ((long)take > left) take = left > 0 ? (size_t)left : 0;
    memcpy(out + done, f->data + f->position, take);
    f->position += (long)take;
    done += take;
    if (done < total && f != stdin) f->eof = 1;
    return done / size;
}

int fgetc(FILE *f)
{
    unsigned char c;
    return fread(&c, 1, 1, f) == 1 ? c : EOF;
}

int getc(FILE *f) { return fgetc(f); }
int getchar(void) { return fgetc(stdin); }

char *fgets(char *s, int n, FILE *f)
{
    int i = 0;
    while (i < n - 1) {
        int c = fgetc(f);
        if (c == EOF) break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (i == 0) return NULL;
    s[i] = 0;
    return s;
}

int ungetc(int c, FILE *f)
{
    if (c == EOF) return EOF;
    f->unget = c & 0xff;
    f->eof = 0;
    return c;
}

int fputc(int c, FILE *f)
{
    unsigned char b = (unsigned char)c;
    return fwrite(&b, 1, 1, f) == 1 ? b : EOF;
}

int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }

int fputs(const char *s, FILE *f)
{
    size_t n = strlen(s);
    return fwrite(s, 1, n, f) == n ? 0 : EOF;
}

int puts(const char *s)
{
    if (fputs(s, stdout) == EOF) return EOF;
    return fputc('\n', stdout) == EOF ? EOF : 0;
}

int fseek(FILE *f, long offset, int whence)
{
    if (f->flags & __FILE_CONSOLE) return -1;
    long base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? f->position : f->length;
    long target = base + offset;
    if (target < 0 || target > __FILE_MAX_BYTES) return -1;
    if (target > f->length && !((f->flags & __FILE_WRITE) && __file_reserve(f, target))) return -1;
    f->position = target;
    f->eof = 0;
    f->unget = -1;
    return 0;
}

long ftell(FILE *f) { return f->position; }
void rewind(FILE *f) { fseek(f, 0, SEEK_SET); f->error = 0; }
int feof(FILE *f) { return f->eof; }
int ferror(FILE *f) { return f->error; }
void clearerr(FILE *f) { f->eof = f->error = 0; }
int fgetpos(FILE *f, fpos_t *pos) { *pos = f->position; return 0; }
int fsetpos(FILE *f, const fpos_t *pos) { return fseek(f, *pos, SEEK_SET); }
int setvbuf(FILE *f, char *buf, int mode, size_t size) { (void)f; (void)buf; (void)mode; (void)size; return 0; }
void setbuf(FILE *f, char *buf) { (void)f; (void)buf; }

int remove(const char *path)
{
    path = __path(path);
    long r = open400i_file_delete(path, strlen(path));
    return r < 0 ? -1 : 0;
}

int rename(const char *from, const char *to)
{
    FILE *in = fopen(from, "rb");
    if (!in) return -1;
    FILE *out = fopen(to, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }
    fwrite(in->data, 1, (size_t)in->length, out);
    fclose(in);
    if (fclose(out) != 0) return -1;
    return remove(from);
}

FILE *tmpfile(void) { return NULL; }
char *tmpnam(char *s) { (void)s; return NULL; }

void perror(const char *s)
{
    if (s && *s) fprintf(stderr, "%s: %s\n", s, strerror(errno));
    else fprintf(stderr, "%s\n", strerror(errno));
}

/* ---- formatted output ---- */
struct __out {
    char *buffer;     /* sprintf target, or NULL */
    size_t capacity;
    size_t length;
    FILE *file;
    char chunk[256];
    int chunk_length;
};

static void __out_char(struct __out *o, char c)
{
    if (o->file) {
        o->chunk[o->chunk_length++] = c;
        if (o->chunk_length == (int)sizeof(o->chunk)) {
            fwrite(o->chunk, 1, (size_t)o->chunk_length, o->file);
            o->chunk_length = 0;
        }
    } else if (o->length + 1 < o->capacity) {
        o->buffer[o->length] = c;
    }
    o->length++;
}

static void __out_pad(struct __out *o, char c, int n)
{
    while (n-- > 0) __out_char(o, c);
}

static void __format_double(struct __out *o, double v, int precision, char conv, int width, int left, int zero, int plus, int space);

static int __format(struct __out *o, const char *fmt, va_list ap)
{
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            __out_char(o, *fmt);
            continue;
        }
        fmt++;
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0;
        for (;; fmt++) {
            if (*fmt == '-') left = 1;
            else if (*fmt == '0') zero = 1;
            else if (*fmt == '+') plus = 1;
            else if (*fmt == ' ') space = 1;
            else if (*fmt == '#') alt = 1;
            else break;
        }
        int width = 0;
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                left = 1;
                width = -width;
            }
            fmt++;
        } else {
            while (isdigit((unsigned char)*fmt)) width = width * 10 + (*fmt++ - '0');
        }
        int precision = -1;
        if (*fmt == '.') {
            fmt++;
            precision = 0;
            if (*fmt == '*') {
                precision = va_arg(ap, int);
                fmt++;
            } else {
                while (isdigit((unsigned char)*fmt)) precision = precision * 10 + (*fmt++ - '0');
            }
        }
        int size = 0; /* 0 int, 1 long, -1 short, -2 char */
        for (;; fmt++) {
            if (*fmt == 'l' || *fmt == 'z' || *fmt == 'j' || *fmt == 't' || *fmt == 'L' || *fmt == 'q') size = 1;
            else if (*fmt == 'h') size = size == -1 ? -2 : -1;
            else break;
        }
        char conv = *fmt;
        if (conv == 0) break;
        if (conv == '%') {
            __out_char(o, '%');
            continue;
        }
        if (conv == 'c') {
            if (!left) __out_pad(o, ' ', width - 1);
            __out_char(o, (char)va_arg(ap, int));
            if (left) __out_pad(o, ' ', width - 1);
            continue;
        }
        if (conv == 's') {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int n = (int)strlen(s);
            if (precision >= 0 && n > precision) n = precision;
            if (!left) __out_pad(o, ' ', width - n);
            for (int i = 0; i < n; i++) __out_char(o, s[i]);
            if (left) __out_pad(o, ' ', width - n);
            continue;
        }
        if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' || conv == 'g' || conv == 'G') {
            double v = va_arg(ap, double);
            __format_double(o, v, precision < 0 ? 6 : precision, conv, width, left, zero, plus, space);
            continue;
        }
        if (conv == 'n') {
            int *p = va_arg(ap, int *);
            *p = (int)o->length;
            continue;
        }
        unsigned long value;
        int negative = 0;
        int base = 10;
        int upper = 0;
        if (conv == 'd' || conv == 'i') {
            long v = size == 1 ? va_arg(ap, long) : (long)va_arg(ap, int);
            if (size == -1) v = (short)v;
            if (size == -2) v = (signed char)v;
            if (v < 0) {
                negative = 1;
                value = -(unsigned long)v;
            } else {
                value = (unsigned long)v;
            }
        } else if (conv == 'p') {
            value = (unsigned long)va_arg(ap, void *);
            base = 16;
            alt = 1;
        } else {
            value = size == 1 ? va_arg(ap, unsigned long) : (unsigned long)va_arg(ap, unsigned int);
            if (size == -1) value = (unsigned short)value;
            if (size == -2) value = (unsigned char)value;
            if (conv == 'x') base = 16;
            else if (conv == 'X') { base = 16; upper = 1; }
            else if (conv == 'o') base = 8;
            else if (conv != 'u') {
                __out_char(o, '%');
                __out_char(o, conv);
                continue;
            }
        }
        char digits[32];
        int n = 0;
        const char *set = upper ? "0123456789ABCDEF" : "0123456789abcdef";
        while (value) {
            digits[n++] = set[value % (unsigned)base];
            value /= (unsigned)base;
        }
        if (precision < 0 && n == 0) digits[n++] = '0';
        while (n < precision) digits[n++] = '0';
        char prefix[3];
        int prefix_length = 0;
        if (negative) prefix[prefix_length++] = '-';
        else if (plus && (conv == 'd' || conv == 'i')) prefix[prefix_length++] = '+';
        else if (space && (conv == 'd' || conv == 'i')) prefix[prefix_length++] = ' ';
        if (alt && base == 16) {
            prefix[prefix_length++] = '0';
            prefix[prefix_length++] = upper ? 'X' : 'x';
        }
        if (alt && base == 8 && (n == 0 || digits[n - 1] != '0')) digits[n++] = '0';
        int total = n + prefix_length;
        if (!left && !(zero && precision < 0)) __out_pad(o, ' ', width - total);
        for (int i = 0; i < prefix_length; i++) __out_char(o, prefix[i]);
        if (!left && zero && precision < 0) __out_pad(o, '0', width - total);
        while (n > 0) __out_char(o, digits[--n]);
        if (left) __out_pad(o, ' ', width - total);
    }
    return (int)o->length;
}

/* %f, %e and %g, exact enough for a teaching system (digits come from
 * repeated multiplication, so the last digit can be off for large
 * precisions). */
static void __format_double(struct __out *o, double v, int precision, char conv, int width, int left, int zero, int plus, int space)
{
    char text[400];
    int n = 0;
    if (v != v) {
        memcpy(text, "nan", 3);
        n = 3;
    } else {
        if (v < 0 || (v == 0 && 1 / v < 0)) {
            text[n++] = '-';
            v = -v;
        } else if (plus) {
            text[n++] = '+';
        } else if (space) {
            text[n++] = ' ';
        }
        if (v > 1.7976931348623157e308) {
            memcpy(text + n, "inf", 3);
            n += 3;
        } else {
            int exp10 = 0;
            int g = conv == 'g' || conv == 'G';
            if (g && precision == 0) precision = 1;
            if (conv == 'e' || conv == 'E' || g) {
                if (v != 0) {
                    while (v >= 10) { v /= 10; exp10++; }
                    while (v < 1) { v *= 10; exp10--; }
                }
            }
            int use_e = conv == 'e' || conv == 'E';
            if (g) {
                use_e = exp10 < -4 || exp10 >= precision;
                precision = use_e ? precision - 1 : precision - 1 - exp10;
                if (!use_e) {
                    while (exp10 > 0) { v *= 10; exp10--; }
                    while (exp10 < 0) { v /= 10; exp10++; }
                }
            }
            /* round */
            double r = 0.5;
            for (int i = 0; i < precision; i++) r /= 10;
            v += r;
            if (use_e && v >= 10) { v /= 10; exp10++; }
            unsigned long ip = (unsigned long)v;
            double frac = v - (double)ip;
            char idigits[32];
            int k = 0;
            do { idigits[k++] = (char)('0' + ip % 10); ip /= 10; } while (ip);
            while (k) text[n++] = idigits[--k];
            int start_frac = n;
            if (precision > 0) {
                text[n++] = '.';
                for (int i = 0; i < precision && n < 360; i++) {
                    frac *= 10;
                    int d = (int)frac;
                    text[n++] = (char)('0' + d);
                    frac -= d;
                }
            }
            if (g && precision > 0) {
                /* %g drops trailing zeros. */
                while (n > start_frac && text[n - 1] == '0') n--;
                if (n > start_frac && text[n - 1] == '.') n--;
            }
            if (use_e) {
                text[n++] = conv == 'E' || conv == 'G' ? 'E' : 'e';
                text[n++] = exp10 < 0 ? '-' : '+';
                int e = exp10 < 0 ? -exp10 : exp10;
                if (e >= 100) text[n++] = (char)('0' + e / 100);
                text[n++] = (char)('0' + e / 10 % 10);
                text[n++] = (char)('0' + e % 10);
            }
        }
    }
    if (!left && !zero) __out_pad(o, ' ', width - n);
    int i = 0;
    if (!left && zero) {
        if (text[0] == '-' || text[0] == '+' || text[0] == ' ') __out_char(o, text[i++]);
        __out_pad(o, '0', width - n);
    }
    for (; i < n; i++) __out_char(o, text[i]);
    if (left) __out_pad(o, ' ', width - n);
}

int vsnprintf(char *s, size_t n, const char *fmt, va_list ap)
{
    struct __out o;
    memset(&o, 0, sizeof(o));
    o.buffer = s;
    o.capacity = n;
    int r = __format(&o, fmt, ap);
    if (n) s[o.length < n ? o.length : n - 1] = 0;
    return r;
}

int vsprintf(char *s, const char *fmt, va_list ap) { return vsnprintf(s, (size_t)-1 >> 1, fmt, ap); }

int vfprintf(FILE *f, const char *fmt, va_list ap)
{
    struct __out o;
    memset(&o, 0, sizeof(o));
    o.file = f;
    int r = __format(&o, fmt, ap);
    if (o.chunk_length) fwrite(o.chunk, 1, (size_t)o.chunk_length, f);
    return r;
}

int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }

int printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return r;
}

int fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(f, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsprintf(s, fmt, ap);
    va_end(ap);
    return r;
}

int snprintf(char *s, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(s, n, fmt, ap);
    va_end(ap);
    return r;
}

/* ---- math: plain C approximations, accurate to about 1e-15 relative ---- */

int isnan(double x) { return x != x; }
int isinf(double x) { return !isnan(x) && isnan(x - x); }
double fabs(double x) { return x < 0 ? -x : (x == 0 ? 0.0 : x); }

double trunc(double x)
{
    if (isnan(x) || fabs(x) >= 4503599627370496.0) return x;
    return (double)(long)x;
}

double floor(double x)
{
    double t = trunc(x);
    return t > x ? t - 1 : t;
}

double ceil(double x)
{
    double t = trunc(x);
    return t < x ? t + 1 : t;
}

double round(double x)
{
    return x < 0 ? -floor(-x + 0.5) : floor(x + 0.5);
}

double fmod(double x, double y)
{
    if (y == 0 || isnan(x) || isnan(y) || isinf(x)) return 0.0 / 0.0;
    double ay = fabs(y), r = fabs(x);
    while (r >= ay) {
        double d = ay;
        while (d * 2 <= r) d *= 2;
        r -= d;
    }
    return x < 0 ? -r : r;
}

double modf(double x, double *ip)
{
    double t = trunc(x);
    *ip = t;
    return x - t;
}

double ldexp(double x, int e)
{
    while (e > 0) { x *= 2; e--; }
    while (e < 0) { x /= 2; e++; }
    return x;
}

double frexp(double x, int *e)
{
    *e = 0;
    if (x == 0 || isnan(x) || isinf(x)) return x;
    double a = fabs(x);
    while (a >= 1) { a /= 2; (*e)++; }
    while (a < 0.5) { a *= 2; (*e)--; }
    return x < 0 ? -a : a;
}

double sqrt(double x)
{
    if (x < 0 || isnan(x)) return 0.0 / 0.0;
    if (x == 0 || isinf(x)) return x;
    int e;
    double m = frexp(x, &e);
    double g = ldexp((m + 1) / 2, e / 2);
    for (int i = 0; i < 8; i++) g = (g + x / g) / 2;
    return g;
}

double hypot(double x, double y) { return sqrt(x * x + y * y); }

double exp(double x)
{
    if (isnan(x)) return x;
    if (x > 709.8) return 1e308 * 10;
    if (x < -745.2) return 0;
    /* e^x = 2^k * e^r with |r| <= ln2/2 */
    double ln2 = 0.69314718055994530942;
    long k = (long)(x / ln2 + (x < 0 ? -0.5 : 0.5));
    double r = x - k * ln2, term = 1, sum = 1;
    for (int i = 1; i < 30; i++) {
        term *= r / i;
        sum += term;
    }
    return ldexp(sum, (int)k);
}

double log(double x)
{
    if (x < 0 || isnan(x)) return 0.0 / 0.0;
    if (x == 0) return -(1e308 * 10);
    if (isinf(x)) return x;
    int e;
    double m = frexp(x, &e); /* x = m * 2^e, 0.5 <= m < 1 */
    if (m < 0.70710678118654752) { m *= 2; e--; }
    /* log(m) = 2 atanh((m-1)/(m+1)) */
    double z = (m - 1) / (m + 1), z2 = z * z, term = z, sum = 0;
    for (int i = 1; i < 60; i += 2) {
        sum += term / i;
        term *= z2;
    }
    return 2 * sum + e * 0.69314718055994530942;
}

double log10(double x) { return log(x) / 2.30258509299404568402; }
double log2(double x) { return log(x) / 0.69314718055994530942; }

double pow(double x, double y)
{
    if (y == 0) return 1;
    if (y == trunc(y) && fabs(y) < 1e9) {
        long n = (long)fabs(y);
        double r = 1, b = x;
        while (n) {
            if (n & 1) r *= b;
            b *= b;
            n >>= 1;
        }
        return y < 0 ? 1 / r : r;
    }
    if (x < 0) return 0.0 / 0.0;
    if (x == 0) return 0;
    return exp(y * log(x));
}

static double reduce_angle(double x, int *quadrant)
{
    double half_pi = 1.57079632679489661923;
    double k = round(x / half_pi);
    *quadrant = (int)((long)k & 3);
    /* two-part pi/2 for a little extra precision */
    return (x - k * 1.57079632673412561417) - k * 6.07710050650619224932e-11;
}

static double sin_series(double r)
{
    double r2 = r * r, term = r, sum = r;
    for (int i = 1; i < 12; i++) {
        term *= -r2 / ((2 * i) * (2 * i + 1));
        sum += term;
    }
    return sum;
}

static double cos_series(double r)
{
    double r2 = r * r, term = 1, sum = 1;
    for (int i = 1; i < 12; i++) {
        term *= -r2 / ((2 * i - 1) * (2 * i));
        sum += term;
    }
    return sum;
}

double sin(double x)
{
    if (isnan(x) || isinf(x)) return 0.0 / 0.0;
    int q;
    double r = reduce_angle(x, &q);
    switch (q) {
    case 0: return sin_series(r);
    case 1: return cos_series(r);
    case 2: return -sin_series(r);
    default: return -cos_series(r);
    }
}

double cos(double x)
{
    if (isnan(x) || isinf(x)) return 0.0 / 0.0;
    int q;
    double r = reduce_angle(x, &q);
    switch (q) {
    case 0: return cos_series(r);
    case 1: return -sin_series(r);
    case 2: return -cos_series(r);
    default: return sin_series(r);
    }
}

double tan(double x) { return sin(x) / cos(x); }

double atan(double x)
{
    if (isnan(x)) return x;
    if (x < 0) return -atan(-x);
    if (x > 1) return 1.57079632679489661923 - atan(1 / x);
    /* halve the argument twice: atan(x) = 2 atan(x / (1 + sqrt(1 + x^2))) */
    double y = x / (1 + sqrt(1 + x * x));
    y = y / (1 + sqrt(1 + y * y));
    double y2 = y * y, term = y, sum = 0;
    for (int i = 1; i < 40; i += 2) {
        sum += term / i;
        term *= -y2;
    }
    return 4 * sum;
}

double atan2(double y, double x)
{
    double pi = 3.14159265358979323846;
    if (x > 0) return atan(y / x);
    if (x < 0) return y >= 0 ? atan(y / x) + pi : atan(y / x) - pi;
    if (y > 0) return pi / 2;
    if (y < 0) return -pi / 2;
    return 0;
}

double asin(double x)
{
    if (x > 1 || x < -1) return 0.0 / 0.0;
    return atan2(x, sqrt(1 - x * x));
}

double acos(double x)
{
    if (x > 1 || x < -1) return 0.0 / 0.0;
    return atan2(sqrt(1 - x * x), x);
}

double sinh(double x) { double e = exp(x); return (e - 1 / e) / 2; }
double cosh(double x) { double e = exp(x); return (e + 1 / e) / 2; }
double tanh(double x)
{
    if (x > 20) return 1;
    if (x < -20) return -1;
    double e = exp(2 * x);
    return (e - 1) / (e + 1);
}

/* ---- POSIX-like parts: file descriptors, clock, environment, scanf ---- */
#include "posix.c"
