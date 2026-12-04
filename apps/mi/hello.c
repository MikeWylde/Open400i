/* Small freestanding example for the versioned Open400i syscall ABI. */
#include "open400i_abi.h"

int main(void)
{
    static const char greeting[] = "Hello from an Open400i program\n";
    static const char pointer_check[] = "Invalid write pointer rejected OK\n";

    if (open400i_abi_version() != OPEN400I_MI_ABI_VERSION)
        return 1;
    if (open400i_getuid() != OPEN400I_DEFAULT_USER_ID)
        return 5;
    /* This supervisor-only address must be rejected before the kernel reads it. */
    if (open400i_write((const void *)0x01400000U, 1) != -14)
        return 2;
    if (open400i_write(pointer_check, sizeof(pointer_check) - 1) < 0)
        return 3;
    if (open400i_write(greeting, sizeof(greeting) - 1) < 0)
        return 4;
    return 0;
}
