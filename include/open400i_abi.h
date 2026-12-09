#ifndef OPEN400I_ABI_H
#define OPEN400I_ABI_H

/*
 * Version 1 of the Open400i user program ABI.
 *
 * This describes the register contract only. The current kernel implements a
 * first protected address layout, but not a general process VM subsystem.
 */
#include <stdint.h>

#define OPEN400I_MI_ABI_VERSION 1U
#define OPEN400I_DEFAULT_USER_ID 1000U
#define OPEN400I_GUEST_USER_ID 2000U
#define OPEN400I_OBJECT_NAME_BYTES 32U
/* 16 KiB since 2026-12-06 (4 KiB before; see SELECTOR_FORMAT 3). */
#define OPEN400I_OBJECT_MAX_BYTES 16384U
#define OPEN400I_OBJECT_LIST_ENTRY_BYTES 40U
/*
 * Live objects the store can hold. Each signed-on profile uses up to 7
 * SYSTEM objects (queue, 4 job logs, status index, messages). A buffer of
 * OPEN400I_OBJECT_LIST_MAX_BYTES always holds a full listing (5 KiB; the
 * user stack has been 1 MiB since 2026-12-06, one 4 KiB page before).
 */
#define OPEN400I_OBJECT_MAX_COUNT 128U
/* Longest data queue entry (CRTDTAQ ... MAXLEN(1-128)). */
#define OPEN400I_DATA_QUEUE_MAX_ENTRY 128U
/* Longest data queue key (CRTDTAQ ... KEYLEN(1-32)), and receive orders. */
#define OPEN400I_DATA_QUEUE_MAX_KEY 32U
#define OPEN400I_DTAQ_KEY_EQ 0U
#define OPEN400I_DTAQ_KEY_NE 1U
#define OPEN400I_DTAQ_KEY_GT 2U
#define OPEN400I_DTAQ_KEY_GE 3U
#define OPEN400I_DTAQ_KEY_LT 4U
#define OPEN400I_DTAQ_KEY_LE 5U
/* Longest record (CRTPF ... RCDLEN(1-128)). */
#define OPEN400I_RECORD_MAX_LENGTH 128U
#define OPEN400I_OBJECT_LIST_MAX_BYTES \
    (OPEN400I_OBJECT_MAX_COUNT * OPEN400I_OBJECT_LIST_ENTRY_BYTES)

