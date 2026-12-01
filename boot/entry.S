/*
 * ============================================================================
 * Open400i Operating System
 * ============================================================================
 *
 * File:        entry.S
 * Description: Initial PPC64 kernel entry point.
 *
 * Architecture:
 *      PowerPC 64-bit
 *      Big Endian
 *
 * ============================================================================
 *
 * IMPORTANT:
 *
 * This is an initial entry-point prototype.
 *
 * It is NOT yet a complete Open Firmware boot implementation.
 *
 * Before executing this code under QEMU, we must establish the
 * exact firmware handoff convention, processor state, memory map
 * and serial console interface.
 *
 * ============================================================================
 */


    /*
     * Place the entry point in a dedicated section.
     *
     * The linker script will ensure this section appears first
     * in the kernel's executable code.
     */
    .section ".text.boot", "ax"


    /*
     * Export _start so the linker can use it as the ELF entry point.
     */
    .globl _start

    .type _start, @function


/*
 * ============================================================================
 * _start
 * ============================================================================
 *
 * First instruction executed by our kernel.
 *
 * This code assumes that the firmware has already established
 * the processor execution mode required by the kernel.
 *
 * We will validate that assumption during boot integration.
 *
 * ============================================================================
 */

_start:

    /* Preserve the initial register handoff while the BSS is cleared. */
    mr      14, 3
    mr      15, 4
    mr      16, 5
    mr      17, 6
    mr      18, 7
    mr      19, 8
    mr      20, 9
    mr      21, 10
    mr      22, 11
    mr      23, 12

    /*
     * ------------------------------------------------------------------------
     * STEP 1: Initialize the stack pointer
     * ------------------------------------------------------------------------
     *
     * Register r1 is the PowerPC stack pointer.
     *
     * C functions use this register to manage:
     *
     * - Local variables
     * - Function calls
     * - Saved registers
     * - Temporary data
     *
     * We point it to the top of our reserved kernel stack.
     */

    lis     1, __stack_top@highest
    ori     1, 1, __stack_top@higher
    sldi    1, 1, 32
    oris    1, 1, __stack_top@h
    ori     1, 1, __stack_top@l

    /*
     * Align the stack to a 16-byte boundary.
     */
    clrrdi  1, 1, 4


    /*
     * ------------------------------------------------------------------------
     * STEP 2: Clear the BSS section
     * ------------------------------------------------------------------------
     *
     * BSS contains global and static variables that are not explicitly
     * initialized in the source code.
     *
     * According to the C execution environment, these variables
     * must initially contain zero.
     *
     * We perform this initialization manually because our kernel
     * is freestanding and has no C runtime startup code.
     *
     * r3 = beginning of BSS
     * r4 = end of BSS
     */

    lis     3, __bss_start@highest
    ori     3, 3, __bss_start@higher
    sldi    3, 3, 32
    oris    3, 3, __bss_start@h
    ori     3, 3, __bss_start@l


    lis     4, __bss_end@highest
    ori     4, 4, __bss_end@higher
    sldi    4, 4, 32
    oris    4, 4, __bss_end@h
    ori     4, 4, __bss_end@l


/*
 * BSS initialization loop.
 *
 * We clear eight bytes at a time using the std instruction.
 */
clear_bss:

    cmpld   3, 4

    /*
     * If the current address is greater than or equal
     * to the end of BSS, initialization is complete.
     */
    bge     bss_done


    /*
     * Store zero at the current memory address.
     */
    std     0, 0(3)


    /*
     * Move to the next eight-byte memory location.
     */
    addi    3, 3, 8

    b       clear_bss


bss_done:

    /* Snapshot boot registers for diagnosis of the firmware handoff. */
    lis     24, open400i_initial_gprs@highest
    ori     24, 24, open400i_initial_gprs@higher
    sldi    24, 24, 32
    oris    24, 24, open400i_initial_gprs@h
    ori     24, 24, open400i_initial_gprs@l
    std     14, 0(24)
    std     15, 8(24)
    std     16, 16(24)
    std     17, 24(24)
    std     18, 32(24)
    std     19, 40(24)
    std     20, 48(24)
    std     21, 56(24)
    std     22, 64(24)
    std     23, 72(24)


    /*
     * ------------------------------------------------------------------------
     * STEP 3: Prepare kernel_main() arguments
     * ------------------------------------------------------------------------
     *
     * Under the PowerPC 64-bit ELF ABI, the first two integer
     * arguments are passed in registers r3 and r4.
     *
     * The firmware supplies the device-tree pointer in r3 and a reserved
     * value in r4 on the pSeries ELF boot path. Restore both values so C can
     * validate and parse the device tree rather than guessing the RAM map.
     */

    mr      3, 14
    mr      4, 15

    /*
     * ------------------------------------------------------------------------
     * STEP 3.5: Initialize the ELFv2 TOC pointer
     * ------------------------------------------------------------------------
     *
     * Register r2 is the Table of Contents (TOC) pointer.
     *
     * PPC64 ELFv2 compiled C code may use r2 to access global
     * variables and other addressable data.
     *
     * The linker may direct a call to a function's local entry
     * point, which assumes that r2 is already initialized.
     *
     * Therefore, we explicitly load the address of .TOC. here.
     */

    lis     2, .TOC.@highest
    ori     2, 2, .TOC.@higher
    sldi    2, 2, 32
    oris    2, 2, .TOC.@h
    ori     2, 2, .TOC.@l
    /*
     * ------------------------------------------------------------------------
     * STEP 4: Enter the C kernel
     * ------------------------------------------------------------------------
     *
     * bl = branch and link.
     *
     * This instruction transfers execution to kernel_main()
     * and saves the return address in the link register.
     */

    bl      kernel_main


/*
 * ---------------------------------------------------------------------------
 * STEP 5: Kernel halt
 * ---------------------------------------------------------------------------
 *
 * kernel_main() must never return.
 *
 * If it does, remain here instead of executing unknown code.
 */

halt:

    b       halt


    .size _start, .-_start


/*
 * ============================================================================
 * Kernel stack
 * ============================================================================
 *
 * Reserve 16 KiB for the initial kernel stack.
 *
 * The stack grows downward on PowerPC.
 *
 * Therefore, the stack pointer begins at __stack_top.
 *
 * ============================================================================
 */

    /* Keep the stack in its own linker section so it can be placed after all
     * C globals. The stack grows down from __stack_top; placing globals at
     * that same address would let ABI linkage slots overwrite the globals. */
    .section ".bss.stack", "aw", @nobits

    .balign 16

    .globl __stack_bottom

__stack_bottom:

    .skip 16384


    .globl __stack_top

__stack_top:
