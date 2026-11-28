# ============================================================================
# Open400i Build System
# ============================================================================
#
# Target:
#       PPC64 Big Endian
#
# CPU:
#       POWER8
#
# Compiler:
#       powerpc64-linux-gnu-gcc
#
# Build:
#       GNU Make
#
# ============================================================================


# Cross-compiler prefix.
#
# This allows us to use the PowerPC cross-compilation toolchain
# instead of the host's native x86-64 compiler.

CROSS_COMPILE ?= powerpc64-linux-gnu-


# Toolchain programs.

CC      = $(CROSS_COMPILE)gcc
LD      = $(CROSS_COMPILE)ld
OBJCOPY = $(CROSS_COMPILE)objcopy
READELF = $(CROSS_COMPILE)readelf


# Build output directory.

BUILD = build


# Final kernel executable.

TARGET = $(BUILD)/open400i.elf


# ============================================================================
# COMPILER OPTIONS
# ============================================================================

CFLAGS = -std=gnu11 \
         -mcpu=power8 \
         -m64 \
         -mbig-endian \
         -mabi=elfv2 \
         -ffreestanding \
         -fno-builtin \
         -fno-stack-protector \
         -fno-pic \
         -fno-pie \
         -mno-vsx \
         -mno-altivec \
         -Wall \
         -Wextra \
         -Werror \
         -O2 \
         -g \
         -Iinclude


# ============================================================================
# ASSEMBLER OPTIONS
# ============================================================================

ASFLAGS = -mcpu=power8 \
          -m64 \
          -mbig-endian \
          -mabi=elfv2


# ============================================================================
# LINKER OPTIONS
# ============================================================================

LDFLAGS = -m elf64ppc \
          -T linker.ld \
          -nostdlib \
          --build-id=none


# Object files required by the kernel.

OBJECTS = $(BUILD)/entry.o \
          $(BUILD)/kernel.o


# ============================================================================
# DEFAULT TARGET
# ============================================================================

.PHONY: all

all: $(TARGET)


# ============================================================================
# BUILD DIRECTORY
# ============================================================================

$(BUILD):
	mkdir -p $(BUILD)


# ============================================================================
# ASSEMBLY COMPILATION
# ============================================================================

$(BUILD)/entry.o: boot/entry.S | $(BUILD)

	$(CC) $(ASFLAGS) -c $< -o $@


# ============================================================================
# C COMPILATION
# ============================================================================

$(BUILD)/kernel.o: kernel/kernel.c include/open400i.h | $(BUILD)

	$(CC) $(CFLAGS) -c $< -o $@


# ============================================================================
# LINKING
# ============================================================================

$(TARGET): $(OBJECTS) linker.ld

	$(LD) $(LDFLAGS) -o $@ $(OBJECTS)


# ============================================================================
# ELF INSPECTION
# ============================================================================

.PHONY: inspect

inspect: $(TARGET)

	$(READELF) -h $(TARGET)

	$(READELF) -S $(TARGET)


# ============================================================================
# CLEAN
# ============================================================================

.PHONY: clean

clean:

	rm -rf $(BUILD)