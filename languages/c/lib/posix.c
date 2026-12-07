/*
 * POSIX-like parts of the occ C library, included at the end of libc.c (it
 * uses the FILE internals there). Open400i is not a POSIX system: file
 * descriptors are a table over the same stream-file FILE objects, there is
 * one process, no real signals and no dynamic loading, and the clock is UTC.
 * Enough for programs such as GMP and GnuCOBOL, which expect these names.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <locale.h>
#include <dlfcn.h>
#include <time.h>
#include <math.h>

/* ---- the clock (system call 26) ---- */
#define __CLOCK_UNIX_SECONDS 0
#define __CLOCK_TICKS 1
#define __CLOCK_TICKS_PER_SECOND 2
#define __clock_call(which) __syscall(26, (long)(which))

static long __ticks_per_second(void)
{
    static long hz;
    if (!hz) {
        hz = __clock_call(__CLOCK_TICKS_PER_SECOND);
        if (hz <= 0) hz = 512000000L;
    }
    return hz;
}

static long __start_ticks = -1;

time_t time(time_t *t)
{
    long s = __clock_call(__CLOCK_UNIX_SECONDS);
    if (s < 0) s = 0;
    if (t) *t = s;
    return s;
}

int clock_gettime(clockid_t id, struct timespec *ts)
{
    long hz = __ticks_per_second();
    long ticks = __clock_call(__CLOCK_TICKS);
    if (id == CLOCK_REALTIME) {
        ts->tv_sec = time(NULL);
        ts->tv_nsec = (long)((ticks % hz) * (1000000000.0 / (double)hz));
        return 0;
    }
    if (id == CLOCK_PROCESS_CPUTIME_ID) {
        if (__start_ticks < 0) __start_ticks = ticks;
        ticks -= __start_ticks;
    }
    ts->tv_sec = ticks / hz;
    ts->tv_nsec = (long)((ticks % hz) * (1000000000.0 / (double)hz));
    return 0;
}

int gettimeofday(struct timeval *tv, void *tz)
{
    (void)tz;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    tv->tv_sec = ts.tv_sec;
    tv->tv_usec = ts.tv_nsec / 1000;
    return 0;
}

clock_t clock(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (clock_t)(ts.tv_sec * 1000000L + ts.tv_nsec / 1000);
}

double difftime(time_t a, time_t b) { return (double)(a - b); }

static void __wait_ticks(long ticks)
{
    long start = __clock_call(__CLOCK_TICKS);
    while (__clock_call(__CLOCK_TICKS) - start < ticks) {
    }
}

int nanosleep(const struct timespec *request, struct timespec *remaining)
{
    long hz = __ticks_per_second();
    __wait_ticks(request->tv_sec * hz + (long)(request->tv_nsec * ((double)hz / 1e9)));
    if (remaining) remaining->tv_sec = remaining->tv_nsec = 0;
    return 0;
}

unsigned sleep(unsigned seconds) { __wait_ticks((long)seconds * __ticks_per_second()); return 0; }
int usleep(useconds_t usec) { __wait_ticks((long)((double)usec * ((double)__ticks_per_second() / 1e6))); return 0; }

/* Days since 1970-01-01 for a proleptic Gregorian date (month 1-12). */
static long __days_from_civil(long y, long m, long d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

struct tm *gmtime_r(const time_t *t, struct tm *out)
{
    long s = *t;
    long days = s / 86400, rest = s % 86400;
    if (rest < 0) rest += 86400, days--;
    out->tm_hour = (int)(rest / 3600);
    out->tm_min = (int)(rest / 60 % 60);
    out->tm_sec = (int)(rest % 60);
    out->tm_wday = (int)((days % 7 + 11) % 7); /* 1970-01-01 was a Thursday */
    long z = days + 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    long doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long y = yoe + era * 400;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    long d = doy - (153 * mp + 2) / 5 + 1;
    long m = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
    out->tm_year = (int)(y - 1900);
    out->tm_mon = (int)(m - 1);
    out->tm_mday = (int)d;
    out->tm_yday = (int)(days - __days_from_civil(y, 1, 1));
    out->tm_isdst = 0;
    return out;
}

/* Open400i keeps UTC; there are no time zones. */
long timezone;
int daylight;
char *tzname[2] = {"UTC", "UTC"};
void tzset(void) {}

struct tm *localtime_r(const time_t *t, struct tm *out) { return gmtime_r(t, out); }
static struct tm __tm;
struct tm *gmtime(const time_t *t) { return gmtime_r(t, &__tm); }
struct tm *localtime(const time_t *t) { return gmtime_r(t, &__tm); }

time_t mktime(struct tm *tm)
{
    long year = tm->tm_year + 1900L, month = tm->tm_mon;
    year += month / 12;
    month %= 12;
    if (month < 0) month += 12, year--;
    long s = __days_from_civil(year, month + 1, 1) * 86400L + (tm->tm_mday - 1L) * 86400L +
             tm->tm_hour * 3600L + tm->tm_min * 60L + tm->tm_sec;
    time_t t = s;
    gmtime_r(&t, tm);
    return t;
}

static const char __day_names[] = "Sunday\0Monday\0Tuesday\0Wednesday\0Thursday\0Friday\0Saturday";
static const char __month_names[] =
    "January\0February\0March\0April\0May\0June\0July\0August\0September\0October\0November\0December";

static const char *__nth_name(const char *names, int n)
{
    while (n-- > 0) names += strlen(names) + 1;
    return names;
}

size_t strftime(char *s, size_t n, const char *fmt, const struct tm *tm)
{
    size_t len = 0;
    char tmp[64];
    if (n == 0) return 0;
    for (; *fmt; fmt++) {
        const char *piece = tmp;
        size_t plen;
        if (*fmt != '%') {
            tmp[0] = *fmt;
            tmp[1] = 0;
        } else {
            fmt++;
            if (*fmt == 'E' || *fmt == 'O') fmt++;
            int wday = tm->tm_wday < 0 || tm->tm_wday > 6 ? 0 : tm->tm_wday;
            int mon = tm->tm_mon < 0 || tm->tm_mon > 11 ? 0 : tm->tm_mon;
            int hour12 = tm->tm_hour % 12 == 0 ? 12 : tm->tm_hour % 12;
            switch (*fmt) {
            case 'a': snprintf(tmp, sizeof(tmp), "%.3s", __nth_name(__day_names, wday)); break;
            case 'A': piece = __nth_name(__day_names, wday); break;
            case 'b': case 'h': snprintf(tmp, sizeof(tmp), "%.3s", __nth_name(__month_names, mon)); break;
            case 'B': piece = __nth_name(__month_names, mon); break;
            case 'c': snprintf(tmp, sizeof(tmp), "%.3s %.3s %2d %02d:%02d:%02d %d", __nth_name(__day_names, wday),
                               __nth_name(__month_names, mon), tm->tm_mday, tm->tm_hour, tm->tm_min,
                               tm->tm_sec, tm->tm_year + 1900); break;
            case 'C': snprintf(tmp, sizeof(tmp), "%02d", (tm->tm_year + 1900) / 100); break;
            case 'd': snprintf(tmp, sizeof(tmp), "%02d", tm->tm_mday); break;
            case 'D': snprintf(tmp, sizeof(tmp), "%02d/%02d/%02d", mon + 1, tm->tm_mday, tm->tm_year % 100); break;
            case 'e': snprintf(tmp, sizeof(tmp), "%2d", tm->tm_mday); break;
            case 'F': snprintf(tmp, sizeof(tmp), "%04d-%02d-%02d", tm->tm_year + 1900, mon + 1, tm->tm_mday); break;
            case 'H': snprintf(tmp, sizeof(tmp), "%02d", tm->tm_hour); break;
            case 'I': snprintf(tmp, sizeof(tmp), "%02d", hour12); break;
            case 'j': snprintf(tmp, sizeof(tmp), "%03d", tm->tm_yday + 1); break;
            case 'm': snprintf(tmp, sizeof(tmp), "%02d", mon + 1); break;
            case 'M': snprintf(tmp, sizeof(tmp), "%02d", tm->tm_min); break;
            case 'n': piece = "\n"; break;
            case 'p': piece = tm->tm_hour < 12 ? "AM" : "PM"; break;
            case 'r': snprintf(tmp, sizeof(tmp), "%02d:%02d:%02d %s", hour12, tm->tm_min, tm->tm_sec,
                               tm->tm_hour < 12 ? "AM" : "PM"); break;
            case 'R': snprintf(tmp, sizeof(tmp), "%02d:%02d", tm->tm_hour, tm->tm_min); break;
            case 's': { struct tm copy = *tm; snprintf(tmp, sizeof(tmp), "%ld", (long)mktime(&copy)); break; }
            case 'S': snprintf(tmp, sizeof(tmp), "%02d", tm->tm_sec); break;
            case 't': piece = "\t"; break;
            case 'T': case 'X': snprintf(tmp, sizeof(tmp), "%02d:%02d:%02d", tm->tm_hour, tm->tm_min, tm->tm_sec); break;
            case 'u': snprintf(tmp, sizeof(tmp), "%d", wday == 0 ? 7 : wday); break;
            case 'w': snprintf(tmp, sizeof(tmp), "%d", wday); break;
            case 'x': snprintf(tmp, sizeof(tmp), "%02d/%02d/%02d", mon + 1, tm->tm_mday, tm->tm_year % 100); break;
            case 'y': snprintf(tmp, sizeof(tmp), "%02d", tm->tm_year % 100); break;
            case 'Y': snprintf(tmp, sizeof(tmp), "%d", tm->tm_year + 1900); break;
            case 'z': piece = "+0000"; break;
            case 'Z': piece = "UTC"; break;
            case '%': piece = "%"; break;
            case 0: fmt--; piece = ""; break;
            default: snprintf(tmp, sizeof(tmp), "%%%c", *fmt); break;
            }
        }
        plen = strlen(piece);
        if (len + plen >= n) return 0;
        memcpy(s + len, piece, plen);
        len += plen;
    }
    s[len] = 0;
    return len;
}

char *asctime(const struct tm *tm)
{
    static char text[32];
    strftime(text, sizeof(text), "%a %b %e %H:%M:%S %Y\n", tm);
    return text;
}

char *ctime(const time_t *t) { return asctime(localtime(t)); }

/* ---- file descriptors: a table over FILE objects ---- */
#define __FD_MAX 32
static FILE *__fds[__FD_MAX];

static FILE *__fd_file(int fd)
{
    if (fd == 0) return stdin;
    if (fd == 1) return stdout;
    if (fd == 2) return stderr;
    if (fd < 3 || fd >= __FD_MAX || !__fds[fd]) {
        errno = EBADF;
        return NULL;
    }
    return __fds[fd];
}

static int __fd_new(FILE *f)
{
    for (int fd = 3; fd < __FD_MAX; fd++)
        if (!__fds[fd]) {
            __fds[fd] = f;
            return fd;
        }
    errno = EMFILE;
    return -1;
}

static void __fd_forget(FILE *f)
{
    for (int fd = 3; fd < __FD_MAX; fd++)
        if (__fds[fd] == f) __fds[fd] = NULL;
}

int fileno(FILE *f)
{
    if (f == stdin) return 0;
    if (f == stdout) return 1;
    if (f == stderr) return 2;
    for (int fd = 3; fd < __FD_MAX; fd++)
        if (__fds[fd] == f) return fd;
    return __fd_new(f);
}

int open(const char *path, int flags, ...)
{
    path = __path(path);
    int access_mode = flags & O_ACCMODE;
    long size = open400i_file_read(path, strlen(path), 0, 0, 0);
    if (size == -13) {
        errno = EACCES;
        return -1;
    }
    int exists = size >= 0;
    if ((flags & O_CREAT) && (flags & O_EXCL) && exists) {
        errno = EEXIST;
        return -1;
    }
    if (!exists && !(flags & O_CREAT)) {
        errno = ENOENT;
        return -1;
    }
    const char *mode;
    if (access_mode == O_RDONLY) mode = "r";
    else if ((flags & O_TRUNC) || !exists) mode = access_mode == O_RDWR ? "w+" : "w";
    else mode = "r+";
    FILE *f = fopen(path, mode);
    if (!f) return -1;
    if (access_mode == O_WRONLY) f->flags &= ~__FILE_READ;
    if (flags & O_APPEND) f->position = f->length;
    if (!exists && fflush(f) != 0) {
        fclose(f);
        return -1;
    }
    int fd = __fd_new(f);
    if (fd < 0) fclose(f);
    return fd;
}

int creat(const char *path, mode_t mode) { (void)mode; return open(path, O_WRONLY | O_CREAT | O_TRUNC); }

ssize_t read(int fd, void *buf, size_t n)
{
    FILE *f = __fd_file(fd);
    if (!f) return -1;
    if ((f->flags & __FILE_CONSOLE) && f != stdin) return 0;
    return (ssize_t)fread(buf, 1, n, f);
}

ssize_t write(int fd, const void *buf, size_t n)
{
    FILE *f = __fd_file(fd);
    if (!f) return -1;
    size_t done = fwrite(buf, 1, n, f);
    if (done < n && f->error) return done ? (ssize_t)done : -1;
    return (ssize_t)done;
}

int close(int fd)
{
    FILE *f = __fd_file(fd);
    if (!f) return -1;
    if (fd < 3) return 0;
    return fclose(f) == 0 ? 0 : -1;
}

off_t lseek(int fd, off_t offset, int whence)
{
    FILE *f = __fd_file(fd);
    if (!f) return -1;
    if (fseek(f, offset, whence) != 0) {
        errno = (f->flags & __FILE_CONSOLE) ? ESPIPE : EINVAL;
        return -1;
    }
    return f->position;
}

int fsync(int fd)
{
    FILE *f = __fd_file(fd);
    if (!f) return -1;
    return fflush(f) == 0 ? 0 : -1;
}

int ftruncate(int fd, off_t length)
{
    FILE *f = __fd_file(fd);
    if (!f) return -1;
    if (!(f->flags & __FILE_WRITE) || length < 0 || !__file_reserve(f, length)) {
        errno = EINVAL;
        return -1;
    }
    if (length > f->length) memset(f->data + f->length, 0, (size_t)(length - f->length));
    f->length = length;
    if (f->position > length) f->position = length;
    return 0;
}

int dup(int fd)
{
    (void)fd;
    errno = ENOSYS;
    return -1;
}

int dup2(int fd, int fd2)
{
    (void)fd;
    (void)fd2;
    errno = ENOSYS;
    return -1;
}

FILE *fdopen(int fd, const char *mode)
{
    (void)mode;
    return __fd_file(fd);
}

int isatty(int fd) { return fd >= 0 && fd < 3; }
char *ttyname(int fd) { return isatty(fd) ? "console" : NULL; }

static void __fill_stat(struct stat *st, mode_t mode, long size)
{
    memset(st, 0, sizeof(*st));
    st->st_mode = mode;
    st->st_nlink = 1;
    st->st_size = size;
    st->st_blksize = 512;
    st->st_blocks = (size + 511) / 512;
}

/* A directory exists while some stream file's name starts with "path/". */
static int __is_directory(const char *path)
{
    size_t n = strlen(path);
    while (n > 0 && path[n - 1] == '/') n--;
    if (n == 0 || (n == 1 && path[0] == '.')) return 1;
    if (n >= 2 && path[n - 1] == '.' && path[n - 2] == '/') n -= 2;
    static unsigned char list[120 * 72];
    long count = open400i_file_list(list, sizeof(list));
    for (long i = 0; i < count; i++) {
        const char *name = (const char *)list + i * 72;
        if (strncmp(name, path, n) == 0 && name[n] == '/') return 1;
    }
    return 0;
}

int stat(const char *path, struct stat *st)
{
    path = __path(path);
    long size = open400i_file_read(path, strlen(path), 0, 0, 0);
    if (size >= 0) {
        __fill_stat(st, S_IFREG | 0644, size);
        return 0;
    }
    if (size == -13) {
        errno = EACCES;
        return -1;
    }
    if (__is_directory(path)) {
        __fill_stat(st, S_IFDIR | 0755, 0);
        return 0;
    }
    errno = size == -22 ? ENAMETOOLONG : ENOENT;
    return -1;
}

int lstat(const char *path, struct stat *st) { return stat(path, st); }

int fstat(int fd, struct stat *st)
{
    FILE *f = __fd_file(fd);
    if (!f) return -1;
    if (f->flags & __FILE_CONSOLE) __fill_stat(st, S_IFCHR | 0600, 0);
    else __fill_stat(st, S_IFREG | 0644, f->length);
    return 0;
}

int access(const char *path, int mode)
{
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    if ((mode & X_OK) && !S_ISDIR(st.st_mode)) {
        errno = EACCES;
        return -1;
    }
    return 0;
}

int unlink(const char *path)
{
    path = __path(path);
    long r = open400i_file_delete(path, strlen(path));
    if (r < 0) {
        errno = r == -13 ? EACCES : ENOENT;
        return -1;
    }
    return 0;
}

int rmdir(const char *path) { (void)path; errno = ENOTEMPTY; return -1; }
int mkdir(const char *path, mode_t mode) { (void)path; (void)mode; return 0; }
int chmod(const char *path, mode_t mode) { (void)mode; struct stat st; return stat(path, &st); }
mode_t umask(mode_t mask) { (void)mask; return 022; }
int link(const char *from, const char *to) { (void)from; (void)to; errno = ENOSYS; return -1; }
int symlink(const char *from, const char *to) { (void)from; (void)to; errno = ENOSYS; return -1; }

char *getcwd(char *buf, size_t size)
{
    if (!buf) {
        size = 2;
        buf = malloc(size);
        if (!buf) return NULL;
    }
    if (size < 2) {
        errno = ERANGE;
        return NULL;
    }
    buf[0] = '.';
    buf[1] = 0;
    return buf;
}

int chdir(const char *path) { (void)path; errno = ENOSYS; return -1; }

char *realpath(const char *path, char *resolved)
{
    size_t n = strlen(path);
    if (!resolved) resolved = malloc(n + 1);
    if (!resolved) return NULL;
    memcpy(resolved, path, n + 1);
    return resolved;
}

int mkstemp(char *pattern)
{
    static unsigned counter;
    size_t n = strlen(pattern);
    if (n < 6 || strcmp(pattern + n - 6, "XXXXXX") != 0) {
        errno = EINVAL;
        return -1;
    }
    for (int tries = 0; tries < 100; tries++) {
        snprintf(pattern + n - 6, 7, "%06u", (unsigned)(++counter * 7919u + (unsigned)time(NULL)) % 1000000u);
        int fd = open(pattern, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0 || errno != EEXIST) return fd;
    }
    return -1;
}

/* ---- one process ---- */
pid_t getpid(void) { return 1; }
char *getlogin(void) { return "OPEN400I"; }
pid_t getppid(void) { return 0; }
uid_t getuid(void) { return (uid_t)__syscall(OPEN400I_SYS_GETUID); }
uid_t geteuid(void) { return getuid(); }
gid_t getgid(void) { return 0; }
gid_t getegid(void) { return 0; }
pid_t fork(void) { errno = ENOSYS; return -1; }
int execvp(const char *file, char *const argv[]) { (void)file; (void)argv; errno = ENOSYS; return -1; }
int pipe(int fds[2]) { (void)fds; errno = ENOSYS; return -1; }
pid_t wait(int *status) { (void)status; errno = ECHILD; return -1; }
pid_t waitpid(pid_t pid, int *status, int options) { (void)pid; (void)status; (void)options; errno = ECHILD; return -1; }
FILE *popen(const char *command, const char *mode) { (void)command; (void)mode; errno = ENOSYS; return NULL; }
int pclose(FILE *f) { (void)f; return -1; }
void _exit(int status) { _Exit(status); }

long sysconf(int name)
{
    if (name == _SC_PAGESIZE) return 4096;
    if (name == _SC_CLK_TCK) return 100;
    errno = EINVAL;
    return -1;
}

/* Signals are only those the program raises itself. */
static __sighandler_t __handlers[NSIG];

__sighandler_t signal(int sig, __sighandler_t handler)
{
    if (sig <= 0 || sig >= NSIG || sig == SIGKILL || sig == SIGSTOP) {
        errno = EINVAL;
        return SIG_ERR;
    }
    __sighandler_t old = __handlers[sig];
    __handlers[sig] = handler;
    return old;
}

int raise(int sig)
{
    if (sig <= 0 || sig >= NSIG) {
        errno = EINVAL;
        return -1;
    }
    __sighandler_t h = __handlers[sig];
    if (h == SIG_IGN) return 0;
    if (h == SIG_DFL) {
        if (sig == SIGCHLD || sig == SIGCONT) return 0;
        fprintf(stderr, "Program ended by signal %d.\n", sig);
        fflush(NULL);
        _Exit(128 + sig);
    }
    h(sig);
    return 0;
}

int kill(int pid, int sig)
{
    if (pid == 1 || pid == 0) return sig == 0 ? 0 : raise(sig);
    errno = ESRCH;
    return -1;
}

/* ---- locale: only "C" ---- */
char *setlocale(int category, const char *locale)
{
    (void)category;
    if (!locale || !*locale || strcmp(locale, "C") == 0 || strcmp(locale, "POSIX") == 0) return "C";
    return NULL;
}

struct lconv *localeconv(void)
{
    static struct lconv c = {".", "", "", "", "", "", "", "", "", "-",
                             CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX};
    return &c;
}

int mblen(const char *s, size_t n) { return !s ? 0 : n == 0 ? -1 : *s ? 1 : 0; }

size_t mbstowcs(wchar_t *dst, const char *src, size_t n)
{
    size_t i = 0;
    for (; src[i]; i++) {
        if (dst) {
            if (i >= n) return i;
            dst[i] = (unsigned char)src[i];
        }
    }
    if (dst && i < n) dst[i] = 0;
    return i;
}

size_t wcstombs(char *dst, const wchar_t *src, size_t n)
{
    size_t i = 0;
    for (; src[i]; i++) {
        if (dst) {
            if (i >= n) return i;
            dst[i] = (char)src[i];
        }
    }
    if (dst && i < n) dst[i] = 0;
    return i;
}

/* ---- no dynamic loading ---- */
void *dlopen(const char *path, int mode) { (void)path; (void)mode; return NULL; }
void *dlsym(void *handle, const char *name) { (void)handle; (void)name; return NULL; }
int dlclose(void *handle) { (void)handle; return 0; }
char *dlerror(void) { return "dynamic loading is not available in Open400i"; }

/* ---- environment: starts empty ---- */
static char **__environment;
static int __environment_count;

static int __env_find(const char *name, size_t n)
{
    for (int i = 0; i < __environment_count; i++)
        if (strncmp(__environment[i], name, n) == 0 && __environment[i][n] == '=') return i;
    return -1;
}

char *getenv(const char *name)
{
    int i = __env_find(name, strlen(name));
    return i < 0 ? NULL : __environment[i] + strlen(name) + 1;
}

int putenv(char *text)
{
    char *eq = strchr(text, '=');
    if (!eq) return unsetenv(text);
    int i = __env_find(text, (size_t)(eq - text));
    if (i >= 0) {
        __environment[i] = text;
        return 0;
    }
    char **bigger = realloc(__environment, sizeof(char *) * (size_t)(__environment_count + 1));
    if (!bigger) {
        errno = ENOMEM;
        return -1;
    }
    __environment = bigger;
    __environment[__environment_count++] = text;
    return 0;
}

int setenv(const char *name, const char *value, int overwrite)
{
    size_t n = strlen(name);
    if (n == 0 || strchr(name, '=')) {
        errno = EINVAL;
        return -1;
    }
    if (!overwrite && __env_find(name, n) >= 0) return 0;
    size_t v = strlen(value);
    char *text = malloc(n + v + 2);
    if (!text) {
        errno = ENOMEM;
        return -1;
    }
    memcpy(text, name, n);
    text[n] = '=';
    memcpy(text + n + 1, value, v + 1);
    return putenv(text);
}

int unsetenv(const char *name)
{
    int i = __env_find(name, strlen(name));
    if (i >= 0) __environment[i] = __environment[--__environment_count];
    return 0;
}

/* ---- getopt ---- */
char *optarg;
int optind = 1, opterr = 1, optopt;

int getopt(int argc, char *const argv[], const char *options)
{
    static int next;
    if (optind >= argc || !argv[optind] || argv[optind][0] != '-' || !argv[optind][1]) return -1;
    if (strcmp(argv[optind], "--") == 0) {
        optind++;
        return -1;
    }
    if (!next) next = 1;
    int c = (unsigned char)argv[optind][next++];
    const char *spec = strchr(options, c);
    if (!spec || c == ':') {
        optopt = c;
        if (!argv[optind][next]) optind++, next = 0;
        return '?';
    }
    if (spec[1] == ':') {
        if (argv[optind][next]) optarg = argv[optind] + next;
        else if (optind + 1 < argc) optarg = argv[++optind];
        else {
            optopt = c;
            optind++;
            next = 0;
            return options[0] == ':' ? ':' : '?';
        }
        optind++;
        next = 0;
    } else if (!argv[optind][next]) {
        optind++;
        next = 0;
    }
    return c;
}

/* ---- more strings and math ---- */
void bzero(void *p, size_t n) { memset(p, 0, n); }
char *index(const char *s, int c) { return strchr(s, c); }
char *rindex(const char *s, int c) { return strrchr(s, c); }
size_t wcslen(const wchar_t *s) { size_t n = 0; while (s[n]) n++; return n; }
long double strtold(const char *s, char **end) { return strtod(s, end); }
int isfinite(double x) { return !isnan(x) && !isinf(x); }
double fmin(double x, double y) { return isnan(x) ? y : isnan(y) ? x : x < y ? x : y; }
double fmax(double x, double y) { return isnan(x) ? y : isnan(y) ? x : x > y ? x : y; }
double cbrt(double x) { return x < 0 ? -pow(-x, 1.0 / 3.0) : pow(x, 1.0 / 3.0); }
double expm1(double x) { return fabs(x) < 1e-5 ? x + x * x / 2 + x * x * x / 6 : exp(x) - 1; }
double log1p(double x) { return fabs(x) < 1e-5 ? x - x * x / 2 + x * x * x / 3 : log(1 + x); }
long lround(double x) { return (long)round(x); }

/* ---- formatted input ---- */
struct __scan {
    const char *s;  /* string source, or NULL */
    FILE *f;        /* file source */
    long count;     /* characters consumed */
};

static int __scan_get(struct __scan *in)
{
    int c;
    if (in->f) c = fgetc(in->f);
    else c = *in->s ? (unsigned char)*in->s++ : EOF;
    if (c != EOF) in->count++;
    return c;
}

static void __scan_unget(struct __scan *in, int c)
{
    if (c == EOF) return;
    in->count--;
    if (in->f) ungetc(c, in->f);
    else in->s--;
}

static int __scan_digit(int c, int base)
{
    int v = isdigit(c) ? c - '0' : isalpha(c) ? tolower(c) - 'a' + 10 : 99;
    return v < base ? v : -1;
}

static int __vscan(struct __scan *in, const char *fmt, va_list ap)
{
    int assigned = 0, converted_any = 0;
    while (*fmt) {
        if (isspace((unsigned char)*fmt)) {
            int c;
            while ((c = __scan_get(in)) != EOF && isspace(c)) {
            }
            __scan_unget(in, c);
            fmt++;
            continue;
        }
        if (*fmt != '%' || fmt[1] == '%') {
            if (*fmt == '%') {
                fmt++;
                int c;
                while ((c = __scan_get(in)) != EOF && isspace(c)) {
                }
                if (c != '%') {
                    __scan_unget(in, c);
                    return c == EOF && !converted_any ? EOF : assigned;
                }
                fmt++;
                continue;
            }
            int c = __scan_get(in);
            if (c != (unsigned char)*fmt) {
                __scan_unget(in, c);
                return c == EOF && !converted_any ? EOF : assigned;
            }
            fmt++;
            continue;
        }
        fmt++;
        int suppress = 0;
        if (*fmt == '*') suppress = 1, fmt++;
        long width = 0;
        while (isdigit((unsigned char)*fmt)) width = width * 10 + (*fmt++ - '0');
        int size = 0; /* -2 hh, -1 h, 0 int, 1 long, 2 long long, 3 long double */
        for (;;) {
            if (*fmt == 'h') size = size == -1 ? -2 : -1;
            else if (*fmt == 'l') size = size == 1 ? 2 : 1;
            else if (*fmt == 'L' || *fmt == 'q') size = 3;
            else if (*fmt == 'j' || *fmt == 'z' || *fmt == 't') size = 1;
            else break;
            fmt++;
        }
        char conv = *fmt++;
        if (conv == 'n') {
            if (!suppress) {
                if (size == -2) *va_arg(ap, signed char *) = (signed char)in->count;
                else if (size == -1) *va_arg(ap, short *) = (short)in->count;
                else if (size >= 1) *va_arg(ap, long *) = in->count;
                else *va_arg(ap, int *) = (int)in->count;
            }
            continue;
        }
        int c;
        if (conv == 'c') {
            if (width == 0) width = 1;
            char *out = suppress ? NULL : va_arg(ap, char *);
            for (long i = 0; i < width; i++) {
                c = __scan_get(in);
                if (c == EOF) return converted_any ? assigned : EOF;
                if (out) out[i] = (char)c;
            }
            converted_any = 1;
            if (!suppress) assigned++;
            continue;
        }
        if (conv == '[') {
            int negate = 0;
            char set[256];
            memset(set, 0, sizeof(set));
            if (*fmt == '^') negate = 1, fmt++;
            if (*fmt == ']') set[']'] = 1, fmt++;
            while (*fmt && *fmt != ']') {
                if (fmt[1] == '-' && fmt[2] && fmt[2] != ']') {
                    for (int k = (unsigned char)fmt[0]; k <= (unsigned char)fmt[2]; k++) set[k] = 1;
                    fmt += 3;
                } else set[(unsigned char)*fmt++] = 1;
            }
            if (*fmt == ']') fmt++;
            char *out = suppress ? NULL : va_arg(ap, char *);
            long n = 0;
            while ((width == 0 || n < width) && (c = __scan_get(in)) != EOF) {
                if (!set[c] != negate) {
                    __scan_unget(in, c);
                    break;
                }
                if (out) out[n] = (char)c;
                n++;
            }
            if (n == 0) return converted_any ? assigned : (c == EOF ? EOF : assigned);
            if (out) out[n] = 0;
            converted_any = 1;
            if (!suppress) assigned++;
            continue;
        }
        while ((c = __scan_get(in)) != EOF && isspace(c)) {
        }
        if (c == EOF) return converted_any ? assigned : EOF;
        if (conv == 's') {
            char *out = suppress ? NULL : va_arg(ap, char *);
            long n = 0;
            while (c != EOF && !isspace(c) && (width == 0 || n < width)) {
                if (out) out[n] = (char)c;
                n++;
                c = __scan_get(in);
            }
            __scan_unget(in, c);
            if (out) out[n] = 0;
            converted_any = 1;
            if (!suppress) assigned++;
            continue;
        }
        char text[80];
        long n = 0, limit = width > 0 && width < 79 ? width : 79;
        if (conv == 'f' || conv == 'e' || conv == 'g' || conv == 'E' || conv == 'G' || conv == 'a') {
            int digits = 0;
            if ((c == '+' || c == '-') && n < limit) text[n++] = (char)c, c = __scan_get(in);
            while (c != EOF && isdigit(c) && n < limit) text[n++] = (char)c, digits++, c = __scan_get(in);
            if (c == '.' && n < limit) {
                text[n++] = (char)c, c = __scan_get(in);
                while (c != EOF && isdigit(c) && n < limit) text[n++] = (char)c, digits++, c = __scan_get(in);
            }
            if (digits && (c == 'e' || c == 'E') && n < limit) {
                text[n++] = (char)c, c = __scan_get(in);
                if ((c == '+' || c == '-') && n < limit) text[n++] = (char)c, c = __scan_get(in);
                while (c != EOF && isdigit(c) && n < limit) text[n++] = (char)c, c = __scan_get(in);
            }
            __scan_unget(in, c);
            text[n] = 0;
            if (!digits) return assigned;
            double d = strtod(text, NULL);
            if (!suppress) {
                if (size >= 1) *va_arg(ap, double *) = d;
                else *va_arg(ap, float *) = (float)d;
                assigned++;
            }
            converted_any = 1;
            continue;
        }
        int base = conv == 'x' || conv == 'X' || conv == 'p' ? 16 : conv == 'o' ? 8 : conv == 'i' ? 0 : 10;
        if ((c == '+' || c == '-') && n < limit) text[n++] = (char)c, c = __scan_get(in);
        if ((base == 0 || base == 16) && c == '0' && n < limit) {
            text[n++] = (char)c, c = __scan_get(in);
            if ((c == 'x' || c == 'X') && n < limit) {
                text[n++] = (char)c, c = __scan_get(in);
                base = 16;
            } else if (base == 0) base = 8;
        }
        if (base == 0) base = 10;
        int digits = n > 0 && text[n - 1] == '0';
        while (c != EOF && __scan_digit(c, base) >= 0 && n < limit) text[n++] = (char)c, digits++, c = __scan_get(in);
        __scan_unget(in, c);
        text[n] = 0;
        if (!digits) return converted_any ? assigned : assigned;
        int is_signed = conv == 'd' || conv == 'i';
        unsigned long long u = is_signed ? (unsigned long long)strtoll(text, NULL, base) : strtoull(text, NULL, base);
        if (!suppress) {
            if (conv == 'p') *va_arg(ap, void **) = (void *)(uintptr_t)u;
            else if (size == -2) *va_arg(ap, char *) = (char)u;
            else if (size == -1) *va_arg(ap, short *) = (short)u;
            else if (size >= 1) *va_arg(ap, long *) = (long)u;
            else *va_arg(ap, int *) = (int)u;
            assigned++;
        }
        converted_any = 1;
    }
    return assigned;
}

int vsscanf(const char *s, const char *fmt, va_list ap)
{
    struct __scan in = {s, NULL, 0};
    return __vscan(&in, fmt, ap);
}

int vfscanf(FILE *f, const char *fmt, va_list ap)
{
    struct __scan in = {NULL, f, 0};
    return __vscan(&in, fmt, ap);
}

int vscanf(const char *fmt, va_list ap) { return vfscanf(stdin, fmt, ap); }

int sscanf(const char *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsscanf(s, fmt, ap);
    va_end(ap);
    return r;
}

int fscanf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfscanf(f, fmt, ap);
    va_end(ap);
    return r;
}

int scanf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfscanf(stdin, fmt, ap);
    va_end(ap);
    return r;
}

long getline(char **line, size_t *size, FILE *f)
{
    size_t n = 0;
    int c;
    if (!*line || *size == 0) {
        *size = 128;
        *line = malloc(*size);
        if (!*line) return -1;
    }
    while ((c = fgetc(f)) != EOF) {
        if (n + 2 > *size) {
            char *bigger = realloc(*line, *size * 2);
            if (!bigger) return -1;
            *line = bigger;
            *size *= 2;
        }
        (*line)[n++] = (char)c;
        if (c == '\n') break;
    }
    if (n == 0) return -1;
    (*line)[n] = 0;
    return (long)n;
}
