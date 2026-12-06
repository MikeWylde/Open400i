/*
 * Deliberately runaway Open400i program: prints one line, then loops
 * forever without making a system call. Used by `make check-time-limit` to
 * show that the kernel's decrementer time limit stops a program that would
 * otherwise hang the (single-threaded) console.
 */
#include "open400i_abi.h"

int main(void)
{
    static const char start[] = "Spinning until the time limit\n";
    (void)open400i_write(start, sizeof(start) - 1);
    volatile unsigned long counter = 0;
    for (;;) ++counter;
    return 0;
}
