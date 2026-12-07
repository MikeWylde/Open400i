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

    /* SLOF may load the ELF at a different address from its linked VMA.
     * Compute that relocation delta with a PC-relative branch so every
     * absolute startup address and the ELFv2 TOC can be adjusted below. */
    /*
     * 64-bit mode (2026-12-07): the firmware may enter with MSR[SF] clear,
     * that is in 32-bit mode, where record-form instructions (and., cmp
     * with L=0 aside) set CR0 from the low 32 bits only. GCC tests sets of
     * small numbers with a 64-bit mask and and., so codes 32-63 were never
     * matched (the 5250 colors showed it). Set SF, as other 64-bit kernels
     * do; programs inherit it through the MSR copied in syscall.S.
     */
    mfmsr   11
    li      12, 1
    rldicr  12, 12, 63, 0
    or      11, 11, 12
    mtmsrd  11
    isync
    bl      .Lruntime_pc
.Lruntime_pc:
    mflr    25
    lis     27, .Lruntime_pc@highest
    ori     27, 27, .Lruntime_pc@higher
    sldi    27, 27, 32
    oris    27, 27, .Lruntime_pc@h
    ori     27, 27, .Lruntime_pc@l
    subf    26, 27, 25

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
    add     1, 1, 26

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
    add     3, 3, 26


    lis     4, __bss_end@highest
    ori     4, 4, __bss_end@higher
    sldi    4, 4, 32
    oris    4, 4, __bss_end@h
    ori     4, 4, __bss_end@l
    add     4, 4, 26

    /*
     * r0 is the value the loop stores. Firmware leaves it undefined, so set
     * it explicitly: without this, every BSS doubleword started as whatever
     * r0 held at entry (observed as 0x3000 under SLOF), so 4-byte globals at
     * an offset of 4 within a doubleword were not zero at boot.
     */
    li      0, 0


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
    add     24, 24, 26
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
     * Preserve the incoming values for C. QEMU/SLOF may not pass an FDT in
     * r3, so kernel_main validates this argument and scans reserved high RAM
     * for the device tree when the firmware argument is not a valid pointer.
     */

    mr      3, 14
    mr      4, 15
    mr      5, 26                 /* Runtime relocation delta for symbols. */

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
    add     2, 2, 26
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
 * Minimal Book3S decrementer exception handler. kernel_main installs a
 * relative branch to this routine at the architectural 0x900 vector. SPRG0
 * SPRG0 and SPRG1 preserve the two scratch registers; SPRG2 contains the
 * runtime address of the volatile tick counter. The handler reloads DEC and returns
 * with rfid, which restores the interrupted PC and machine state.
 */
    .section ".text.timer", "ax"
    .align  4
    .globl  open400i_timer_vector_handler
    .type   open400i_timer_vector_handler, @function
open400i_timer_vector_handler:
    mtspr   272, 0                 /* SPRG0 = interrupted r0 */
    mtspr   273, 3                 /* SPRG1 = interrupted r3 */

    mfspr   3, 274                 /* SPRG2 = &open400i_timer_ticks */
    /*
     * Careful with r0: in addi/addis/ld/std an RA of 0 means the literal 0,
     * not r0. The original "addi 0, 0, 1" therefore stored 1 on every tick,
     * which is why the boot check only ever saw "1 of 3 ticks". Increment
     * with nor/neg instead (x + 1 == -~x), which use r0 as a register and
     * leave XER[CA] alone.
     */
    ld      0, 0(3)
    nor     0, 0, 0
    neg     0, 0                   /* r0 = ticks + 1 */
    std     0, 0(3)
    /*
     * Reload DEC without touching CR or XER: the interrupted code may be
     * between a compare and its branch, and only r0 and r3 are saved. The
     * next interval is 10,000,000 ticks while fewer than 3 ticks have been
     * counted, else 0x7FFF9680 (several seconds) so the smoke test winds down.
     */
    li      3, 3
    subf    3, 3, 0                /* r3 = ticks - 3 */
    sradi   3, 3, 63               /* r3 = -1 if ticks < 3, else 0 */
    lis     0, 0x7FFF
    andc    0, 0, 3                /* 0x7FFF0000 once 3 ticks are counted */
    oris    0, 0, 0x0098
    ori     0, 0, 0x9680           /* | 10,000,000 */
    mtspr   22, 0                  /* DEC */

    mfspr   3, 273
    mfspr   0, 272
    rfid
    .size open400i_timer_vector_handler, .-open400i_timer_vector_handler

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