enum open400i_syscall_number {
    OPEN400I_SYS_ABI_VERSION = 0,
    OPEN400I_SYS_WRITE = 1,
    OPEN400I_SYS_EXIT = 2,
    OPEN400I_SYS_OBJECT_PUT = 3,
    OPEN400I_SYS_OBJECT_GET = 4,
    OPEN400I_SYS_OBJECT_DELETE = 5,
    OPEN400I_SYS_OBJECT_LIST = 6,
    OPEN400I_SYS_GETUID = 7,
    OPEN400I_SYS_OBJECT_PUBLIC_READ = 8,
    OPEN400I_SYS_OBJECT_GROUP_READ = 9,
    /*
     * Data queues (added 2026-12-06 without changing the ABI version; an
     * older kernel answers -38). SEND(name, name_length, data, length)
     * returns the entries now waiting; RECEIVE(name, name_length, buffer,
     * capacity) returns the oldest entry's length and removes it, -11 when
     * the queue is empty (it never waits), or -75 when the buffer is too
     * short (the entry stays). Other errors: -2 no such object, -13 no
     * authority, -74 not a data queue, -90 entry longer than the queue's
     * MAXLEN, -28 queue full.
     */
    OPEN400I_SYS_DTAQ_SEND = 10,
    OPEN400I_SYS_DTAQ_RECEIVE = 11,
    /*
     * Record files (added 2026-12-06, same ABI version). READ(name,
     * name_length, rrn, buffer, capacity) copies the whole record (RCDLEN
     * bytes, blank-padded) and returns RCDLEN. READ_KEY(name, name_length,
     * key, key_length, buffer, capacity) does the same for the record with
     * that key (blank-padded to KEYLEN) and returns its RRN. ADD(name,
     * name_length, data, length) appends a blank-padded record and returns
     * its RRN. Errors: -2 no such object, -13 no authority, -74 not a record
     * file, -61 no such record or key, -75 buffer shorter than RCDLEN, -90
     * data longer than RCDLEN, -28 file full, -17 duplicate key, -22 a key
     * for an unkeyed file or a key longer than KEYLEN.
     */
    OPEN400I_SYS_RECORD_READ = 12,
    OPEN400I_SYS_RECORD_READ_KEY = 13,
    OPEN400I_SYS_RECORD_ADD = 14,
    /*
     * READ_NEXT(name, name_length, key, key_length, buffer, capacity): the
     * record with the next higher key (key_length 0: the lowest), returning
     * its RRN, or -61 after the last; keyed files only. UPDATE(name,
     * name_length, rrn, data, length) replaces a live record (0, or -61, -90,
     * -17). DELETE(name, name_length, rrn) deletes one (0 or -61).
     */
    OPEN400I_SYS_RECORD_READ_NEXT = 15,
    OPEN400I_SYS_RECORD_UPDATE = 16,
    OPEN400I_SYS_RECORD_DELETE = 17,
    /*
     * PARAMETER(index, buffer, capacity) (2026-12-06): copies parameter
     * `index` (from 0) of `CALL program PARM(...)` and returns its length, or
     * -61 when there is no such parameter, -75 when the buffer is too short.
     */
    OPEN400I_SYS_PARAMETER = 18,
    /*
     * SET_RESULT(text, length) (2026-12-06): the program's result, up to
     * OPEN400I_PARAMETER_MAX_BYTES, for `CALL ... RTNVAL(&var)` in a script
     * (the console prints it). A later call replaces it. 0 or -90.
     */
    OPEN400I_SYS_SET_RESULT = 19,
    /*
     * RECORD_DESCRIBE(name, name_length, buffer, capacity) (2026-12-06):
     * the file's layout (see include/open400i_record.h for the format and
     * helpers). Returns the field count (0 for a file without fields), or
     * -75 if the capacity is too short, plus the record-file errors.
     */
    OPEN400I_SYS_RECORD_DESCRIBE = 20,
    /*
     * Stream files (2026-12-06, same ABI version; see kernel/stream_file.c):
     * byte files of up to OPEN400I_STREAM_FILE_MAX_BYTES named like
     * "hello.c" or "src/demo.c". FILE_READ(name, name_length, buffer,
     * capacity, offset) copies up to `capacity` bytes from `offset` and
     * returns the count, or with capacity 0 returns the file's size.
     * FILE_WRITE(name, name_length, data, length) creates or replaces the
     * whole file (0). FILE_DELETE(name, name_length) (0). FILE_LIST(buffer,
     * capacity): OPEN400I_STREAM_FILE_LIST_ENTRY_BYTES per readable file
     * (name NUL-padded to 64 bytes, then size and owner, big-endian 32-bit);
     * returns the count. Errors: -2 no such file, -13 not the owner, -22 bad
     * name, -27 too big, -28 disk area or directory full, -5 disk error, -19
     * no stream-file area on this disk.
     */
    OPEN400I_SYS_FILE_READ = 21,
    OPEN400I_SYS_FILE_WRITE = 22,
    OPEN400I_SYS_FILE_DELETE = 23,
    OPEN400I_SYS_FILE_LIST = 24,
    /*
     * MEMORY(bytes) (2026-12-06): adds `bytes` (rounded up to 4 KiB) of zeroed,
     * writable memory right after the program's previous end and returns its
     * address; the first call starts at the page after the ELF segments.
     * -12 when the space below the stack (about 61 MiB in all) runs out.
     */
    OPEN400I_SYS_MEMORY = 25,
    /*
     * CLOCK(which) (2026-12-07): 0 the wall clock as seconds since
     * 1970-01-01 UTC (-19 when the machine has no clock), 1 the timebase
     * (a counter that only grows), 2 timebase ticks per second.
     */
    OPEN400I_SYS_CLOCK = 26,
    /*
     * INPUT(buffer, capacity) (2026-12-07): writes "Input> " on the console
     * and waits for one line typed there (an empty line is an answer).
     * Copies at most capacity bytes, without the line end, and returns the
     * count. A line is at most OPEN400I_INPUT_MAX_BYTES - 1 characters.
     */
    OPEN400I_SYS_INPUT = 27,
    /*
     * CALL_PROGRAM(name, name_length, parameters, count) (2026-12-07): runs
     * the program stream file NAME.PGM (name: 1-10 letters, digits or _)
     * in this job, then returns here. parameters points to count (at most
     * OPEN400I_PARAMETER_MAX) entries of three doublewords: a buffer's
     * address, the length of the value in it and its capacity (at most
     * OPEN400I_PARAMETER_MAX_BYTES). The program gets the values as its
     * parameters; what it leaves in them with SET_PARAMETER comes back into
     * the buffers, with the new lengths in the entries. Returns 0 when the
     * program ended with status 0, 0x10000 + its status when it ended with
     * another, 0x20000 + the run status when it was stopped (a fault or the
     * time limit); -2 no such program, -13 not authorized, -11 calls nested
     * too deep (4 programs at once), -12 no room to save this program.
     */
    OPEN400I_SYS_CALL_PROGRAM = 28,
    /*
     * SET_PARAMETER(index, value, length) (2026-12-07): replaces this
     * program's parameter `index` (from 0) with length bytes (at most
     * OPEN400I_PARAMETER_MAX_BYTES), which a CALL_PROGRAM caller gets back.
     * -61 when the program has no such parameter.
     */
    OPEN400I_SYS_SET_PARAMETER = 29,
    /*
     * RECORD_POSITION(name, name_length | op << 16 | parts << 24, key,
     * key_length | from << 32, buffer, capacity) (2026-12-07): finds a
     * record by its place in the file's key order (a logical file's key
     * when `name` is one) and copies it like RECORD_READ; returns its RRN.
     * op is one of OPEN400I_RECORD_FIRST ... _PREV below. `key` is the key
     * fields one after another, as they are in the record (blank-padded to
     * the length of the first `parts` key fields; parts 0: all of them).
     * NEXT and PREV step from the record at RRN `from` in key order (equal
     * keys in RRN order); with key_length 0 they take that record's key,
     * otherwise the full key given, so the record may be gone. A file
     * without a key is in RRN order and takes FIRST, LAST, NEXT and PREV.
     * -61 when no record is there; -22 for a bad op, parts or key.
     */
    OPEN400I_SYS_RECORD_POSITION = 30,
    /*
     * SQL(text, length, buffer, capacity) (2026-12-07): runs one SQL
     * statement (the SQL command's subset) for the program, writing
     * nothing to the console. A SELECT returns its row count and leaves
     * [items u16][rows u32] then each row's values (length byte, text) in
     * the buffer; another statement returns the rows it changed. A
     * failure returns -(message number) with the message in the buffer.
     * A program's transaction (BEGIN) ends with the program. Embedded
     * SQL (languages/sql) is built on it.
     */
    OPEN400I_SYS_SQL = 31,
    /*
     * Call 32 (2026-12-09), SCREEN: r3 display file name, r4 name length,
     * r5 field values, r6 their length, r7 the buffer's capacity. The
     * values are lines "NAME=value" (newline-separated, at most 16 names
     * of 1-10 letters, digits or _, values of at most 32 characters). The
     * kernel shows the display file (as SNDRCVF does, IN fields edited
     * together), then writes every name's value back into the buffer the
     * same way. Returns the key that ended the screen (0 Enter, 3 F3,
     * 12 F12) plus the new length << 16, or a negative errno.
     */
    OPEN400I_SYS_SCREEN = 32
};
enum {
    OPEN400I_RECORD_FIRST = 1, /* lowest key */
    OPEN400I_RECORD_LAST = 2,  /* highest key */
    OPEN400I_RECORD_EQ = 3,    /* first record with this key */
    OPEN400I_RECORD_GE = 4,    /* first with this key or the next higher */
    OPEN400I_RECORD_GT = 5,    /* first with a higher key */
    OPEN400I_RECORD_LE = 6,    /* last with this key or the next lower */
    OPEN400I_RECORD_LT = 7,    /* last with a lower key */
    OPEN400I_RECORD_NEXT = 8,  /* the record after `from` */
    OPEN400I_RECORD_PREV = 9   /* the record before `from` */
};
#define OPEN400I_INPUT_MAX_BYTES 256U
#define OPEN400I_STREAM_FILE_NAME_BYTES 64U
#define OPEN400I_STREAM_FILE_MAX_BYTES (32U * 1024U * 1024U)
#define OPEN400I_STREAM_FILE_MAX_COUNT 120U
#define OPEN400I_STREAM_FILE_LIST_ENTRY_BYTES 72U
/* 8 + 16 per field, up to 8 fields (OPEN400I_RECORD_MAX_FIELDS). */
#define OPEN400I_RECORD_DESCRIBE_MAX_BYTES 136U
#define OPEN400I_PARAMETER_MAX 4U
#define OPEN400I_PARAMETER_MAX_BYTES 32U

