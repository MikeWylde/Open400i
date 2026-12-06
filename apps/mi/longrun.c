/*
 * Long-running Open400i program for `make check-time-limit`. It busy-waits
 * for about 3 seconds of timebase with known values in r11, r12, CTR and
 * CR field 7, then checks they are unchanged. Under a time limit longer
 * than one decrementer period, the kernel's decrementer handler interrupts
 * it and resumes it, so this shows the resume path preserves the
 * registers it borrows. Exits with a bit mask of what changed (0 = none).
 *
 * The 3 seconds assume QEMU pseries's 512 MHz timebase; the program has no
 * way to ask the kernel for the frequency.
 */
#include "open400i_abi.h"

#define WAIT_TICKS (3ULL * 512000000ULL)

int main(void)
{
    static const char start[] = "Long run started\n";
    (void)open400i_write(start, sizeof(start) - 1);
    unsigned long bad;
    __asm__ volatile(
        "li      11, 0x1111\n\t"
        "li      12, 0x2222\n\t"
        "li      0, 0x3333\n\t"
        "mtctr   0\n\t"
        "cmpdi   7, 0, 0x3333\n\t"      /* cr7 = EQ for the whole wait */
        "mftb    9\n\t"
        "add     9, 9, %1\n"
        "1:\n\t"
        "mftb    10\n\t"
        "cmpld   6, 10, 9\n\t"
        "blt     6, 1b\n\t"
        "li      %0, 0\n\t"
        "cmpdi   0, 11, 0x1111\n\t"
        "beq     0, 2f\n\t"
        "ori     %0, %0, 1\n"
        "2:\n\t"
        "cmpdi   0, 12, 0x2222\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 2\n"
        "3:\n\t"
        "mfctr   10\n\t"
        "cmpdi   0, 10, 0x3333\n\t"
        "beq     0, 4f\n\t"
        "ori     %0, %0, 4\n"
        "4:\n\t"
        "beq     7, 5f\n\t"
        "ori     %0, %0, 8\n"
        "5:\n"
        : "=&b"(bad)
        : "r"(WAIT_TICKS)
        : "r0", "r9", "r10", "r11", "r12", "ctr", "cr0", "cr6", "cr7",
          "memory");
    if (bad == 0) {
        static const char good[] = "Long run finished: registers preserved\n";
        (void)open400i_write(good, sizeof(good) - 1);
    } else {
        static const char lost[] = "Long run finished: register changed\n";
        (void)open400i_write(lost, sizeof(lost) - 1);
    }
    return (int)bad;
}
