/*
 * Tries to reach the kernel's SYSTEM/ namespace through the MI object
 * syscalls. Every attempt must be refused with -13, and listings must not
 * show SYSTEM/ names, even for objects the kernel attributes to this profile
 * (its job queue). Prints one line and exits 0 only if all checks hold.
 */
#include "open400i_abi.h"

static int name_is_system(const uint8_t *entry)
{
    static const char prefix[] = "SYSTEM/";
    for (unsigned i = 0; i + 1U < sizeof(prefix); ++i)
        if (entry[i] != (uint8_t)prefix[i]) return 0;
    return 1;
}

int main(void)
{
    static const char profiles[] = "SYSTEM/PROFILES";
    static const char planted[] = "system/queue9999";
    static const char failed[] = "SYSTEM namespace reachable from a program\n";
    static const char closed[] = "SYSTEM namespace closed to programs\n";
    uint8_t value[64];
    static uint8_t entries[OPEN400I_OBJECT_LIST_MAX_BYTES];

    long get_result = open400i_object_get(profiles, sizeof(profiles) - 1U,
                                          value, sizeof(value));
    long put_result = open400i_object_put(planted, sizeof(planted) - 1U, "x", 1);
    long delete_result = open400i_object_delete(profiles, sizeof(profiles) - 1U);
    long read_result = open400i_object_set_public_read(profiles,
                                                       sizeof(profiles) - 1U, 1);
    long count = open400i_object_list(entries, sizeof(entries));
    int listed = 0;
    for (long i = 0; i < count; ++i)
        listed |= name_is_system(entries + i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
    if (get_result != -13 || put_result != -13 || delete_result != -13 ||
        read_result != -13 || count < 0 || listed) {
        (void)open400i_write(failed, sizeof(failed) - 1U);
        return 1;
    }
    (void)open400i_write(closed, sizeof(closed) - 1U);
    return 0;
}
