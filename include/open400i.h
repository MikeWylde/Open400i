#ifndef OPEN400I_H
#define OPEN400I_H

#include <stdint.h>

#define OPEN400I_NAME       "Open400i"
#define OPEN400I_VERSION    "0.1.0"

#define OPEN400I_ARCH       "PPC64"
#define OPEN400I_ENDIAN     "Big Endian"

#define OPEN400I_PLATFORM   "QEMU pseries"
#define OPEN400I_CPU        "POWER8"

#ifndef OPEN400I_RAM_MIB
#define OPEN400I_RAM_MIB    512
#endif

/* Device-tree node unit address; this is not a memory-mapped UART register. */
#define OPEN400I_VTY_REG    0x71000000ULL

void kernel_main(uint64_t arg0, uint64_t arg1);

#endif
