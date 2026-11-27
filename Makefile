# Open400 build configuration

PROJECT := Open400

CROSS_COMPILE := powerpc64-linux-gnu-

CC      := $(CROSS_COMPILE)gcc
AS      := $(CROSS_COMPILE)as
LD      := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy
OBJDUMP := $(CROSS_COMPILE)objdump

QEMU := qemu-system-ppc64

ARCH_FLAGS := -m64 -mbig-endian

CFLAGS := $(ARCH_FLAGS) \
          -ffreestanding \
          -fno-builtin \
          -fno-stack-protector \
          -fno-pic \
          -fno-pie \
          -Wall \
          -Wextra \
          -O2

LDFLAGS := -nostdlib

.PHONY: all clean check-toolchain show-toolchain

all:
	@echo "Open400 build system initialized."
	@echo "Target architecture: PPC64"

check-toolchain:
	@$(CC) --version
	@echo "Checking target architecture..."
	@$(CC) $(ARCH_FLAGS) -dM -E - < /dev/null | grep __powerpc64__
	@echo "Checking byte order..."
	@$(CC) $(ARCH_FLAGS) -dM -E - < /dev/null | grep __BYTE_ORDER__

show-toolchain:
	@echo "Compiler: $$($(CC) -dumpmachine)"
	@echo "QEMU: $$($(QEMU) --version | head -n 1)"

clean:
	rm -rf build/
