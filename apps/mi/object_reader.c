/* Find and read the value written by object_writer on an earlier boot. */
#include "open400i_abi.h"

int main(void)
{
    static const char name[] = "demo/note";
    static const char expected[] = "persisted across guest reboot";
    static const char success[] = "Persistent object survived reboot\n";
    uint8_t entries[32U * OPEN400I_OBJECT_LIST_ENTRY_BYTES];
    uint8_t value[64];

    long list_count = open400i_object_list(entries, sizeof(entries));
    if (list_count < 1) {
        (void)open400i_write("Object list lookup failed\n", 26);
        return 1;
    }
    long get_result = open400i_object_get(name, sizeof(name) - 1U, value,
                                          sizeof(value));
    if (get_result != (long)(sizeof(expected) - 1U)) {
        (void)open400i_write("Object read failed\n", 19);
        return 2;
    }
    (void)open400i_write("DEMO/NOTE\n", 10);
    (void)open400i_write(value, sizeof(expected) - 1U);
    (void)open400i_write("\n", 1);
    /* GUEST can read and list the public value, but cannot delete it. */
    if (open400i_object_delete(name, sizeof(name) - 1U) != -13 ||
        open400i_object_set_group_read(name, sizeof(name) - 1U, 0) != -13 ||
        open400i_object_list(entries, sizeof(entries)) < 1) {
        (void)open400i_write("Object authority check failed\n", 30);
        return 3;
    }
    (void)open400i_write(success, sizeof(success) - 1U);
    return 0;
}
