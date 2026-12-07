#ifndef _OPEN400I_USER_H
#define _OPEN400I_USER_H
/* Open400i system calls for C programs compiled with occ. */
#define OPEN400I_SYS_WRITE 1
#define OPEN400I_SYS_EXIT 2
#define OPEN400I_SYS_OBJECT_PUT 3
#define OPEN400I_SYS_OBJECT_GET 4
#define OPEN400I_SYS_OBJECT_DELETE 5
#define OPEN400I_SYS_GETUID 7
#define OPEN400I_SYS_PARAMETER 18
#define OPEN400I_SYS_SET_RESULT 19
#define OPEN400I_SYS_FILE_READ 21
#define OPEN400I_SYS_FILE_WRITE 22
#define OPEN400I_SYS_FILE_DELETE 23
#define OPEN400I_SYS_FILE_LIST 24
#define OPEN400I_SYS_MEMORY 25
#define OPEN400I_SYS_CLOCK 26
#define OPEN400I_SYS_INPUT 27
#define open400i_write(p, n) __syscall(OPEN400I_SYS_WRITE, (long)(p), (long)(n))
#define open400i_object_put(name, nl, data, len) __syscall(OPEN400I_SYS_OBJECT_PUT, (long)(name), (long)(nl), (long)(data), (long)(len))
#define open400i_object_get(name, nl, data, cap) __syscall(OPEN400I_SYS_OBJECT_GET, (long)(name), (long)(nl), (long)(data), (long)(cap))
#define open400i_object_delete(name, nl) __syscall(OPEN400I_SYS_OBJECT_DELETE, (long)(name), (long)(nl))
#define open400i_parameter(i, buf, cap) __syscall(OPEN400I_SYS_PARAMETER, (long)(i), (long)(buf), (long)(cap))
#define open400i_set_result(p, n) __syscall(OPEN400I_SYS_SET_RESULT, (long)(p), (long)(n))
/* Stream files: read returns bytes copied (capacity 0: the file's size). */
#define open400i_file_read(name, nl, buf, cap, off) __syscall(OPEN400I_SYS_FILE_READ, (long)(name), (long)(nl), (long)(buf), (long)(cap), (long)(off))
#define open400i_file_write(name, nl, data, len) __syscall(OPEN400I_SYS_FILE_WRITE, (long)(name), (long)(nl), (long)(data), (long)(len))
#define open400i_file_delete(name, nl) __syscall(OPEN400I_SYS_FILE_DELETE, (long)(name), (long)(nl))
#define open400i_file_list(buf, cap) __syscall(OPEN400I_SYS_FILE_LIST, (long)(buf), (long)(cap))
#endif
