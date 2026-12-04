/* Low-memory Book3S system-call vector and user-mode transition. */
    .section ".text.syscall", "ax"
    .align  4
    .globl  open400i_syscall_vector_handler
    .type   open400i_syscall_vector_handler, @function
open400i_syscall_vector_handler:
    /* r0 carries the syscall number; r12 is volatile in the MI ABI. */
    mtspr   273, 0                 /* SPRG1 preserves syscall number. */
    mfspr   12, 272                /* SPRG0 -> syscall frame. */
    std     1, 8(12)
    std     2, 16(12)
    std     3, 24(12)
    std     4, 32(12)
    std     5, 40(12)
    std     6, 48(12)
    std     7, 56(12)
    std     8, 64(12)
    mfspr   0, 273
    std     0, 0(12)
    mfspr   0, 26
    std     0, 256(12)            /* SRR0. */
    mfspr   0, 27
    std     0, 264(12)            /* SRR1. */

    /* Switch to a dedicated kernel stack and TOC for the C dispatcher. */
    mfspr   1, 274
    clrrdi  1, 1, 4
    mfspr   2, 275
    mr      3, 12
    bl      open400i_syscall_dispatch

    /* r3 is nonzero for exit, whose resume PC/MSR were prepared by C. */
    mfspr   12, 272
    ld      0, 256(12)
    mtspr   26, 0
    ld      0, 264(12)
    mtspr   27, 0
    /* Dispatch may replace r1 for SYS_EXIT and r3 with a syscall result. */
    ld      1, 8(12)
    ld      2, 16(12)
    ld      3, 24(12)
    ld      4, 32(12)
    ld      5, 40(12)
    ld      6, 48(12)
    ld      7, 56(12)
    ld      8, 64(12)
    rfid
    .size open400i_syscall_vector_handler, .-open400i_syscall_vector_handler

    .section ".text.program_exception", "ax"
    .align  4
    .globl  open400i_program_vector_handler
    .type   open400i_program_vector_handler, @function
open400i_program_vector_handler:
    li      0, 7
    mtspr   273, 0
    mfspr   12, 272
    std     1, 8(12)
    std     2, 16(12)
    std     3, 24(12)
    std     4, 32(12)
    std     5, 40(12)
    std     6, 48(12)
    std     7, 56(12)
    std     8, 64(12)
    mfspr   0, 273
    std     0, 0(12)
    mfspr   0, 26
    std     0, 256(12)
    mfspr   0, 27
    std     0, 264(12)
    mfspr   0, 19
    std     0, 280(12)
    mfspr   0, 18
    std     0, 288(12)
    mfspr   1, 274
    clrrdi  1, 1, 4
    mfspr   2, 275
    mr      3, 12
    bl      open400i_program_exception_dispatch

    mfspr   12, 272
    ld      0, 256(12)
    mtspr   26, 0
    ld      0, 264(12)
    mtspr   27, 0
    ld      1, 8(12)
    ld      2, 16(12)
    ld      3, 24(12)
    ld      4, 32(12)
    ld      5, 40(12)
    ld      6, 48(12)
    ld      7, 56(12)
    ld      8, 64(12)
    rfid
    .size open400i_program_vector_handler, .-open400i_program_vector_handler

    .globl  open400i_data_vector_handler
    .globl  open400i_instruction_vector_handler
    .globl  open400i_alignment_vector_handler
    .type   open400i_data_vector_handler, @function
    .type   open400i_instruction_vector_handler, @function
    .type   open400i_alignment_vector_handler, @function
open400i_data_vector_handler:
    li      0, 3
    b       .Lfault_vector_common
open400i_instruction_vector_handler:
    li      0, 4
    b       .Lfault_vector_common
open400i_alignment_vector_handler:
    li      0, 6
    b       .Lfault_vector_common

.Lfault_vector_common:
    mtspr   273, 0                 /* Save vector number in SPRG1. */
    mfspr   12, 272
    std     1, 8(12)
    std     2, 16(12)
    std     3, 24(12)
    std     4, 32(12)
    std     5, 40(12)
    std     6, 48(12)
    std     7, 56(12)
    std     8, 64(12)
    mfspr   0, 273
    std     0, 0(12)
    mfspr   0, 26
    std     0, 256(12)
    mfspr   0, 27
    std     0, 264(12)
    mfspr   0, 19
    std     0, 280(12)             /* DAR. */
    mfspr   0, 18
    std     0, 288(12)             /* DSISR. */
    mfspr   1, 274
    clrrdi  1, 1, 4
    mfspr   2, 275
    mr      3, 12
    bl      open400i_program_exception_dispatch
    mfspr   12, 272
    ld      0, 256(12)
    mtspr   26, 0
    ld      0, 264(12)
    mtspr   27, 0
    ld      1, 8(12)
    ld      2, 16(12)
    ld      3, 24(12)
    ld      4, 32(12)
    ld      5, 40(12)
    ld      6, 48(12)
    ld      7, 56(12)
    ld      8, 64(12)
    rfid
    .size open400i_data_vector_handler, .-open400i_data_vector_handler
    .size open400i_instruction_vector_handler, .-open400i_instruction_vector_handler
    .size open400i_alignment_vector_handler, .-open400i_alignment_vector_handler

    .section ".text.userentry", "ax"
    .align  4
    .globl  open400i_user_enter
    .type   open400i_user_enter, @function
/* r3=entry, r4=user stack, r5=initial r3, r6=syscall frame address. */
open400i_user_enter:
    stdu    1, -208(1)
    mflr    0
    std     0, 16(1)
    std     2, 24(1)
    std     14, 32(1)
    std     15, 40(1)
    std     16, 48(1)
    std     17, 56(1)
    std     18, 64(1)
    std     19, 72(1)
    std     20, 80(1)
    std     21, 88(1)
    std     22, 96(1)
    std     23, 104(1)
    std     24, 112(1)
    std     25, 120(1)
    std     26, 128(1)
    std     27, 136(1)
    std     28, 144(1)
    std     29, 152(1)
    std     30, 160(1)
    std     31, 168(1)

    /* Save a private kernel return stack independently of user GPR state. */
    addis   10, 2, open400i_user_kernel_resume_sp@toc@ha
    std     1, open400i_user_kernel_resume_sp@toc@l(10)
    mtspr   272, 6
    mr      12, 3
    mr      11, 4
    mr      1, 11
    mtctr   12
    mr      3, 5
    /* Return to the entry point with PR set after bootstrap mappings exist. */
    mfmsr   0
    li      10, 1
    sldi    10, 10, 15
    andc    0, 0, 10            /* Keep external/decrementer interrupts masked. */
    ori     0, 0, 0x4030       /* PR plus instruction/data relocation. */
    mtspr   27, 0
    mtspr   26, 12
    rfid

    .globl  open400i_user_resume
open400i_user_resume:
    /* SYS_EXIT restored the kernel stack and supervisor MSR with rfid. */
    ld      0, 16(1)
    mtlr    0
    ld      2, 24(1)
    ld      14, 32(1)
    ld      15, 40(1)
    ld      16, 48(1)
    ld      17, 56(1)
    ld      18, 64(1)
    ld      19, 72(1)
    ld      20, 80(1)
    ld      21, 88(1)
    ld      22, 96(1)
    ld      23, 104(1)
    ld      24, 112(1)
    ld      25, 120(1)
    ld      26, 128(1)
    ld      27, 136(1)
    ld      28, 144(1)
    ld      29, 152(1)
    ld      30, 160(1)
    ld      31, 168(1)
    addi    1, 1, 208
    blr
    .size open400i_user_enter, .-open400i_user_enter
