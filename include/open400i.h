/*
 * ============================================================================
 * Open400i Operating System
 * ============================================================================
 *
 * File:        open400i.h
 * Description: Global definitions for the Open400i kernel.
 *
 * Architecture:
 *      PPC64 (PowerPC 64-bit)
 *      Big Endian
 *
 * Target:
 *      QEMU pseries / POWER8
 *
 * ============================================================================
 */

#ifndef OPEN400I_H
#define OPEN400I_H


/*
 * We use fixed-width integer types.
 *
 * These types guarantee predictable integer sizes regardless
 * of the compiler or processor architecture.
 *
 * uint64_t = unsigned 64-bit integer
 */
#include <stdint.h>


/*
 * Open400i version information.
 *
 * These constants will eventually be used by the kernel,
 * system utilities and diagnostic tools.
 */

#define OPEN400I_NAME       "Open400i"
#define OPEN400I_VERSION    "0.1.0"

#define OPEN400I_ARCH       "PPC64"
#define OPEN400I_ENDIAN     "Big Endian"

#define OPEN400I_PLATFORM   "QEMU pseries"
#define OPEN400I_CPU        "POWER8"


/*
 * Kernel entry point.
 *
 * The boot code will eventually call this function after:
 *
 * 1. Receiving control from Open Firmware.
 * 2. Establishing a valid execution environment.
 * 3. Initializing the kernel stack.
 * 4. Clearing the BSS memory region.
 *
 * The two arguments are reserved for boot information.
 *
 * Their actual meaning will be defined by our boot protocol.
 */

void kernel_main(uint64_t arg0, uint64_t arg1);


#endif /* OPEN400I_H */