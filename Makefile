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
USER_SAMPLE = $(BUILD)/mi-hello.elf
OBJECT_WRITER = $(BUILD)/mi-object-writer.elf
OBJECT_READER = $(BUILD)/mi-object-reader.elf
USER_PROGRAMS ?= sample=$(USER_SAMPLE)
USER_PROGRAM_ARGS = $(foreach item,$(USER_PROGRAMS),--program $(item))
USER_PROGRAM_FILES = $(foreach item,$(USER_PROGRAMS),$(word 2,$(subst =, ,$(item))))
BOOT_CHOICES ?= 1,learnme,learnme,1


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
          $(BUILD)/kernel.o \
          $(BUILD)/mmu.o \
          $(BUILD)/vscsi.o \
          $(BUILD)/object_store.o \
          $(BUILD)/profile_store.o \
          $(BUILD)/user.o \
          $(BUILD)/syscall.o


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

# Host-side source portability examples. This is separate from the PPC64 guest
# build because the language runtimes run on the development host today.
.PHONY: check-languages

check-languages:
	bash tools/check-language-examples.sh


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

$(BUILD)/mmu.o: kernel/mmu.c include/open400i.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/vscsi.o: kernel/vscsi.c include/open400i.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/object_store.o: kernel/object_store.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/profile_store.o: kernel/profile_store.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/user.o: kernel/user.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/syscall.o: kernel/syscall.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@

# Build a separate freestanding ELFv2 application as the first MI ABI client.
USER_CFLAGS = -std=gnu11 -mcpu=power8 -m64 -mbig-endian -mabi=elfv2 \
              -ffreestanding -fno-builtin -fno-stack-protector -fno-pic \
              -fno-pie -mno-vsx -mno-altivec -Wall -Wextra -Werror -O2 \
              -Iinclude

$(BUILD)/mi-hello.o: apps/mi/hello.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/mi-entry.o: apps/mi/entry.S | $(BUILD)
	$(CC) -mcpu=power8 -m64 -mbig-endian -mabi=elfv2 -c $< -o $@

$(BUILD)/mi-object-writer.o: apps/mi/object_writer.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/mi-object-reader.o: apps/mi/object_reader.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(USER_SAMPLE): $(BUILD)/mi-entry.o $(BUILD)/mi-hello.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-hello.o

$(OBJECT_WRITER): $(BUILD)/mi-entry.o $(BUILD)/mi-object-writer.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-object-writer.o

$(OBJECT_READER): $(BUILD)/mi-entry.o $(BUILD)/mi-object-reader.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-object-reader.o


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
QEMU_TEST_DISK ?= $(BUILD)/qemu-test-disk.img
QEMU_RUN_DISK ?= $(BUILD)/open400-data.img
QEMU_STORAGE_ARGS = -drive file=$(1),if=scsi,format=raw

$(QEMU_RUN_DISK): $(USER_PROGRAM_FILES) | $(BUILD)
	python3 tools/seed_qemu_disk.py $@ $(USER_PROGRAM_ARGS)

run: $(TARGET) $(QEMU_RUN_DISK)
	$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(QEMU_RUN_DISK)) -kernel $(TARGET)

# SLOF takes a while to initialize the pSeries machine under TCG. Allow enough
# time for firmware, kernel checks, storage I/O, and the selected ELF program.
.PHONY: check-boot check-storage check-sequential-jobs check-object-storage check-command-shell check-job-log check-password-change check-job-queue

