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
    /*
     * CR (2026-12-06): the MI ABI lets a call change only cr0, so the C
     * dispatcher's use of cr1 and cr5-cr7 must not reach the program.
     * Saved in the frame's gpr[28] slot, which nothing else uses.
     */
    mfcr    0
    std     0, 224(12)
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
    /* The program's CR; on SYS_EXIT open400i_user_resume restores the kernel's. */
    ld      0, 224(12)
    mtcrf   0xFF, 0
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
    mflr    0
    std     0, 216(12)             /* LR, in the gpr[27] slot (for reports). */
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

/*
 * Decrementer vector code, copied by install_timeout_vector() to 0x900 and
 * 0x400900 with the handler address patched into the lis/ori pair. Unlike
 * the shared trampoline it saves the user's r12, r11 and CTR first, so the
 * handler can resume the program: SPRG1 = r12, frame gpr[30] = r11,
 * frame gpr[31] = CTR, and r12 = the frame on entry to the handler.
 */
    .globl  open400i_timeout_trampoline
    .globl  open400i_timeout_trampoline_end
open400i_timeout_trampoline:
    mtspr   273, 12
    mfspr   12, 272
    std     11, 240(12)
    mfctr   11
    std     11, 248(12)
    lis     11, 0                  /* Patched: handler bits 31..16. */
    ori     11, 11, 0              /* Patched: handler bits 15..0. */
    mtctr   11
    bctr
open400i_timeout_trampoline_end:

    .globl  open400i_timeout_vector_handler
    .type   open400i_timeout_vector_handler, @function
/*
 * Decrementer while a user program runs. A time limit longer than one
 * decrementer period (0x7FFFFFFF ticks, about 4.2 s at 512 MHz) is split
 * into chunks: while frame->timeout_chunks (offset 296) is nonzero, count
 * one off, reload DEC with a full period, restore r11, r12, CTR and CR
 * (saved in gpr[29]) and return to the program. When no chunks are left,
 * the limit is over and the program is abandoned through the common fault
 * path (vector 9), which returns to the kernel like a bad memory access.
 * Only r11, r12, CTR and CR are touched before the decision; XER and the
 * other registers are never changed on the resume path.
 */
open400i_timeout_vector_handler:
    mfcr    11
    std     11, 232(12)
    ld      11, 296(12)
    cmpdi   11, 0
    beq     1f
    addi    11, 11, -1
    std     11, 296(12)
    lis     11, 0x7FFF
    ori     11, 11, 0xFFFF
    mtspr   22, 11
    ld      11, 232(12)
    mtcrf   0xFF, 11
    ld      11, 248(12)
    mtctr   11
    ld      11, 240(12)
    mfspr   12, 273
    rfid
1:
    /*
     * Time slices (2026-12-14): with frame->slice_ticks (304) set, this is
     * the end of a slice, not of the time limit. Every register goes to
     * frame->save (328: r0-r31, then CR, CTR, LR, XER, SRR0, SRR1) and
     * open400i_slice_dispatch runs on the program's exception stack; it
     * may give other jobs a turn. 0: resume the program as it was;
     * otherwise its time limit is over and it ends through the fault path.
     */
    ld      11, 304(12)
    cmpdi   11, 0
    beq     9f
    std     0, 328(12)
    std     1, 336(12)
    std     2, 344(12)
    std     3, 352(12)
    std     4, 360(12)
    std     5, 368(12)
    std     6, 376(12)
    std     7, 384(12)
    std     8, 392(12)
    std     9, 400(12)
    std     10, 408(12)
    ld      11, 240(12)
    std     11, 416(12)
    mfspr   11, 273
    std     11, 424(12)
    std     13, 432(12)
    std     14, 440(12)
    std     15, 448(12)
    std     16, 456(12)
    std     17, 464(12)
    std     18, 472(12)
    std     19, 480(12)
    std     20, 488(12)
    std     21, 496(12)
    std     22, 504(12)
    std     23, 512(12)
    std     24, 520(12)
    std     25, 528(12)
    std     26, 536(12)
    std     27, 544(12)
    std     28, 552(12)
    std     29, 560(12)
    std     30, 568(12)
    std     31, 576(12)
    ld      11, 232(12)
    std     11, 584(12)
    ld      11, 248(12)
    std     11, 592(12)
    mflr    11
    std     11, 600(12)
    mfxer   11
    std     11, 608(12)
    mfspr   11, 26
    std     11, 616(12)
    mfspr   11, 27
    std     11, 624(12)
    mfspr   1, 274
    clrrdi  1, 1, 4
    mfspr   2, 275
    mr      3, 12
    bl      open400i_slice_dispatch
    mfspr   12, 272
    cmpdi   3, 0
    bne     8f
    ld      11, 616(12)
    mtspr   26, 11
    ld      11, 624(12)
    mtspr   27, 11
    ld      11, 600(12)
    mtlr    11
    ld      11, 608(12)
    mtxer   11
    ld      11, 592(12)
    mtctr   11
    ld      11, 584(12)
    mtcrf   0xFF, 11
    ld      0, 328(12)
    ld      1, 336(12)
    ld      2, 344(12)
    ld      3, 352(12)
    ld      4, 360(12)
    ld      5, 368(12)
    ld      6, 376(12)
    ld      7, 384(12)
    ld      8, 392(12)
    ld      9, 400(12)
    ld      10, 408(12)
    ld      13, 432(12)
    ld      14, 440(12)
    ld      15, 448(12)
    ld      16, 456(12)
    ld      17, 464(12)
    ld      18, 472(12)
    ld      19, 480(12)
    ld      20, 488(12)
    ld      21, 496(12)
    ld      22, 504(12)
    ld      23, 512(12)
    ld      24, 520(12)
    ld      25, 528(12)
    ld      26, 536(12)
    ld      27, 544(12)
    ld      28, 552(12)
    ld      29, 560(12)
    ld      30, 568(12)
    ld      31, 576(12)
    ld      11, 416(12)
    ld      12, 424(12)
    rfid
