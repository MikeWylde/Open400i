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
#define OPEN400I_OBJECT_MAX_BYTES 4096U
#define OPEN400I_OBJECT_LIST_ENTRY_BYTES 40U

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
    OPEN400I_SYS_OBJECT_GROUP_READ = 9
};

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