/* ELFv2 / PPC64 call convention: r0 selects the call; arguments use r3-r8;
 * r3 returns the result. Applications use ordinary `sc` (level 0). The
 * distinct `sc 1` encoding is reserved for supervisor hypercalls. */
static inline long open400i_syscall6(long number, uintptr_t a0, uintptr_t a1,
                                     uintptr_t a2, uintptr_t a3,
                                     uintptr_t a4, uintptr_t a5)
{
    register long r0 __asm__("r0") = number;
    register uintptr_t r3 __asm__("r3") = a0;
    register uintptr_t r4 __asm__("r4") = a1;
    register uintptr_t r5 __asm__("r5") = a2;
    register uintptr_t r6 __asm__("r6") = a3;
    register uintptr_t r7 __asm__("r7") = a4;
    register uintptr_t r8 __asm__("r8") = a5;

    __asm__ volatile("sc"
                     : "+r"(r0), "+r"(r3), "+r"(r4), "+r"(r5),
                       "+r"(r6), "+r"(r7), "+r"(r8)
                     :
                     : "memory", "r9", "r10", "r11", "r12", "cr0",
                       "ctr", "xer", "lr");
    return (long)r3;
}

static inline long open400i_abi_version(void)
{
    return open400i_syscall6(OPEN400I_SYS_ABI_VERSION, 0, 0, 0, 0, 0, 0);
}

