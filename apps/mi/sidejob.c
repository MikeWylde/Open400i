/*
 * Test program for jobs side by side (`make check-side-by-side`,
 * 2026-12-14). CALL sidejob PARM(x) fills 2 MiB of its memory with x,
 * puts values made from x in r14-r31 and all 32 floating-point registers,
 * and busy-waits for about 1.5 s of timebase, counting the pauses (gaps of
 * more than 5 ms, when other jobs ran). Then it checks that its memory and
 * registers are still its own. Two of these in jobs side by side use the
 * same addresses, so they only pass if each job has its own address space
 * and its registers are saved when its time slice ends. Exit status: 1 a
 * register changed, 2 a floating-point register changed, 4 memory changed.
 */
#include "open400i_abi.h"

#define WAIT_TICKS (3ULL * 512000000ULL / 2ULL)
#define GAP_TICKS (512000000ULL / 200ULL)
#define FILL_BYTES (2U * 1024U * 1024U)

static unsigned char fill[FILL_BYTES];
static struct {
    double fp_in[32], fp_out[32];   /* 0, 256 */
    unsigned long wait, gap, pauses, base; /* 512, 520, 528, 536 */
} t;

static void write_text(const char *text)
{
    uint64_t length = 0;
    while (text[length] != '\0') ++length;
    (void)open400i_write(text, length);
}

static void write_number(unsigned long value)
{
    char digits[20];
    unsigned n = 0;
    do {
        digits[sizeof(digits) - 1U - n++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0 && n < sizeof(digits));
    (void)open400i_write(digits + sizeof(digits) - n, n);
}

int main(void)
{
    char tag[OPEN400I_PARAMETER_MAX_BYTES];
    long got = open400i_parameter(0, tag, sizeof(tag));
    char letter = got > 0 ? tag[0] : '?';
    write_text("Side job ");
    (void)open400i_write(&letter, 1);
    write_text(" started\n");
    for (unsigned i = 0; i < FILL_BYTES; ++i) fill[i] = (unsigned char)letter;
    for (unsigned i = 0; i < 32U; ++i) t.fp_in[i] = (double)letter * 1000.0 + (double)i + 0.25;
    t.wait = WAIT_TICKS;
    t.gap = GAP_TICKS;
    t.base = (unsigned long)(unsigned char)letter << 8;
    unsigned long bad;
    __asm__ volatile(
        "ld      9, 536(%1)\n\t"
        "ld      4, 520(%1)\n\t"
        "addi    14, 9, 14\n\t"
        "addi    15, 9, 15\n\t"
        "addi    16, 9, 16\n\t"
        "addi    17, 9, 17\n\t"
        "addi    18, 9, 18\n\t"
        "addi    19, 9, 19\n\t"
        "addi    20, 9, 20\n\t"
        "addi    21, 9, 21\n\t"
        "addi    22, 9, 22\n\t"
        "addi    23, 9, 23\n\t"
        "addi    24, 9, 24\n\t"
        "addi    25, 9, 25\n\t"
        "addi    26, 9, 26\n\t"
        "addi    27, 9, 27\n\t"
        "addi    28, 9, 28\n\t"
        "addi    29, 9, 29\n\t"
        "addi    30, 9, 30\n\t"
        "addi    31, 9, 31\n\t"
        "lfd     0, 0(%1)\n\t"
        "lfd     1, 8(%1)\n\t"
        "lfd     2, 16(%1)\n\t"
        "lfd     3, 24(%1)\n\t"
        "lfd     4, 32(%1)\n\t"
        "lfd     5, 40(%1)\n\t"
        "lfd     6, 48(%1)\n\t"
        "lfd     7, 56(%1)\n\t"
        "lfd     8, 64(%1)\n\t"
        "lfd     9, 72(%1)\n\t"
        "lfd     10, 80(%1)\n\t"
        "lfd     11, 88(%1)\n\t"
        "lfd     12, 96(%1)\n\t"
        "lfd     13, 104(%1)\n\t"
        "lfd     14, 112(%1)\n\t"
        "lfd     15, 120(%1)\n\t"
        "lfd     16, 128(%1)\n\t"
        "lfd     17, 136(%1)\n\t"
        "lfd     18, 144(%1)\n\t"
        "lfd     19, 152(%1)\n\t"
        "lfd     20, 160(%1)\n\t"
        "lfd     21, 168(%1)\n\t"
        "lfd     22, 176(%1)\n\t"
        "lfd     23, 184(%1)\n\t"
        "lfd     24, 192(%1)\n\t"
        "lfd     25, 200(%1)\n\t"
        "lfd     26, 208(%1)\n\t"
        "lfd     27, 216(%1)\n\t"
        "lfd     28, 224(%1)\n\t"
        "lfd     29, 232(%1)\n\t"
        "lfd     30, 240(%1)\n\t"
        "lfd     31, 248(%1)\n\t"
        "li      8, 0\n\t"
        "mftb    10\n\t"
        "ld      7, 512(%1)\n\t"
        "add     7, 10, 7\n\t"
        "1:\n\t"
        "mr      6, 10\n\t"
        "mftb    10\n\t"
        "subf    5, 6, 10\n\t"
        "cmpld   6, 5, 4\n\t"
        "blt     6, 2f\n\t"
        "addi    8, 8, 1\n\t"
        "2:\n\t"
        "cmpld   6, 10, 7\n\t"
        "blt     6, 1b\n\t"
        "std     8, 528(%1)\n\t"
        "li      %0, 0\n\t"
        "addi    10, 9, 14\n\t"
        "cmpd    0, 14, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 15\n\t"
        "cmpd    0, 15, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 16\n\t"
        "cmpd    0, 16, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 17\n\t"
        "cmpd    0, 17, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 18\n\t"
        "cmpd    0, 18, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 19\n\t"
        "cmpd    0, 19, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 20\n\t"
        "cmpd    0, 20, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 21\n\t"
        "cmpd    0, 21, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 22\n\t"
        "cmpd    0, 22, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 23\n\t"
        "cmpd    0, 23, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 24\n\t"
        "cmpd    0, 24, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 25\n\t"
        "cmpd    0, 25, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 26\n\t"
        "cmpd    0, 26, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 27\n\t"
        "cmpd    0, 27, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 28\n\t"
        "cmpd    0, 28, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 29\n\t"
        "cmpd    0, 29, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 30\n\t"
        "cmpd    0, 30, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "addi    10, 9, 31\n\t"
        "cmpd    0, 31, 10\n\t"
        "beq     0, 3f\n\t"
        "ori     %0, %0, 1\n\t"
        "3:\n\t"
        "stfd    0, 256(%1)\n\t"
        "stfd    1, 264(%1)\n\t"
        "stfd    2, 272(%1)\n\t"
        "stfd    3, 280(%1)\n\t"
        "stfd    4, 288(%1)\n\t"
        "stfd    5, 296(%1)\n\t"
        "stfd    6, 304(%1)\n\t"
        "stfd    7, 312(%1)\n\t"
        "stfd    8, 320(%1)\n\t"
        "stfd    9, 328(%1)\n\t"
        "stfd    10, 336(%1)\n\t"
        "stfd    11, 344(%1)\n\t"
        "stfd    12, 352(%1)\n\t"
        "stfd    13, 360(%1)\n\t"
        "stfd    14, 368(%1)\n\t"
        "stfd    15, 376(%1)\n\t"
        "stfd    16, 384(%1)\n\t"
        "stfd    17, 392(%1)\n\t"
        "stfd    18, 400(%1)\n\t"
        "stfd    19, 408(%1)\n\t"
        "stfd    20, 416(%1)\n\t"
        "stfd    21, 424(%1)\n\t"
        "stfd    22, 432(%1)\n\t"
        "stfd    23, 440(%1)\n\t"
        "stfd    24, 448(%1)\n\t"
        "stfd    25, 456(%1)\n\t"
        "stfd    26, 464(%1)\n\t"
        "stfd    27, 472(%1)\n\t"
        "stfd    28, 480(%1)\n\t"
        "stfd    29, 488(%1)\n\t"
        "stfd    30, 496(%1)\n\t"
        "stfd    31, 504(%1)\n\t"
        "nop"
        : "=&b"(bad)
        : "b"(&t)
        : "r0", "r4", "r5", "r6", "r7", "r8", "r9", "r10",
          "r14", "r15", "r16", "r17", "r18", "r19", "r20", "r21", "r22", "r23",
          "r24", "r25", "r26", "r27", "r28", "r29", "r30", "r31",
          "fr0", "fr1", "fr2", "fr3", "fr4", "fr5", "fr6", "fr7", "fr8", "fr9", "fr10",
          "fr11", "fr12", "fr13", "fr14", "fr15", "fr16", "fr17", "fr18", "fr19", "fr20",
          "fr21", "fr22", "fr23", "fr24", "fr25", "fr26", "fr27", "fr28", "fr29", "fr30",
          "fr31", "cr0", "cr6", "memory");
    int status = bad != 0 ? 1 : 0;
    for (unsigned i = 0; i < 32U; ++i)
        if (t.fp_out[i] != t.fp_in[i]) status |= 2;
    for (unsigned i = 0; i < FILL_BYTES; ++i)
        if (fill[i] != (unsigned char)letter) {
            status |= 4;
            break;
        }
    write_text("Side job ");
    (void)open400i_write(&letter, 1);
    write_text(status & 4 ? ": memory changed" : ": memory kept");
    write_text(status & 3 ? ", registers changed" : ", registers kept");
    write_text(", paused ");
    write_number(t.pauses);
    write_text(t.pauses == 1 ? " time\n" : " times\n");
    return status;
}
