/*
 * Deliberately faults in the way its first parameter names, so a check can
 * show that the kernel ends only this job and carries on:
 *   null    store to address 0 (kernel segment)
 *   kread   load from the kernel's memory at 0x10000
 *   text    store into this program's own (read-only) code
 *   illegal execute an all-zero instruction word
 *   priv    execute mfmsr, a privileged instruction
 *   jump    branch to address 0
 *   stack   recurse until the 1 MiB user stack runs out
 *   align   load a doubleword with lwarx-style reservation at an odd address
 *   trap    an unconditional trap instruction (tw 31,0,0)
 *   fp      a floating-point add (no fault since 2026-12-06: programs may
 *           use floating point now)
 *   vector  a vector add (vector facility off)
 *   vsx     a VSX move (VSX off)
 *   far     load from 0x30000000, a segment the program does not have
 *   farjump branch to 0x7000000000000000
 * Prints "fault: <mode>" first; reaching the end prints "fault did not
 * happen" and exits 7.
 */
#include "open400i_abi.h"

static void write_text(const char *text)
{
    uint64_t length = 0;
    while (text[length] != '\0') ++length;
    (void)open400i_write(text, length);
}

static int same(const char *a, long length, const char *b)
{
    long i = 0;
    for (; i < length && b[i] != '\0'; ++i)
        if (a[i] != b[i]) return 0;
    return i == length && b[i] == '\0';
}

/* Stops only at an absurd depth, so in practice it runs off the stack. */
static unsigned long recurse(volatile unsigned long depth)
{
    volatile char pad[256];
    pad[0] = (char)depth;
    if (depth > 1000000UL) return 0;
    return recurse(depth + 1U) + (unsigned long)pad[0];
}

int main(void)
{
    static char mode[OPEN400I_PARAMETER_MAX_BYTES];
    long length = open400i_parameter(0, mode, sizeof(mode));
    if (length < 0) {
        write_text("usage: CALL fault PARM(null|kread|text|illegal|priv|jump|stack|align|trap|fp|vector|vsx|far|farjump)\n");
        return 2;
    }
    write_text("fault: ");
    (void)open400i_write(mode, (uint64_t)length);
    write_text("\n");
    if (same(mode, length, "null")) {
        *(volatile unsigned long *)0 = 1U;
    } else if (same(mode, length, "kread")) {
        volatile unsigned long value = *(volatile unsigned long *)0x10000UL;
        (void)value;
    } else if (same(mode, length, "text")) {
        *(volatile unsigned int *)(uintptr_t)&write_text = 0U;
    } else if (same(mode, length, "illegal")) {
        __asm__ volatile(".long 0");
    } else if (same(mode, length, "priv")) {
        unsigned long msr;
        __asm__ volatile("mfmsr %0" : "=r"(msr));
        (void)msr;
    } else if (same(mode, length, "jump")) {
        void (*volatile target)(void) = 0;
        target();
    } else if (same(mode, length, "stack")) {
        (void)recurse(0U);
    } else if (same(mode, length, "trap")) {
        __asm__ volatile("tw 31,0,0");
    } else if (same(mode, length, "fp")) {
        __asm__ volatile(".long 0xFC00002A" ::: "memory"); /* fadd f0,f0,f0 */
    } else if (same(mode, length, "vector")) {
        __asm__ volatile(".long 0x10000000" ::: "memory"); /* vaddubm v0,v0,v0 */
    } else if (same(mode, length, "vsx")) {
        __asm__ volatile(".long 0xF0000490" ::: "memory"); /* xxlor vs0,vs0,vs0 */
    } else if (same(mode, length, "far")) {
        volatile unsigned long value = *(volatile unsigned long *)0x30000000UL;
        (void)value;
    } else if (same(mode, length, "farjump")) {
        void (*volatile target)(void) = (void (*)(void))0x7000000000000000UL;
        target();
    } else if (same(mode, length, "align")) {
        static char bytes[16];
        unsigned long value;
        __asm__ volatile("ldarx %0,0,%1" : "=r"(value) : "r"(bytes + 1) : "memory");
        (void)value;
    }
    write_text("fault did not happen\n");
    return 7;
}
