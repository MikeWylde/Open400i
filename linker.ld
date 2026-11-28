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
     * Provisional kernel load address: 16 MiB.
     */
    . = 0x01000000;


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
    }


    /*
     * ------------------------------------------------------------------------
     * Read-only data
     * ------------------------------------------------------------------------
     */

    .rodata : ALIGN(16)
    {
        *(.rodata)
        *(.rodata.*)
    }


    /*
     * ------------------------------------------------------------------------
     * Initialized writable data
     * ------------------------------------------------------------------------
     */

    .data : ALIGN(16)
    {
        *(.data)
        *(.data.*)
    }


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

        __bss_end = .;
    }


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