check-boot: $(TARGET) $(USER_PROGRAM_FILES)
	@python3 tools/seed_qemu_disk.py $(QEMU_TEST_DISK) $(USER_PROGRAM_ARGS)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-boot.log --timeout 80 --choices $(BOOT_CHOICES) -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(QEMU_TEST_DISK)) -kernel $(TARGET)
	@set -e; \
	grep -F "Open400i 0.1.0 booted on QEMU pseries" $(BUILD)/qemu-boot.log; \
	grep -F "FDT found" $(BUILD)/qemu-boot.log; \
	grep -F "RAM map found" $(BUILD)/qemu-boot.log; \
	grep -F "Page allocator OK" $(BUILD)/qemu-boot.log; \
	grep -F "Free list OK" $(BUILD)/qemu-boot.log; \
	grep -F "Kernel heap OK" $(BUILD)/qemu-boot.log; \
	grep -F "Timer interrupt OK" $(BUILD)/qemu-boot.log; \
	grep -F "sPAPR block I/O OK" $(BUILD)/qemu-boot.log; \
	grep -F "Program catalog loaded" $(BUILD)/qemu-boot.log; \
	grep -F "Object store mounted" $(BUILD)/qemu-boot.log; \
	grep -F "Open400i program menu" $(BUILD)/qemu-boot.log; \
	grep -F "Boot choice:" $(BUILD)/qemu-boot.log; \
	grep -F "Selected ELF loaded" $(BUILD)/qemu-boot.log; \
	grep -F "Problem-state syscall OK" $(BUILD)/qemu-boot.log; \
	if [ "$(BOOT_CHOICES):$(USER_PROGRAMS)" = "1,learnme,learnme,1:sample=$(USER_SAMPLE)" ]; then \
		grep -F "Invalid write pointer rejected OK" $(BUILD)/qemu-boot.log; \
		grep -F "Hello from an Open400i program" $(BUILD)/qemu-boot.log; \
	fi; \
	grep -F "User program exit OK" $(BUILD)/qemu-boot.log; \
	grep -F "Job complete:" $(BUILD)/qemu-boot.log; \
	python3 tools/seed_qemu_disk.py --verify $(QEMU_TEST_DISK) $(USER_PROGRAM_ARGS); \
	! grep -F "Program Exception" $(BUILD)/qemu-boot.log

# Launch two independent menu jobs in one QEMU boot, then choose Halt. The
# repeated ELF proves that SYS_EXIT returns to the kernel and mappings are
# removed before the next job receives a fresh user stack.
check-sequential-jobs: $(TARGET) $(USER_SAMPLE)
	@$(MAKE) --no-print-directory check-boot \
		USER_PROGRAMS='first=$(USER_SAMPLE) second=$(USER_SAMPLE)' \
		BOOT_CHOICES=1,learnme,learnme,1,2,0 \
		QEMU_TEST_DISK=$(BUILD)/qemu-jobs-test.img
	@grep -F "Job 1 exit status: 0x00000000" $(BUILD)/qemu-boot.log
	@grep -F "Job 2 exit status: 0x00000000" $(BUILD)/qemu-boot.log
	@grep -F "Boot halted by selection" $(BUILD)/qemu-boot.log

# Exercise the first CL-like command slice through the authenticated console.
check-command-shell: $(TARGET) $(USER_SAMPLE) $(OBJECT_WRITER)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-shell-test.img \
		--program sample=$(USER_SAMPLE) --program writer=$(OBJECT_WRITER)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-shell-test.log \
		--timeout 80 --choices 1,learnme,learnme,HELP,CRTOBJ\ DEMO/NOPE\ test,CRTLIB\ DEMO,CRTLIB\ demo,WRKLIB,CRTOBJ\ DEMO/HELLO\ learning\ object,DSPOBJ\ DEMO/HELLO,WRKOBJ,CALL\ writer,WRKOBJ,CALL\ sample,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-shell-test.img) -kernel $(TARGET)
	@grep -aF "CRTLIB name creates an owned library" $(BUILD)/qemu-shell-test.log
	@grep -aF "Library not found or access denied." $(BUILD)/qemu-shell-test.log
	@grep -aF "Library created." $(BUILD)/qemu-shell-test.log
	@grep -aF "Library already exists." $(BUILD)/qemu-shell-test.log
	@grep -aF "Owned libraries:" $(BUILD)/qemu-shell-test.log
	@grep -aF "Object created or replaced." $(BUILD)/qemu-shell-test.log
	@grep -aF "learning object" $(BUILD)/qemu-shell-test.log
	@grep -aF "DEMO/HELLO" $(BUILD)/qemu-shell-test.log
	@grep -aF "Readable objects:" $(BUILD)/qemu-shell-test.log
	@grep -aF "Persistent object committed" $(BUILD)/qemu-shell-test.log
	@grep -aF "DEMO/NOTE" $(BUILD)/qemu-shell-test.log
	@grep -aF "Calling program: sample" $(BUILD)/qemu-shell-test.log
	@grep -aF "Hello from an Open400i program" $(BUILD)/qemu-shell-test.log
	@grep -aF "Boot halted by selection" $(BUILD)/qemu-shell-test.log

