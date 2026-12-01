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

# Keep the guest RAM size and the early allocator's RAM limit in sync.
QEMU_RAM_MIB ?= 512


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
         -DOPEN400I_RAM_MIB=$(QEMU_RAM_MIB) \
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

# Fail early with a clear diagnostic if the PPC64 cross-toolchain is missing.
.PHONY: check-toolchain

check-toolchain:
	@command -v $(CC) >/dev/null || { echo "Missing compiler: $(CC)"; exit 1; }
	@command -v $(LD) >/dev/null || { echo "Missing linker: $(LD)"; exit 1; }
	@command -v $(OBJCOPY) >/dev/null || { echo "Missing objcopy: $(OBJCOPY)"; exit 1; }
	@command -v $(READELF) >/dev/null || { echo "Missing readelf: $(READELF)"; exit 1; }
	@echo "PowerPC cross-toolchain is available."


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


# Run the guest with QEMU's pSeries firmware and expose its virtual serial
# terminal on the current terminal. Stop QEMU with Ctrl-A, then X.
.PHONY: run

QEMU ?= qemu-system-ppc64
# SLOF loads the big-endian vmlinux ELF passed with -kernel, then provides the
# pSeries hypervisor-call interface used by the kernel's virtual console.
QEMU_ARGS ?= -M pseries -cpu power8 -m $(QEMU_RAM_MIB)M -nographic

run: $(TARGET)
	$(QEMU) $(QEMU_ARGS) -kernel $(TARGET)

# SLOF takes a while to initialize the pSeries machine under TCG. Allow enough
# time for firmware, the kernel banner, and the early allocator proof.
# A timeout exit is expected because the current kernel has no shutdown path.
.PHONY: check-boot

check-boot: $(TARGET)
	@timeout 60s $(QEMU) $(QEMU_ARGS) -kernel $(TARGET) >$(BUILD)/qemu-boot.log 2>&1; status=$$?; \
	if [ $$status -ne 124 ]; then cat $(BUILD)/qemu-boot.log; exit $$status; fi; \
	grep -F "Open400i 0.1.0 booted on QEMU pseries" $(BUILD)/qemu-boot.log; \
	grep -F "FDT found" $(BUILD)/qemu-boot.log; \
	grep -F "RAM map invalid" $(BUILD)/qemu-boot.log; \
	grep -F "Page allocator OK" $(BUILD)/qemu-boot.log



# ============================================================================
# CLEAN
# ============================================================================

.PHONY: clean

clean:
	rm -rf $(BUILD)
