/*
 * ============================================================================
 * Open400i Operating System
 * ============================================================================
 *
 * File:        kernel.c
 * Description: Main kernel initialization.
 *
 * ============================================================================
 */

#include "open400i.h"


/*
 * Kernel boot marker.
 *
 * This variable is stored in the BSS section.
 *
 * The boot assembly code must initialize BSS to zero before
 * entering kernel_main().
 *
 * We use this variable to verify that the kernel reached
 * its C initialization stage.
 *
 * The volatile keyword prevents the compiler from optimizing
 * away accesses to this variable.
 */

volatile uint64_t open400i_boot_marker;


/*
 * ============================================================================
 * kernel_main()
 * ============================================================================
 *
 * This is the main entry point of the Open400i kernel.
 *
 * It is called by boot/entry.S.
 *
 * At this early development stage, we do not yet have:
 *
 * - Serial console
 * - Memory manager
 * - Interrupt controller
 * - Device manager
 * - Scheduler
 *
 * Those components will be introduced incrementally.
 *
 * ============================================================================
 */

void kernel_main(uint64_t arg0, uint64_t arg1)
{
    /*
     * The boot arguments are currently unused.
     *
     * We explicitly mark them as unused to avoid compiler warnings.
     */
    (void)arg0;
    (void)arg1;


    /*
     * Store a recognizable 64-bit value.
     *
     * Hexadecimal representation:
     *
     * 0x4F 50 45 4E 34 30 30 49
     *
     * These bytes correspond to the ASCII characters:
     *
     * OPEN400I
     */
    open400i_boot_marker = 0x4F50454E34303049ULL;


    /*
     * Kernel halt loop.
     *
     * We intentionally stop execution here.
     *
     * A real operating system must not return from its kernel
     * entry point to the bootloader.
     *
     * Later, this loop will be replaced with the kernel's
     * main initialization sequence and scheduler.
     */

    for (;;)
    {
        /*
         * Prevent the compiler from removing the loop body.
         *
         * This instruction does not perform useful work.
         * It simply acts as a harmless PowerPC instruction.
         */
        __asm__ volatile ("or 27,27,27" ::: "memory");
    }
}