# Submit one user program, reboot using the same disk, and inspect its saved log.
check-job-log: $(TARGET) $(OBJECT_WRITER)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-job-log-test.img \
		--program writer=$(OBJECT_WRITER)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-job-submit.log \
		--timeout 80 --choices 1,learnme,learnme,SBMJOB\ writer,RUNJOB,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-job-log-test.img) -kernel $(TARGET)
	@grep -aF "Persistent object committed" $(BUILD)/qemu-job-submit.log
	@grep -aF "Job log saved" $(BUILD)/qemu-job-submit.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-job-display.log \
		--timeout 80 --choices 1,learnme,DSPJOB,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-job-log-test.img) -kernel $(TARGET)
	@grep -aF "Last completed job: 1 Program: writer Exit status: 0x00000000" $(BUILD)/qemu-job-display.log
	@grep -aF "Persistent object committed" $(BUILD)/qemu-job-display.log

# Change a profile password and prove the replacement survives a reboot.
check-password-change: $(TARGET) $(OBJECT_WRITER)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-password-test.img \
		--program writer=$(OBJECT_WRITER)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-password-change.log \
		--timeout 80 --choices 1,learnme,learnme,CHGPWD,badpass,CHGPWD,learnme,newpass,newpass,SBMJOB\ writer,RUNJOB,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-password-test.img) -kernel $(TARGET)
	@grep -aF "Invalid current password." $(BUILD)/qemu-password-change.log
	@grep -aF "Password changed." $(BUILD)/qemu-password-change.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-password-reboot.log \
		--timeout 80 --choices 1,learnme,1,newpass,DSPJOB,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-password-test.img) -kernel $(TARGET)
	@grep -aF "Invalid password." $(BUILD)/qemu-password-reboot.log
	@grep -aF "Last completed job: 1 Program: writer Exit status: 0x00000000" $(BUILD)/qemu-password-reboot.log

# Prove that a pending submitted job survives reboot before RUNJOB executes it.
check-job-queue: $(TARGET) $(OBJECT_WRITER)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-job-queue-test.img \
		--program writer=$(OBJECT_WRITER)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-job-queue-submit.log \
		--timeout 80 --choices 1,learnme,learnme,SBMJOB\ 1,SBMJOB\ writer,SBMJOB\ 1,SBMJOB\ writer,SBMJOB\ writer,WRKJOBQ,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-job-queue-test.img) -kernel $(TARGET)
	@grep -aF "Job 4 submitted." $(BUILD)/qemu-job-queue-submit.log
	@grep -aF "Job queue is full." $(BUILD)/qemu-job-queue-submit.log
	@grep -aF "  1 writer" $(BUILD)/qemu-job-queue-submit.log
	@grep -aF "  4 writer" $(BUILD)/qemu-job-queue-submit.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-job-queue-run.log \
		--timeout 80 --choices 1,learnme,WRKJOBQ,RUNJOB,DSPJOB,WRKJOBQ,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-job-queue-test.img) -kernel $(TARGET)
	@grep -aF "Running queued job 1" $(BUILD)/qemu-job-queue-run.log
	@grep -aF "Last completed job: 1 Program: writer Exit status: 0x00000000" $(BUILD)/qemu-job-queue-run.log
	@grep -aF "  2 writer" $(BUILD)/qemu-job-queue-run.log
	@grep -aF "  4 writer" $(BUILD)/qemu-job-queue-run.log
	@grep -aF "Persistent object committed" $(BUILD)/qemu-job-queue-run.log