/* Return the kernel-assigned identity for the current sequential job. */
static inline long open400i_getuid(void)
{
    return open400i_syscall6(OPEN400I_SYS_GETUID, 0, 0, 0, 0, 0, 0);
}

static inline long open400i_write(const void *buffer, uint64_t length)
{
    return open400i_syscall6(OPEN400I_SYS_WRITE, (uintptr_t)buffer, length,
                             0, 0, 0, 0);
}

/* Object names use the documented NAME or LIBRARY/NAME form. */
static inline long open400i_object_put(const char *name, uint64_t name_length,
                                       const void *data, uint64_t data_length)
{
    return open400i_syscall6(OPEN400I_SYS_OBJECT_PUT, (uintptr_t)name,
                             name_length, (uintptr_t)data, data_length,
                             0, 0);
}

/*
 * Shows display file `name` with the values in `fields` ("NAME=value"
 * lines, `length` bytes); the values come back in `fields` (up to
 * `capacity` bytes), *length is their new length. Returns 0 (Enter), 3 (F3),
 * 12 (F12), or a negative errno.
 */
static inline long open400i_screen(const char *name, uint64_t name_length,
                                   char *fields, uint64_t *length, uint64_t capacity)
{
    long result = open400i_syscall6(OPEN400I_SYS_SCREEN, (uintptr_t)name, name_length,
                                    (uintptr_t)fields, *length, capacity, 0);
    if (result < 0) return result;
    *length = (uint64_t)result >> 16;
    return result & 0xFFFF;
}

static inline long open400i_object_get(const char *name, uint64_t name_length,
                                       void *data, uint64_t capacity)
{
    return open400i_syscall6(OPEN400I_SYS_OBJECT_GET, (uintptr_t)name,
                             name_length, (uintptr_t)data, capacity, 0, 0);
}

static inline long open400i_object_delete(const char *name,
                                          uint64_t name_length)
{
    return open400i_syscall6(OPEN400I_SYS_OBJECT_DELETE, (uintptr_t)name,
                             name_length, 0, 0, 0, 0);
}

static inline long open400i_dtaq_send(const char *name, uint64_t name_length,
                                     const void *data, uint64_t length)
{
    return open400i_syscall6(OPEN400I_SYS_DTAQ_SEND, (uintptr_t)name,
                             name_length, (uintptr_t)data, length, 0, 0);
}

static inline long open400i_dtaq_receive(const char *name, uint64_t name_length,
                                        void *buffer, uint64_t capacity)
{
    return open400i_syscall6(OPEN400I_SYS_DTAQ_RECEIVE, (uintptr_t)name,
                             name_length, (uintptr_t)buffer, capacity, 0, 0);
}

/*
 * Keyed receive (2026-12-06): call 11 with r7 the key and r8 its length
 * (bits 0-7) and order (bits 8-15, OPEN400I_DTAQ_KEY_*). A key length of 0
 * is a plain receive, so older programs (r7 = r8 = 0) are unaffected.
 */
static inline long open400i_dtaq_receive_key(const char *name, uint64_t name_length,
                                            void *buffer, uint64_t capacity,
                                            const char *key, uint64_t key_length,
                                            uint64_t order)
{
    return open400i_syscall6(OPEN400I_SYS_DTAQ_RECEIVE, (uintptr_t)name,
                             name_length, (uintptr_t)buffer, capacity,
                             (uintptr_t)key, (key_length & 0xFFU) | (order & 0xFFU) << 8);
}

