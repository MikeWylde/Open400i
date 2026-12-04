/* Minimal ELFv2 entry point for separately linked Open400i applications. */
    .section ".text.start", "ax"
    .globl _start
    .type _start, @function
_start:
    /* The kernel loader supplies a stack; initialize r2 for ELFv2 C. */
    addis   2, 12, .TOC.-_start@ha
    addi    2, 2, .TOC.-_start@l
    bl      main
    li      0, 2                   /* OPEN400I_SYS_EXIT */
    sc
1:
    b       1b
    .size _start, .-_start