8:
    /* The time limit is over: report the program's own registers. */
    ld      11, 616(12)
    mtspr   26, 11
    ld      11, 624(12)
    mtspr   27, 11
    ld      11, 600(12)
    mtlr    11
    ld      1, 336(12)
    ld      2, 344(12)
    ld      3, 352(12)
    ld      4, 360(12)
    ld      5, 368(12)
    ld      6, 376(12)
    ld      7, 384(12)
    ld      8, 392(12)
9:
    li      0, 9
    b       .Lfault_vector_common
    .size open400i_timeout_vector_handler, .-open400i_timeout_vector_handler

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

/*
 * More vectors (2026-12-06). Before these were installed, a program that
 * touched an address outside every segment hung the system, and a vector or
 * VSX instruction ran whatever the firmware left at 0xF20/0xF40. Codes: 2
 * machine check, 8 floating point unavailable, 0xA data segment (0x380),
 * 0xB instruction segment (0x480), 0xC facility unavailable (0xF60), 0xD
 * trace, 0xE vector unavailable (0xF20), 0xF VSX unavailable (0xF40).
 */
    .globl  open400i_machine_check_vector_handler
    .globl  open400i_fp_unavailable_vector_handler
    .globl  open400i_data_segment_vector_handler
    .globl  open400i_instruction_segment_vector_handler
    .globl  open400i_facility_vector_handler
    .globl  open400i_trace_vector_handler
    .globl  open400i_vector_unavailable_vector_handler
    .globl  open400i_vsx_unavailable_vector_handler
open400i_machine_check_vector_handler:
    li      0, 2
    b       .Lfault_vector_common
open400i_fp_unavailable_vector_handler:
    li      0, 8
    b       .Lfault_vector_common
open400i_data_segment_vector_handler:
    li      0, 10
    b       .Lfault_vector_common
open400i_instruction_segment_vector_handler:
    li      0, 11
    b       .Lfault_vector_common
open400i_facility_vector_handler:
    li      0, 12
    b       .Lfault_vector_common
open400i_trace_vector_handler:
    li      0, 13
    b       .Lfault_vector_common
open400i_vector_unavailable_vector_handler:
    li      0, 14
    b       .Lfault_vector_common
open400i_vsx_unavailable_vector_handler:
    li      0, 15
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
    mflr    0
    std     0, 216(12)             /* LR, in the gpr[27] slot (for reports). */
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
    /* cr2-cr4 are nonvolatile for the C caller; the program may change them. */
    mfcr    0
    std     0, 176(1)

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
    andc    0, 0, 10
    /*
     * PR plus instruction/data relocation, and EE so the decrementer (armed
     * by user_program_run with the time limit) can stop a runaway program.
     * The kernel itself keeps EE clear: every interrupt clears it, and the
     * resume path restores the supervisor MSR. FP (0x2000, 2026-12-06)
     * lets programs use the floating-point unit; the kernel never does.
     * Jobs side by side (2026-12-14) save them when a time slice ends
     * (user_context_select in kernel/user.c).
     */
    ori     0, 0, 0xE030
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
    ld      0, 176(1)
    mtcrf   0xFF, 0
    addi    1, 1, 208
    blr
    .size open400i_user_enter, .-open400i_user_enter

/*
 * Kernel job contexts (2026-12-06), used by RUNJOB *ALL MAXACT(n) to
 * interleave script jobs. open400i_fiber_switch(r3 = where to keep this
 * context's stack pointer, r4 = stack pointer of the context to resume)
 * saves the ELFv2 nonvolatile state (r2, r14-r31, CR, LR) in a frame on the
 * current stack and returns into the other context. Floating-point and
 * vector registers are not saved: kernel C code does not use them.
 */
    .section ".text", "ax"
    .align  4
    .globl  open400i_fiber_switch
    .type   open400i_fiber_switch, @function
