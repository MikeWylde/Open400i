/* Store a named value so the companion program can read it after reboot. */
#include "open400i_abi.h"

int main(void)
{
    static const char name[] = "DEMO/NOTE";
    static const char value[] = "persisted across guest reboot";
    static const char success[] = "Persistent object committed\n";
    static const char failure[] = "Persistent object write failed\n";

    if (open400i_object_put(name, sizeof(name) - 1U,
                            value, sizeof(value) - 1U) != 0) {
        (void)open400i_write(failure, sizeof(failure) - 1U);
        return 1;
    }
    if (open400i_object_set_group_read(name, sizeof(name) - 1U, 1) != 0) {
        (void)open400i_write(failure, sizeof(failure) - 1U);
        return 2;
    }
    (void)open400i_write(success, sizeof(success) - 1U);
    return 0;
}