static inline long open400i_record_read(const char *file, uint64_t file_length,
                                       uint64_t rrn, void *buffer, uint64_t capacity)
{
    return open400i_syscall6(OPEN400I_SYS_RECORD_READ, (uintptr_t)file, file_length,
                             rrn, (uintptr_t)buffer, capacity, 0);
}

static inline long open400i_record_read_key(const char *file, uint64_t file_length,
                                           const char *key, uint64_t key_length,
                                           void *buffer, uint64_t capacity)
{
    return open400i_syscall6(OPEN400I_SYS_RECORD_READ_KEY, (uintptr_t)file,
                             file_length, (uintptr_t)key, key_length,
                             (uintptr_t)buffer, capacity);
}

static inline long open400i_record_add(const char *file, uint64_t file_length,
                                      const void *data, uint64_t length)
{
    return open400i_syscall6(OPEN400I_SYS_RECORD_ADD, (uintptr_t)file, file_length,
                             (uintptr_t)data, length, 0, 0);
}

static inline long open400i_record_read_next(const char *file, uint64_t file_length,
                                            const char *key, uint64_t key_length,
                                            void *buffer, uint64_t capacity)
{
    return open400i_syscall6(OPEN400I_SYS_RECORD_READ_NEXT, (uintptr_t)file,
                             file_length, (uintptr_t)key, key_length,
                             (uintptr_t)buffer, capacity);
}

static inline long open400i_record_update(const char *file, uint64_t file_length,
                                         uint64_t rrn, const void *data, uint64_t length)
{
    return open400i_syscall6(OPEN400I_SYS_RECORD_UPDATE, (uintptr_t)file, file_length,
                             rrn, (uintptr_t)data, length, 0);
}

static inline long open400i_record_delete(const char *file, uint64_t file_length,
                                         uint64_t rrn)
{
    return open400i_syscall6(OPEN400I_SYS_RECORD_DELETE, (uintptr_t)file, file_length,
                             rrn, 0, 0, 0);
}

static inline long open400i_parameter(uint64_t index, void *buffer, uint64_t capacity)
{
    return open400i_syscall6(OPEN400I_SYS_PARAMETER, index, (uintptr_t)buffer,
                             capacity, 0, 0, 0);
}

static inline long open400i_record_describe(const char *file, uint64_t file_length,
                                            void *buffer, uint64_t capacity)
{
    return open400i_syscall6(OPEN400I_SYS_RECORD_DESCRIBE, (uintptr_t)file, file_length,
                             (uintptr_t)buffer, capacity, 0, 0);
}

static inline long open400i_record_position(const char *file, uint64_t file_length,
                                            uint64_t op, uint64_t parts,
                                            const void *key, uint64_t key_length,
                                            uint64_t from, void *buffer, uint64_t capacity)
{
    return open400i_syscall6(OPEN400I_SYS_RECORD_POSITION, (uintptr_t)file,
                             file_length | (op << 16) | (parts << 24), (uintptr_t)key,
                             key_length | (from << 32), (uintptr_t)buffer, capacity);
}

static inline long open400i_set_result(const void *text, uint64_t length)
{
    return open400i_syscall6(OPEN400I_SYS_SET_RESULT, (uintptr_t)text, length,
                             0, 0, 0, 0);
}

static inline long open400i_object_list(void *entries, uint64_t capacity)
{
    return open400i_syscall6(OPEN400I_SYS_OBJECT_LIST, (uintptr_t)entries,
                             capacity, 0, 0, 0, 0);
}

/* Owners can grant or revoke read and list visibility for all users. */
static inline long open400i_object_set_public_read(const char *name,
                                                  uint64_t name_length,
                                                  int enabled)
{
    return open400i_syscall6(OPEN400I_SYS_OBJECT_PUBLIC_READ,
                             (uintptr_t)name, name_length,
                             (uintptr_t)(uint32_t)enabled, 0, 0, 0);
}

/* Owners can grant or revoke read and list access to their assigned group. */
static inline long open400i_object_set_group_read(const char *name,
                                                  uint64_t name_length,
                                                  int enabled)
{
    return open400i_syscall6(OPEN400I_SYS_OBJECT_GROUP_READ,
                             (uintptr_t)name, name_length,
                             (uintptr_t)(uint32_t)enabled, 0, 0, 0);
}

static inline void open400i_exit(int status)
{
    (void)open400i_syscall6(OPEN400I_SYS_EXIT, (uintptr_t)status, 0, 0, 0, 0, 0);
    for (;;) __asm__ volatile("or 27,27,27" ::: "memory");
}

#endif
