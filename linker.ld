/*
 * ============================================================================
 * Open400i Linker Script
 * ============================================================================
 *
 * File: linker.ld
 *
 * Target:
 *      PPC64 Big Endian
 *
 * Output:
 *      ELF64 PowerPC executable
 *
 * ============================================================================
 */


/*
 * Define the executable format.
 */
OUTPUT_FORMAT("elf64-powerpc")


/*
 * Define the target processor architecture.
 */
OUTPUT_ARCH(powerpc:common64)


/*
 * Define the first kernel instruction.
 */
ENTRY(_start)

/* Keep executable pages RX and writable data pages RW. */
PHDRS
{
    text PT_LOAD FLAGS(5); /* PF_R | PF_X */
    data PT_LOAD FLAGS(6); /* PF_R | PF_W */
}


/*
 * ============================================================================
 * MEMORY LAYOUT
 * ============================================================================
 *
 * For the initial prototype, we use a provisional load address.
 *
 * This address is NOT yet a validated QEMU pseries boot address.
 *
 * We will finalize the memory layout after implementing
 * and testing the Open Firmware boot handoff.
 *
 * ============================================================================
 */

SECTIONS
{
    /*
     * Link at 16 MiB. SLOF may relocate the loaded ELF; boot/entry.S computes
     * the runtime delta and applies it to BSS, stack, TOC, and kernel bounds.
     */
    . = 0x01000000;
    __kernel_start = .;


    /*
     * ------------------------------------------------------------------------
     * Executable code
     * ------------------------------------------------------------------------
     */

    .text : ALIGN(16)
    {
        /*
         * Ensure the boot entry point comes first.
         */
        KEEP(*(.text.boot))

        /*
         * Include the remaining kernel code.
         */
        *(.text)
        *(.text.*)
    } :text


    /*
     * ------------------------------------------------------------------------
     * Read-only data
     * ------------------------------------------------------------------------
     */

    .rodata : ALIGN(16)
    {
        *(.rodata)
        *(.rodata.*)
    } :text


    /*
     * ------------------------------------------------------------------------
     * Initialized writable data
     * ------------------------------------------------------------------------
     */

    .data : ALIGN(16)
    {
        *(.data)
        *(.data.*)
    } :data


    /*
     * ------------------------------------------------------------------------
     * Uninitialized data
     * ------------------------------------------------------------------------
     *
     * BSS is not stored as ordinary initialized data in the executable.
     * The startup code must clear it before entering C code.
     */

    .bss (NOLOAD) : ALIGN(16)
    {
        __bss_start = .;

        *(.bss)
        *(.bss.*)

        *(COMMON)

        /* The bootstrap stack must come after every global so its downward
         * growing frames cannot overwrite the first BSS variables. */
        KEEP(*(.bss.stack))

        __bss_end = .;
    } :data

    /* First byte after all kernel-owned static storage. */
    __kernel_end = .;


    /*
     * Remove metadata that is not needed by the kernel.
     */
    /DISCARD/ :
    {
        *(.comment)
        *(.eh_frame)
        *(.note*)
    }
}