open400i_fiber_switch:
    stdu    1, -224(1)
    mflr    0
    std     0, 208(1)
    mfcr    0
    std     0, 200(1)
    std     2, 192(1)
    std     14, 48(1)
    std     15, 56(1)
    std     16, 64(1)
    std     17, 72(1)
    std     18, 80(1)
    std     19, 88(1)
    std     20, 96(1)
    std     21, 104(1)
    std     22, 112(1)
    std     23, 120(1)
    std     24, 128(1)
    std     25, 136(1)
    std     26, 144(1)
    std     27, 152(1)
    std     28, 160(1)
    std     29, 168(1)
    std     30, 176(1)
    std     31, 184(1)
    std     1, 0(3)
    mr      1, 4
    ld      14, 48(1)
    ld      15, 56(1)
    ld      16, 64(1)
    ld      17, 72(1)
    ld      18, 80(1)
    ld      19, 88(1)
    ld      20, 96(1)
    ld      21, 104(1)
    ld      22, 112(1)
    ld      23, 120(1)
    ld      24, 128(1)
    ld      25, 136(1)
    ld      26, 144(1)
    ld      27, 152(1)
    ld      28, 160(1)
    ld      29, 168(1)
    ld      30, 176(1)
    ld      31, 184(1)
    ld      2, 192(1)
    ld      0, 200(1)
    mtcrf   0xFF, 0
    ld      0, 208(1)
    mtlr    0
    addi    1, 1, 224
    blr
    .size open400i_fiber_switch, .-open400i_fiber_switch

/*
 * A new context's first switch returns here (its prepared frame holds this
 * address as LR and the kernel TOC as r2). Start a fresh call frame with a
 * null back chain and run the job; open400i_fiber_main never returns.
 */
    .align  4
    .globl  open400i_fiber_start
    .type   open400i_fiber_start, @function
open400i_fiber_start:
    li      0, 0
    stdu    0, -112(1)
    bl      open400i_fiber_main
    nop
1:  b       1b
    .size open400i_fiber_start, .-open400i_fiber_start

/*
 * External interrupt vector code (2026-12-11), copied by
 * install_external_vector() to 0x500 and 0x400500 with the address of
 * open400i_external_save patched into the lis/ori pair. External
 * interrupts are only let through (CPPR) while the kernel sleeps in
 * open400i_idle_wait, so this runs in the kernel, right after H_CEDE. It
 * accepts the interrupt (H_XIRR), counts it, signals its end (H_EOI) and
 * returns; the device itself is then polled as before. Every register an
 * hcall may change is saved first, in the save area (r13 is the base).
 * Save area: r0 0, r3-r11 24-88, CR 96, CTR 104, XER 112, SRR0 120,
 * SRR1 128, last XIRR 136, count 144, r13 152.
 */
    .globl  open400i_external_trampoline
    .globl  open400i_external_trampoline_end
open400i_external_trampoline:
    mtspr   273, 12
    lis     12, 0                  /* Patched: save area bits 31..16. */
    ori     12, 12, 0              /* Patched: save area bits 15..0. */
    std     13, 152(12)
    mr      13, 12
    std     0, 0(13)
    std     3, 24(13)
    std     4, 32(13)
    std     5, 40(13)
    std     6, 48(13)
    std     7, 56(13)
    std     8, 64(13)
    std     9, 72(13)
    std     10, 80(13)
    std     11, 88(13)
    mfcr    0
    std     0, 96(13)
    mfctr   0
    std     0, 104(13)
    mfxer   0
    std     0, 112(13)
    mfspr   0, 26
    std     0, 120(13)
    mfspr   0, 27
    std     0, 128(13)
    li      3, 0x74                /* H_XIRR: r4 = the interrupt */
    sc      1
    std     4, 136(13)
    ld      5, 144(13)
    addi    5, 5, 1
    std     5, 144(13)
    rldicl. 5, 4, 0, 40            /* source number, 0 if none */
    beq     1f
    ld      4, 136(13)
    li      3, 0x64                /* H_EOI */
    sc      1
1:
    ld      0, 128(13)
    mtspr   27, 0
    ld      0, 120(13)
    mtspr   26, 0
    ld      0, 112(13)
    mtxer   0
    ld      0, 104(13)
    mtctr   0
    ld      0, 96(13)
    mtcrf   0xFF, 0
    ld      0, 0(13)
    ld      3, 24(13)
    ld      4, 32(13)
    ld      5, 40(13)
    ld      6, 48(13)
    ld      7, 56(13)
    ld      8, 64(13)
    ld      9, 72(13)
    ld      10, 80(13)
    ld      11, 88(13)
    ld      13, 152(13)
    mfspr   12, 273
    rfid
open400i_external_trampoline_end:
