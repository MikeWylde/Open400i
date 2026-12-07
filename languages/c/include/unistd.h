#ifndef _UNISTD_H
#define _UNISTD_H
#include <sys/types.h>
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif
ssize_t read(int fd, void *buf, size_t n);
ssize_t write(int fd, const void *buf, size_t n);
int close(int fd);
off_t lseek(int fd, off_t offset, int whence);
int unlink(const char *path);
int rmdir(const char *path);
int access(const char *path, int mode);
char *getcwd(char *buf, size_t size);
int chdir(const char *path);
pid_t getpid(void);
pid_t getppid(void);
uid_t getuid(void);
uid_t geteuid(void);
gid_t getgid(void);
gid_t getegid(void);
int isatty(int fd);
unsigned sleep(unsigned seconds);
int usleep(useconds_t usec);
int dup(int fd);
int dup2(int fd, int fd2);
int fsync(int fd);
int ftruncate(int fd, off_t length);
void _exit(int status);
long sysconf(int name);
char *ttyname(int fd);
char *getlogin(void);
int link(const char *from, const char *to);
int symlink(const char *from, const char *to);
pid_t fork(void);
int execvp(const char *file, char *const argv[]);
int pipe(int fds[2]);
int getopt(int argc, char *const argv[], const char *options);
extern char *optarg;
extern int optind, opterr, optopt;
#define _SC_PAGESIZE 30
#define _SC_CLK_TCK 2
#endif
