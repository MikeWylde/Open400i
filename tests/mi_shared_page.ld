/* Test only: the pre-2026-12-06 layout, where .data shares the last text
 * page. The kernel must refuse such an ELF (load error 9). */
OUTPUT_FORMAT("elf64-powerpc")
OUTPUT_ARCH(powerpc:common64)
ENTRY(_start)
PHDRS
{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}
SECTIONS
{
    /* Segment one is isolated from the kernel's segment-zero mappings. */
    . = 0x10000000;
    .text : ALIGN(16) { KEEP(*(.text.start)) *(.text .text.*) } :text
    .rodata : ALIGN(16) { *(.rodata .rodata.*) } :text
    .data : ALIGN(16) { *(.data .data.*) } :data
    .bss (NOLOAD) : ALIGN(16) { *(.bss .bss.*) *(COMMON) } :data
    /DISCARD/ : { *(.comment) *(.eh_frame) *(.note*) }
}