# Keep the storage result available as a focused check as well as part of the
# required boot smoke test.
check-storage: check-boot
	@grep -F "sPAPR block I/O OK" $(BUILD)/qemu-boot.log

# Write an object on one guest boot, then find and read it after a full reboot
# using the same raw disk. This checks persistence and log recovery/mount.
check-object-storage: $(TARGET) $(OBJECT_WRITER) $(OBJECT_READER)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-object-disk.img \
		--program writer=$(OBJECT_WRITER) --program reader=$(OBJECT_READER)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-object-write.log \
		--timeout 80 --choices 1,learnme,learnme,1,0 -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-object-disk.img) -kernel $(TARGET)
	@grep -F "Object store mounted" $(BUILD)/qemu-object-write.log
	@grep -F "Profiles created" $(BUILD)/qemu-object-write.log
	@grep -F "Persistent object committed" $(BUILD)/qemu-object-write.log
	@grep -F "Job 1 exit status: 0x00000000" $(BUILD)/qemu-object-write.log
	@python3 tools/inject_torn_object_tail.py $(BUILD)/qemu-object-disk.img
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-object-read.log \
		--timeout 80 --choices 2,guestpw,guestpw,2,0 -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-object-disk.img) -kernel $(TARGET)
	@grep -F "Object store mounted" $(BUILD)/qemu-object-read.log
	@grep -F "Profiles loaded" $(BUILD)/qemu-object-read.log
	@grep -F "Incomplete object tail ignored" $(BUILD)/qemu-object-read.log
	@grep -F "DEMO/NOTE" $(BUILD)/qemu-object-read.log
	@grep -F "persisted across guest reboot" $(BUILD)/qemu-object-read.log
	@grep -F "Persistent object survived reboot" $(BUILD)/qemu-object-read.log
	@grep -F "Job 1 exit status: 0x00000000" $(BUILD)/qemu-object-read.log
	@grep -F "Boot halted by selection" $(BUILD)/qemu-object-read.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-object-auth.log \
		--timeout 80 --choices 2,wrongpw,2,guestpw,2,0 -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-object-disk.img) -kernel $(TARGET)
	@grep -F "Profiles loaded" $(BUILD)/qemu-object-auth.log
	@grep -F "Invalid password." $(BUILD)/qemu-object-auth.log
	@grep -F "Profile selected: GUEST" $(BUILD)/qemu-object-auth.log
	@grep -F "Persistent object survived reboot" $(BUILD)/qemu-object-auth.log

HOST_CC ?= gcc
$(BUILD)/object-store-compaction-test: tests/object_store_compaction.c kernel/object_store.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
		-o $@ tests/object_store_compaction.c kernel/object_store.c

.PHONY: check-object-store-model
check-object-store-model: $(BUILD)/object-store-compaction-test
	$(BUILD)/object-store-compaction-test

$(BUILD)/profile-store-model-test: tests/profile_store_model.c kernel/profile_store.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
		-o $@ tests/profile_store_model.c kernel/profile_store.c

.PHONY: check-profile-store-model
check-profile-store-model: $(BUILD)/profile-store-model-test
	$(BUILD)/profile-store-model-test

.PHONY: check-user-abi
check-user-abi: $(USER_SAMPLE)
	@$(READELF) -h $(USER_SAMPLE) | grep -E "Class:[[:space:]]+ELF64"
	@$(READELF) -h $(USER_SAMPLE) | grep -E "Data:[[:space:]]+2's complement, big endian"
	@$(READELF) -h $(USER_SAMPLE) | grep -E "Machine:[[:space:]]+PowerPC64"
	@$(READELF) -h $(USER_SAMPLE) | grep -E "Entry point address:[[:space:]]+0x0*10000000"
	@echo "Open400i MI example ELF format verified."



# ============================================================================
# CLEAN
# ============================================================================

.PHONY: clean

clean:
	rm -rf $(BUILD)
