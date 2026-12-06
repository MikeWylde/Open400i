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
SYSTEM_PROBE = $(BUILD)/mi-system-probe.elf
RECORD_READER = $(BUILD)/mi-record-reader.elf
RECORD_IO = $(BUILD)/mi-record-io.elf
RECORD_FIELDS = $(BUILD)/mi-record-fields.elf
SHOW_PARMS = $(BUILD)/mi-show-parms.elf
DTAQ_KEYED = $(BUILD)/mi-dtaq-keyed.elf
FAULT_PROGRAM = $(BUILD)/mi-fault.elf
DTAQ_WORKER = $(BUILD)/mi-dtaq-worker.elf
SHARED_PAGE_PROGRAM = $(BUILD)/mi-shared-page.elf
SPIN_PROGRAM = $(BUILD)/mi-spin.elf
LONGRUN_PROGRAM = $(BUILD)/mi-longrun.elf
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
          $(BUILD)/data_queue.o \
          $(BUILD)/record_file.o \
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

$(BUILD)/kernel.o: kernel/kernel.c include/open400i.h include/open400i_abi.h | $(BUILD)

	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/mmu.o: kernel/mmu.c include/open400i.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/vscsi.o: kernel/vscsi.c include/open400i.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/object_store.o: kernel/object_store.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/profile_store.o: kernel/profile_store.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/record_file.o: kernel/record_file.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/data_queue.o: kernel/data_queue.c include/open400i.h include/open400i_abi.h | $(BUILD)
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

$(BUILD)/mi-system-probe.o: apps/mi/system_probe.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/mi-record-reader.o: apps/mi/record_reader.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(RECORD_READER): $(BUILD)/mi-entry.o $(BUILD)/mi-record-reader.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-record-reader.o

$(BUILD)/mi-dtaq-worker.o: apps/mi/dtaq_worker.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(DTAQ_WORKER): $(BUILD)/mi-entry.o $(BUILD)/mi-dtaq-worker.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-dtaq-worker.o

$(SHARED_PAGE_PROGRAM): $(BUILD)/mi-entry.o $(BUILD)/mi-dtaq-worker.o tests/mi_shared_page.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,tests/mi_shared_page.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-dtaq-worker.o

$(BUILD)/mi-record-io.o: apps/mi/record_io.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(RECORD_IO): $(BUILD)/mi-entry.o $(BUILD)/mi-record-io.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-record-io.o

$(BUILD)/mi-record-fields.o: apps/mi/record_fields.c include/open400i_abi.h include/open400i_record.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(RECORD_FIELDS): $(BUILD)/mi-entry.o $(BUILD)/mi-record-fields.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-record-fields.o

$(BUILD)/mi-fault.o: apps/mi/fault.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(FAULT_PROGRAM): $(BUILD)/mi-entry.o $(BUILD)/mi-fault.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-fault.o

$(BUILD)/mi-dtaq-keyed.o: apps/mi/dtaq_keyed.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(DTAQ_KEYED): $(BUILD)/mi-entry.o $(BUILD)/mi-dtaq-keyed.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-dtaq-keyed.o

$(BUILD)/mi-show-parms.o: apps/mi/show_parms.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(SHOW_PARMS): $(BUILD)/mi-entry.o $(BUILD)/mi-show-parms.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-show-parms.o

$(BUILD)/mi-spin.o: apps/mi/spin.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/mi-longrun.o: apps/mi/longrun.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(LONGRUN_PROGRAM): $(BUILD)/mi-entry.o $(BUILD)/mi-longrun.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-longrun.o

$(SPIN_PROGRAM): $(BUILD)/mi-entry.o $(BUILD)/mi-spin.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-spin.o

$(SYSTEM_PROBE): $(BUILD)/mi-entry.o $(BUILD)/mi-system-probe.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-system-probe.o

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

# A kernel with test-only console commands (TESTKEXC) for check-exceptions.
TEST_HOOKS_TARGET = $(BUILD)/open400i-testhooks.elf
TEST_HOOKS_OBJECTS = $(filter-out $(BUILD)/kernel.o,$(OBJECTS)) $(BUILD)/kernel-testhooks.o

$(BUILD)/kernel-testhooks.o: kernel/kernel.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -DOPEN400I_TEST_HOOKS -c $< -o $@

$(TEST_HOOKS_TARGET): $(TEST_HOOKS_OBJECTS) linker.ld
	$(LD) $(LDFLAGS) -o $@ $(TEST_HOOKS_OBJECTS)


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
COMMA := ,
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
.PHONY: check-boot check-storage check-sequential-jobs check-object-storage check-command-shell check-job-log check-password-change check-job-queue check-profile-admin check-object-lifecycle check-system-namespace check-job-control check-command-script check-script-call check-format-migration check-message-queue check-password-rules check-script-vars check-script-control check-script-blocks check-script-numbers check-time-limit check-clock \
	check-jobidx-upgrade check-audit-log check-admin-recovery check-object-authority \
	check-record-file check-backup-restore

check-boot: $(TARGET) $(USER_PROGRAM_FILES)
	@python3 tools/seed_qemu_disk.py $(QEMU_TEST_DISK) $(USER_PROGRAM_ARGS)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-boot.log --timeout 80 --choices "$(BOOT_CHOICES)" -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(QEMU_TEST_DISK)) -kernel $(TARGET)
	@set -e; \
	grep -F "Open400i 0.1.0 booted on QEMU pseries" $(BUILD)/qemu-boot.log; \
	grep -F "FDT found" $(BUILD)/qemu-boot.log; \
	grep -F "RAM map found" $(BUILD)/qemu-boot.log; \
	grep -E "^Timebase: [0-9]+ Hz.?$$" $(BUILD)/qemu-boot.log; \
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

# Launch five direct program jobs, then inspect history after its four-slot
# ring wraps. Repeated ELFs also verify fresh user mappings for each job.
check-sequential-jobs: $(TARGET) $(USER_SAMPLE)
	@$(MAKE) --no-print-directory check-boot \
		USER_PROGRAMS='first=$(USER_SAMPLE) second=$(USER_SAMPLE)' \
		BOOT_CHOICES='1,learnme,learnme,1,2,1,2,1,WRKJOBH,DSPJOB 1,DSPJOB 2,DSPJOB 5,DSPJOB 9,0' \
		QEMU_TEST_DISK=$(BUILD)/qemu-jobs-test.img
	@grep -F "Job 1 exit status: 0x00000000" $(BUILD)/qemu-boot.log
	@grep -F "Job 2 exit status: 0x00000000" $(BUILD)/qemu-boot.log
	@grep -F "Job 5 exit status: 0x00000000" $(BUILD)/qemu-boot.log
	@grep -aF "Retained jobs:" $(BUILD)/qemu-boot.log
	@grep -aF "2 second status=0x00000000" $(BUILD)/qemu-boot.log
	@grep -aF "3 first status=0x00000000" $(BUILD)/qemu-boot.log
	@grep -aF "4 second status=0x00000000" $(BUILD)/qemu-boot.log
	@grep -aF "5 first status=0x00000000" $(BUILD)/qemu-boot.log
	@grep -aF "Earlier jobs (status only, newest first):" $(BUILD)/qemu-boot.log
	@grep -aF "  1 first status=0x00000000" $(BUILD)/qemu-boot.log
	@grep -aF "Job 2 Program: second Exit status: 0x00000000" $(BUILD)/qemu-boot.log
	@grep -aF "Job 5 Program: first Exit status: 0x00000000" $(BUILD)/qemu-boot.log
	@grep -aF "Job 1 Program: first Exit status: 0x00000000" $(BUILD)/qemu-boot.log
	@grep -aF "Its log is no longer retained (only the last 4 are kept)." $(BUILD)/qemu-boot.log
	@grep -aF "Saved job log not found." $(BUILD)/qemu-boot.log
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

# Profile administration across four boots of one disk: SECADM bootstrap,
# CRTUSRPRF/CHGUSRPRF/DLTUSRPRF, expired initial passwords, the self-protection
# rules, sign-on lockout after three bad passwords, administrator recovery, and
# that a deleted profile's user ID is not reused.
check-profile-admin: $(TARGET) $(OBJECT_WRITER)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-profile-admin-test.img \
		--program writer=$(OBJECT_WRITER)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-profile-admin-1.log \
		--timeout 120 --choices 3,adminpw1,adminpw1,WRKUSRPRF,CRTUSRPRF\ CLERK\ GROUP\ 20,clerkt01,clerkt01,CRTUSRPRF\ clerk,CRTUSRPRF\ 9BAD,DLTUSRPRF\ SECADM,CHGUSRPRF\ SECADM\ DISABLE,CHGUSRPRF\ STUDENT\ DISABLE,WRKUSRPRF,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-profile-admin-test.img) -kernel $(TARGET)
	@grep -aF "Profiles created" $(BUILD)/qemu-profile-admin-1.log
	@grep -aF "SECADM    100    1      SECADM  ENABLED   SET" $(BUILD)/qemu-profile-admin-1.log
	@grep -aF "Profile CLERK created with user ID 3000." $(BUILD)/qemu-profile-admin-1.log
	@grep -aF "Profile already exists." $(BUILD)/qemu-profile-admin-1.log
	@grep -aF "Usage: CRTUSRPRF name [GROUP n] [SECADM]" $(BUILD)/qemu-profile-admin-1.log
	@grep -aF "You cannot delete your own profile." $(BUILD)/qemu-profile-admin-1.log
	@grep -aF "You cannot disable your own profile." $(BUILD)/qemu-profile-admin-1.log
	@grep -aF "CLERK     3000   20     USER    ENABLED   EXPIRED" $(BUILD)/qemu-profile-admin-1.log
	@grep -aF "STUDENT   1000   10     USER    DISABLED  NOT SET" $(BUILD)/qemu-profile-admin-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-profile-admin-2.log \
		--timeout 120 --choices 1,4,clerkt01,clerkt01,clerkt01,clerkown,clerkown,CHGUSRPRF\ STUDENT\ ENABLE,WRKUSRPRF,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-profile-admin-test.img) -kernel $(TARGET)
	@grep -aF "STUDENT (disabled)" $(BUILD)/qemu-profile-admin-2.log
	@grep -aF "Profile is disabled; a security administrator must enable it." $(BUILD)/qemu-profile-admin-2.log
	@grep -aF "Password expired; choose a new password." $(BUILD)/qemu-profile-admin-2.log
	@grep -aF "New password must differ from the current one." $(BUILD)/qemu-profile-admin-2.log
	@grep -aF "Password changed." $(BUILD)/qemu-profile-admin-2.log
	@grep -aF "Not authorized: security administrator required." $(BUILD)/qemu-profile-admin-2.log
	@grep -aF "CLERK     3000   20     USER    ENABLED   SET" $(BUILD)/qemu-profile-admin-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-profile-admin-3.log \
		--timeout 150 --choices 4,wrong001,4,wrong002,4,wrong003,4,3,adminpw1,CHGUSRPRF\ CLERK\ RESETPWD,reset001,reset001,CHGUSRPRF\ CLERK\ ENABLE,CHGUSRPRF\ STUDENT\ ENABLE,DLTUSRPRF\ GUEST,CRTUSRPRF\ TRAINEE,trainee1,trainee1,WRKUSRPRF,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-profile-admin-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Invalid password.' $(BUILD)/qemu-profile-admin-3.log)" -eq 3
	@grep -aF "Profile disabled after repeated invalid passwords." $(BUILD)/qemu-profile-admin-3.log
	@grep -aF "Profile is disabled; a security administrator must enable it." $(BUILD)/qemu-profile-admin-3.log
	@grep -aF "Password reset; it expires at next sign-on." $(BUILD)/qemu-profile-admin-3.log
	@grep -aF "Profile enabled." $(BUILD)/qemu-profile-admin-3.log
	@grep -aF "Profile deleted; user ID 2000 is retired." $(BUILD)/qemu-profile-admin-3.log
	@grep -aF "Profile TRAINEE created with user ID 3001." $(BUILD)/qemu-profile-admin-3.log
	@grep -aF "STUDENT   1000   10     USER    ENABLED" $(BUILD)/qemu-profile-admin-3.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-profile-admin-4.log \
		--timeout 120 --choices 3,reset001,clerk002,clerk002,SBMJOB\ writer,RUNJOB,WRKUSRPRF,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-profile-admin-test.img) -kernel $(TARGET)
	@! grep -aF "GUEST" $(BUILD)/qemu-profile-admin-4.log
	@grep -aF "Password expired; choose a new password." $(BUILD)/qemu-profile-admin-4.log
	@grep -aF "Password changed." $(BUILD)/qemu-profile-admin-4.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-profile-admin-4.log
	@grep -aF "TRAINEE   3001   10     USER    ENABLED   EXPIRED" $(BUILD)/qemu-profile-admin-4.log
	@grep -aF "Next new user ID: 3002" $(BUILD)/qemu-profile-admin-4.log

# Object lifecycle and safe profile deletion across five boots of one disk:
# reserved SYSTEM library, DLTOBJ/DLTLIB owner rules, CHGOBJOWN, and
# DLTUSRPRF refusing, deleting (DLTOBJ), or transferring (CHGOWN) objects.
LIFECYCLE_DISK = $(BUILD)/qemu-object-lifecycle-test.img
LIFECYCLE_QEMU = $(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(LIFECYCLE_DISK)) -kernel $(TARGET)
check-object-lifecycle: $(TARGET) $(OBJECT_WRITER)
	@python3 tools/seed_qemu_disk.py $(LIFECYCLE_DISK) --program writer=$(OBJECT_WRITER)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-lifecycle-1.log \
		--timeout 120 --choices 3,adminpw1,adminpw1,CRTUSRPRF\ CLERK,clerkt01,clerkt01,CRTUSRPRF\ TEMP,tempt001,tempt001,CRTLIB\ SYSTEM,CRTLIB\ system,SIGNOFF -- $(LIFECYCLE_QEMU)
	@test "$$(grep -acF 'Library name SYSTEM is reserved for the kernel.' $(BUILD)/qemu-lifecycle-1.log)" -eq 2
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-lifecycle-2.log \
		--timeout 120 --choices 4,clerkt01,clerkown,clerkown,CRTLIB\ SALES,CRTOBJ\ SALES/ORDERS\ first\ order,CRTOBJ\ SALES/NOTE\ memo,DLTOBJ\ sales/note,DLTOBJ\ SALES/NOTE,DLTOBJ\ SALES/_LIB,DLTOBJ\ SYSTEM/PROFILES,DLTLIB\ SALES,SBMJOB\ writer,SIGNOFF -- $(LIFECYCLE_QEMU)
	@grep -aF "Object deleted." $(BUILD)/qemu-lifecycle-2.log
	@grep -aF "Object not found." $(BUILD)/qemu-lifecycle-2.log
	@grep -aF "That name is a library marker; use DLTLIB." $(BUILD)/qemu-lifecycle-2.log
	@grep -aF "Objects in library SYSTEM belong to the kernel." $(BUILD)/qemu-lifecycle-2.log
	@grep -aF "Library is not empty: 1 object(s)." $(BUILD)/qemu-lifecycle-2.log
	@grep -aF "Job 1 submitted." $(BUILD)/qemu-lifecycle-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-lifecycle-3.log \
		--timeout 120 --choices 5,tempt001,tempown1,tempown1,CRTLIB\ SCRATCH,CRTOBJ\ SCRATCH/X\ data,CRTOBJ\ SCRATCH/Y\ more,DLTOBJ\ SALES/ORDERS,CHGOBJOWN\ SCRATCH/Y\ CLERK,SIGNOFF -- $(LIFECYCLE_QEMU)
	@grep -aF "Not authorized: only the owner or a security administrator can delete it." $(BUILD)/qemu-lifecycle-3.log
	@grep -aF "Ownership changed." $(BUILD)/qemu-lifecycle-3.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-lifecycle-4.log \
		--timeout 120 --choices 3,adminpw1,DLTUSRPRF\ CLERK,DLTUSRPRF\ TEMP\ DLTOBJ,CHGOBJOWN\ SCRATCH/Y\ TEMP,DLTUSRPRF\ TEMP\ DLTOBJ,DLTUSRPRF\ CLERK\ CHGOWN\ STUDENT,WRKUSRPRF,SIGNOFF -- $(LIFECYCLE_QEMU)
	@grep -aF "Refused: the profile owns 3 object(s)." $(BUILD)/qemu-lifecycle-4.log
	@grep -aF "Refused: library SCRATCH holds objects owned by other profiles; use CHGOWN." $(BUILD)/qemu-lifecycle-4.log
	@grep -aF "3 object(s) deleted." $(BUILD)/qemu-lifecycle-4.log
	@grep -aF "2 object(s) transferred to STUDENT." $(BUILD)/qemu-lifecycle-4.log
	@grep -aF "1 job queue/log object(s) discarded." $(BUILD)/qemu-lifecycle-4.log
	@test "$$(grep -acF 'Profile deleted; user ID' $(BUILD)/qemu-lifecycle-4.log)" -eq 2
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-lifecycle-5.log \
		--timeout 120 --choices 1,stud0001,stud0001,WRKLIB,DSPOBJ\ SALES/ORDERS,CRTOBJ\ SALES/MORE\ extra,DLTLIB\ SALES,DLTOBJ\ SALES/ORDERS,DLTOBJ\ SALES/MORE,DLTLIB\ SALES,WRKLIB,CRTLIB\ SCRATCH,SIGNOFF -- $(LIFECYCLE_QEMU)
	@grep -aF "  SALES" $(BUILD)/qemu-lifecycle-5.log
	@grep -aF "first order" $(BUILD)/qemu-lifecycle-5.log
	@grep -aF "Library is not empty: 2 object(s)." $(BUILD)/qemu-lifecycle-5.log
	@grep -aF "Library deleted." $(BUILD)/qemu-lifecycle-5.log
	@grep -aF "Library created." $(BUILD)/qemu-lifecycle-5.log

# A program probes the kernel's SYSTEM/ namespace through MI syscalls while
# its own queue object exists there; WRKOBJ shows owners, and WRKOBJ *ALL is
# administrator-only and includes kernel bookkeeping.
# The firmware clock (RTAS get-time-of-day): the boot line, DSPTIME, and
# RTVTIME in a script, compared against the host's UTC date.
CLOCK_RE = [0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}:[0-9]{2}
check-clock: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-clock-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-clock.log \
		--timeout 120 --choices "1,learnme,learnme,DSPTIME,DSPSYSSTS,CRTLIB DEMO,CRTOBJ DEMO/TM DCL VAR(&D) LEN(10);DCL VAR(&T) LEN(8);RTVTIME DATE(&D) TIME(&T);SNDMSG day=&D at=&T;IF COND(%SST(&T 3 1) *EQ ':') THEN(SNDMSG colon-ok);RTVTIME TIME(&D) DATE(&T),CRTOBJ DEMO/DL SNDMSG before;DLYJOB DLY(3);SNDMSG after;DLYJOB DLY(61),SBMJOB SCRIPT DEMO/TM,RUNJOB,CALL sample,SBMJOB sample,ENDJOB 3,CALL sample,CALL sample,CALL sample,WRKJOBH,DSPJOB 1,DSPJOB 3,SBMJOB SCRIPT DEMO/DL,RUNJOB,CRTOBJ DEMO/MANY DCL VAR(&I) TYPE(*DEC) LEN(2);DOFOR VAR(&I) FROM(1) TO(40);CRTOBJ DEMO/N&I x;ENDDO,SBMJOB SCRIPT DEMO/MANY,RUNJOB,DSPSYSSTS,WRKOBJ,SIGNOFF" -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-clock-test.img) -kernel $(TARGET)
	@grep -aE "^Clock: [0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}:[0-9]{2} UTC.?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^Date and time: $$(date -u +%Y)-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}:[0-9]{2} UTC.?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^day=[0-9]{4}-[0-9]{2}-[0-9]{2} at=[0-9]{2}:[0-9]{2}:[0-9]{2}.?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^colon-ok.?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  Up time: [0-9]+ s.?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  Memory: 512 MiB.?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  Profiles: 3 of 8.?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  Objects: [0-9]+ of 128.?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  Objects: (4[3-9]|5[0-9]) of 128.?$$" $(BUILD)/qemu-clock.log
	@grep -aF "Job 8 exit status: 0x00000000" $(BUILD)/qemu-clock.log
	@grep -aE "DEMO/N1 " $(BUILD)/qemu-clock.log
	@grep -aE "DEMO/N40 " $(BUILD)/qemu-clock.log
	@grep -aE "^  Object log: [0-9]+ of 4096 sectors used in bank [01].?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  Storage recoveries: 0.?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  Program time limit: 2 s.?$$" $(BUILD)/qemu-clock.log
	@grep -aF "Value is longer than the variable." $(BUILD)/qemu-clock.log
	@grep -aF "Job 1 exit status: 0x00000004" $(BUILD)/qemu-clock.log
	@grep -aE "^after.?$$" $(BUILD)/qemu-clock.log
	@grep -aF "Usage: DLYJOB DLY(seconds), 1-60" $(BUILD)/qemu-clock.log
	@grep -aE "^Elapsed: 3[0-9]{3} ms.?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  6 sample status=0x00000000 $(CLOCK_RE).?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  3 sample ENDED $(CLOCK_RE).?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  2 sample status=0x00000000 $(CLOCK_RE).?$$" $(BUILD)/qemu-clock.log
	@grep -aE "^  1 DEMO/TM status=0x00000004 $(CLOCK_RE).?$$" $(BUILD)/qemu-clock.log
	@grep -aF "Job 1 Program: DEMO/TM (script) Exit status: 0x00000004" $(BUILD)/qemu-clock.log
	@grep -aE "^Finished: $(CLOCK_RE) UTC.?$$" $(BUILD)/qemu-clock.log
	@grep -aF "Its log is no longer retained" $(BUILD)/qemu-clock.log
	@grep -aE "^Ended: $(CLOCK_RE) UTC.?$$" $(BUILD)/qemu-clock.log

# A program that never returns is stopped by the decrementer time limit;
# the console, a following program, and a queued job all carry on. The
# second boot (as SECADM) raises the limit past one decrementer period, so
# the handler resumes programs: longrun checks its registers survive, and
# spin is stopped after the new limit.
check-time-limit: $(TARGET) $(SPIN_PROGRAM) $(USER_SAMPLE) $(LONGRUN_PROGRAM)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-time-limit-test.img \
		--program spin=$(SPIN_PROGRAM) --program sample=$(USER_SAMPLE) \
		--program longrun=$(LONGRUN_PROGRAM)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-time-limit.log \
		--timeout 150 --choices "1,learnme,learnme,DSPTIMLMT,CHGTIMLMT 10,CALL spin,CALL sample,SBMJOB spin,RUNJOB,SBMJOB spin TIMLMT(0),SBMJOB spin TIMLMT(9),SBMJOB spin timlmt(1),WRKJOBQ,RUNJOB,CRTLIB DEMO,CRTOBJ DEMO/S CALL spin;MONMSG;SNDMSG after-spin,SBMJOB SCRIPT DEMO/S TIMLMT(1),RUNJOB,DSPMSG,SIGNOFF" -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-time-limit-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Spinning until the time limit' $(BUILD)/qemu-time-limit.log)" -eq 4
	@grep -aF "Use TIMLMT(seconds), 1-3600." $(BUILD)/qemu-time-limit.log
	@grep -aF "TIMLMT above the system limit needs a security administrator." $(BUILD)/qemu-time-limit.log
	@grep -aE "^  4 spin TIMLMT\(1\) READY.?$$" $(BUILD)/qemu-time-limit.log
	@test "$$(grep -acF 'Program stopped: time limit (1 s) exceeded.' $(BUILD)/qemu-time-limit.log)" -eq 2
	@grep -aE "^Elapsed: (9[0-9]{2}|1[0-9]{3}) ms.?$$" $(BUILD)/qemu-time-limit.log
	@grep -aF "Job 5 submitted (script)." $(BUILD)/qemu-time-limit.log
	@grep -aE "^after-spin.?$$" $(BUILD)/qemu-time-limit.log
	@test "$$(grep -acF 'Program stopped: time limit (2 s) exceeded.' $(BUILD)/qemu-time-limit.log)" -eq 2
	@grep -aF "User program failed, code 0x00000900" $(BUILD)/qemu-time-limit.log
	@grep -aF "Hello from an Open400i program" $(BUILD)/qemu-time-limit.log
	@grep -aF "Job 2 exit status: 0x00000000" $(BUILD)/qemu-time-limit.log
	@grep -aF "Job 3 (spin) failed, code 0x00000900." $(BUILD)/qemu-time-limit.log
	@grep -aE "^Elapsed: (19|2[0-9])[0-9][0-9] ms.?$$" $(BUILD)/qemu-time-limit.log
	@grep -aF "Program time limit: 2 s." $(BUILD)/qemu-time-limit.log
	@grep -aF "Not authorized: security administrator required." $(BUILD)/qemu-time-limit.log
	@! grep -aF "Program time limit changed" $(BUILD)/qemu-time-limit.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-time-limit-admin.log \
		--timeout 150 --choices "3,adminpw1,adminpw1,SBMJOB longrun TIMLMT(8),RUNJOB,CHGTIMLMT 0,CHGTIMLMT 3601,CHGTIMLMT 1x,CHGTIMLMT 10,DSPTIMLMT,CALL longrun,CHGTIMLMT 5,CALL spin,SIGNOFF" -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-time-limit-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Use CHGTIMLMT seconds (1-3600).' $(BUILD)/qemu-time-limit-admin.log)" -eq 3
	@test "$$(grep -acE '^Long run finished: registers preserved.?$$' $(BUILD)/qemu-time-limit-admin.log)" -eq 2
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-time-limit-admin.log
	@grep -aF "Job 2 exit status: 0x00000000" $(BUILD)/qemu-time-limit-admin.log
	@grep -aF "Program time limit changed to 10 s." $(BUILD)/qemu-time-limit-admin.log
	@grep -aF "Program time limit: 10 s." $(BUILD)/qemu-time-limit-admin.log
	@grep -aE "^Long run finished: registers preserved.?$$" $(BUILD)/qemu-time-limit-admin.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-time-limit-admin.log
	@grep -aE "^Elapsed: (29|3[0-9])[0-9][0-9] ms.?$$" $(BUILD)/qemu-time-limit-admin.log
	@grep -aF "Program stopped: time limit (5 s) exceeded." $(BUILD)/qemu-time-limit-admin.log
	@grep -aE "^Elapsed: (49|5[0-9])[0-9][0-9] ms.?$$" $(BUILD)/qemu-time-limit-admin.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-time-limit-reboot.log \
		--timeout 120 --choices "1,learnme,DSPTIMLMT,SIGNOFF" -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-time-limit-test.img) -kernel $(TARGET)
	@grep -aF "Program time limit: 5 s." $(BUILD)/qemu-time-limit-reboot.log
	@! grep -aF "System settings damaged" $(BUILD)/qemu-time-limit-reboot.log

check-system-namespace: $(TARGET) $(SYSTEM_PROBE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-system-namespace-test.img \
		--program probe=$(SYSTEM_PROBE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-system-namespace-1.log \
		--timeout 120 --choices 1,learnme,learnme,SBMJOB\ probe,CALL\ probe,CRTLIB\ DEMO,CRTOBJ\ DEMO/HELLO\ hi,WRKOBJ,WRKOBJ\ *ALL,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-system-namespace-test.img) -kernel $(TARGET)
	@grep -aF "SYSTEM namespace closed to programs" $(BUILD)/qemu-system-namespace-1.log
	@grep -aF "Job 2 exit status: 0x00000000" $(BUILD)/qemu-system-namespace-1.log
	@grep -aE "^  DEMO/HELLO +STUDENT +2" $(BUILD)/qemu-system-namespace-1.log
	@! grep -aE "^  SYSTEM/" $(BUILD)/qemu-system-namespace-1.log
	@grep -aF "Not authorized: security administrator required." $(BUILD)/qemu-system-namespace-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-system-namespace-2.log \
		--timeout 120 --choices 3,adminpw1,adminpw1,WRKOBJ,WRKOBJ\ *ALL,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-system-namespace-test.img) -kernel $(TARGET)
	@grep -aF "All objects:" $(BUILD)/qemu-system-namespace-2.log
	@grep -aE "^  SYSTEM/PROFILES +\*KERNEL" $(BUILD)/qemu-system-namespace-2.log
	@grep -aE "^  SYSTEM/QUEUE1000 +STUDENT" $(BUILD)/qemu-system-namespace-2.log
	@grep -aE "^  SYSTEM/LOG1000_0 +STUDENT" $(BUILD)/qemu-system-namespace-2.log
	@grep -aE "^  DEMO/HELLO +STUDENT" $(BUILD)/qemu-system-namespace-2.log

# Hold, release, and end pending jobs; RUNJOB skips held jobs; held state
# and queue order survive a reboot (queue record format v3).
check-job-control: $(TARGET) $(USER_SAMPLE) $(OBJECT_WRITER)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-job-control-test.img \
		--program sample=$(USER_SAMPLE) --program writer=$(OBJECT_WRITER)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-job-control-1.log \
		--timeout 120 --choices 1,learnme,learnme,SBMJOB\ sample,SBMJOB\ writer,SBMJOB\ sample,HLDJOB\ 1,HLDJOB\ 1,WRKJOBQ,ENDJOB\ 3,DSPJOB\ 1,RUNJOB,WRKJOBQ,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-job-control-test.img) -kernel $(TARGET)
	@grep -aF "Job 1 held." $(BUILD)/qemu-job-control-1.log
	@grep -aF "Job is already held." $(BUILD)/qemu-job-control-1.log
	@grep -aF "  1 sample HELD" $(BUILD)/qemu-job-control-1.log
	@grep -aF "  2 writer READY" $(BUILD)/qemu-job-control-1.log
	@grep -aF "Job 3 ended before it ran; removed from the queue." $(BUILD)/qemu-job-control-1.log
	@grep -aF "Job 1 is pending and held; it has not run." $(BUILD)/qemu-job-control-1.log
	@grep -aF "Running queued job 2" $(BUILD)/qemu-job-control-1.log
	@grep -aF "Job 2 exit status: 0x00000000" $(BUILD)/qemu-job-control-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-job-control-2.log \
		--timeout 120 --choices 1,learnme,WRKJOBQ,RUNJOB,RLSJOB\ 1,RUNJOB,DSPJOB\ 3,WRKJOBH,WRKJOBQ,HLDJOB\ 9,HLDJOB\ x,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-job-control-test.img) -kernel $(TARGET)
	@grep -aF "  1 sample HELD" $(BUILD)/qemu-job-control-2.log
	@grep -aF "No ready jobs; all pending jobs are held. Use RLSJOB." $(BUILD)/qemu-job-control-2.log
	@grep -aF "Job 1 released." $(BUILD)/qemu-job-control-2.log
	@grep -aF "Running queued job 1" $(BUILD)/qemu-job-control-2.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-job-control-2.log
	@grep -aF "Job 3 Program: sample Status: ENDED (did not run)" $(BUILD)/qemu-job-control-2.log
	@grep -aF "Ended by ENDJOB before it ran." $(BUILD)/qemu-job-control-2.log
	@grep -aF "  3 sample ENDED" $(BUILD)/qemu-job-control-2.log
	@grep -aF "  (none)" $(BUILD)/qemu-job-control-2.log
	@grep -aF "No pending job with that ID." $(BUILD)/qemu-job-control-2.log
	@grep -aF "Usage: HLDJOB job-id" $(BUILD)/qemu-job-control-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-job-control-3.log \
		--timeout 120 --choices '1,learnme,SBMJOB sample,SBMJOB writer,SBMJOB sample,HLDJOB 5,RUNJOB *ALL,WRKJOBQ,RUNJOB *ALL,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-job-control-test.img) -kernel $(TARGET)
	@grep -aF "Job 4 exit status: 0x00000000" $(BUILD)/qemu-job-control-3.log
	@grep -aF "Job 6 exit status: 0x00000000" $(BUILD)/qemu-job-control-3.log
	@! grep -aF "Job 5 exit status" $(BUILD)/qemu-job-control-3.log
	@grep -aF "RUNJOB *ALL finished: 2 job(s) started." $(BUILD)/qemu-job-control-3.log
	@grep -aF "  5 writer HELD" $(BUILD)/qemu-job-control-3.log
	@grep -aF "No ready jobs; all pending jobs are held. Use RLSJOB." $(BUILD)/qemu-job-control-3.log

# Command-script batch jobs: a script object runs through RUNJOB with its
# commands echoed and captured in the job log; a disallowed command stops it
# with status 1; the log is readable after reboot. Choices are single-quoted
# because scripts contain ';'.
check-command-script: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-command-script-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-command-script-1.log \
		--timeout 120 --choices '1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/BUILD SNDMSG go; CRTLIB WORK; CRTOBJ WORK/A hello; DSPOBJ WORK/A; WRKLIB,CRTOBJ DEMO/BAD SNDMSG one; CHGPWD; SNDMSG never,SBMJOB SCRIPT DEMO/BUILD,SBMJOB SCRIPT demo/bad,SBMJOB SCRIPT DEMO/MISSING,SBMJOB SCRIPT DEMO/WAYTOOLONGNAME,WRKJOBQ,RUNJOB,RUNJOB,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-command-script-test.img) -kernel $(TARGET)
	@grep -aF "Job 1 submitted (script)." $(BUILD)/qemu-command-script-1.log
	@grep -aF "Job 2 submitted (script)." $(BUILD)/qemu-command-script-1.log
	@grep -aF "Script object not found, not readable" $(BUILD)/qemu-command-script-1.log
	@grep -aF "Script names are limited to 15 characters" $(BUILD)/qemu-command-script-1.log
	@grep -aF "  1 DEMO/BUILD (script) READY" $(BUILD)/qemu-command-script-1.log
	@grep -aF "Running queued job 1 (script DEMO/BUILD)" $(BUILD)/qemu-command-script-1.log
	@grep -aF "> CRTLIB WORK" $(BUILD)/qemu-command-script-1.log
	@grep -aF "5 command(s) run." $(BUILD)/qemu-command-script-1.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-command-script-1.log
	@grep -aF "Command not allowed in a script; job stopped." $(BUILD)/qemu-command-script-1.log
	@grep -aF "Job 2 exit status: 0x00000001" $(BUILD)/qemu-command-script-1.log
	@! grep -aF "> SNDMSG never" $(BUILD)/qemu-command-script-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-command-script-2.log \
		--timeout 120 --choices '1,learnme,WRKJOBH,DSPJOB 1,DSPOBJ WORK/A,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-command-script-test.img) -kernel $(TARGET)
	@grep -aF "1 DEMO/BUILD status=0x00000000" $(BUILD)/qemu-command-script-2.log
	@grep -aF "2 DEMO/BAD status=0x00000001" $(BUILD)/qemu-command-script-2.log
	@grep -aF "Job 1 Program: DEMO/BUILD (script) Exit status: 0x00000000" $(BUILD)/qemu-command-script-2.log
	@grep -aF "> DSPOBJ WORK/A" $(BUILD)/qemu-command-script-2.log
	@test "$$(grep -acF 'hello' $(BUILD)/qemu-command-script-2.log)" -ge 2

# CALL steps inside a command script: a passing program, a failing one
# (the object reader exits non-zero when DEMO/NOTE is absent), and an unknown
# program; afterwards the console still runs programs directly.
check-script-call: $(TARGET) $(USER_SAMPLE) $(OBJECT_READER)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-script-call-test.img \
		--program sample=$(USER_SAMPLE) --program reader=$(OBJECT_READER)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-script-call.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/STEPS SNDMSG a; CALL sample; SNDMSG b; CALL reader; SNDMSG never,CRTOBJ DEMO/NOPROG CALL nosuch,CRTOBJ DEMO/MON CALL reader; MONMSG; MONMSG; CALL nosuch; monmsg; SNDMSG end,SBMJOB SCRIPT DEMO/STEPS,SBMJOB SCRIPT DEMO/NOPROG,SBMJOB SCRIPT DEMO/MON,RUNJOB,RUNJOB,RUNJOB,DSPJOB 1,CALL sample,CRTOBJ DEMO/EX CRTLIB DEMO;MONMSG EXEC(SNDMSG libthere);DLTOBJ DEMO/NONE;SNDMSG goon;CALL nosuch;MONMSG EXEC(GOTO E);SNDMSG skipped;E: SNDMSG atE;DLTOBJ DEMO/NONE;MONMSG BAD(1),SBMJOB SCRIPT DEMO/EX,RUNJOB,CRTOBJ DEMO/CH SNDMSG chain;SBMJOB SCRIPT DEMO/CH2;SBMJOB sample;SBMJOB nosuch;MONMSG EXEC(SNDMSG nocat),CRTOBJ DEMO/CH2 SNDMSG second,SBMJOB SCRIPT DEMO/CH,RUNJOB,RUNJOB,RUNJOB,CRTOBJ DEMO/IN1 DCL VAR(&A) VALUE(child);SNDMSG in1-&A,CRTOBJ DEMO/IN2 SNDMSG in2;CALL nosuch;SNDMSG in2-never,CRTOBJ DEMO/IN3 CALL SCRIPT DEMO/IN1,CRTOBJ DEMO/OUT DCL VAR(&A) VALUE(parent);CALL SCRIPT demo/in1;SNDMSG out-&A;CALL SCRIPT DEMO/IN2;MONMSG,ADDLINE DEMO/OUT CALL SCRIPT DEMO/IN3;MONMSG EXEC(SNDMSG deep-refused);CALL SCRIPT DEMO/NONE;MONMSG;SNDMSG out-done,SBMJOB SCRIPT DEMO/OUT,RUNJOB,CRTOBJ DEMO/SQ CHGVAR VAR(&P1) VALUE(&P1 * 2);CHGVAR VAR(&P2) VALUE(&P2 *TCAT !);SNDMSG got=&P3,CRTOBJ DEMO/SX CHGVAR VAR(&P1) VALUE(changed);CALL nosuch,CRTOBJ DEMO/RT CHGVAR VAR(&P1) VALUE(early);IF COND(1 = 1) THEN(RETURN);SNDMSG rt-never,CRTOBJ DEMO/PC DCL VAR(&N) TYPE(*DEC) LEN(3) VALUE(21);DCL VAR(&S) VALUE(hi);CALL SCRIPT DEMO/SQ PARM(&N &S '\''a b'\'');SNDMSG n=&N s=&S,ADDLINE DEMO/PC CALL SCRIPT DEMO/SQ PARM(1 2 3 4 5);MONMSG EXEC(SNDMSG five-refused);CALL SCRIPT DEMO/SX PARM(&S);MONMSG;SNDMSG still=&S,CRTOBJ DEMO/RC DCL VAR(&S) VALUE(x);CALL SCRIPT DEMO/RT PARM(&S);SNDMSG rc=&S;RETURN;SNDMSG rc-never,SBMJOB SCRIPT DEMO/PC,RUNJOB,SBMJOB SCRIPT DEMO/RC,RUNJOB,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-script-call-test.img) -kernel $(TARGET)
	@grep -aF "> CALL sample" $(BUILD)/qemu-script-call.log
	@grep -aF "Program exit status: 0x00000000" $(BUILD)/qemu-script-call.log
	@grep -aF "> SNDMSG b" $(BUILD)/qemu-script-call.log
	@grep -aF "Called program failed." $(BUILD)/qemu-script-call.log
	@grep -aF "Job stopped (no MONMSG after the CALL)." $(BUILD)/qemu-script-call.log
	@grep -aF "Job 1 exit status: 0x00000003" $(BUILD)/qemu-script-call.log
	@! grep -aF "> SNDMSG never" $(BUILD)/qemu-script-call.log
	@grep -aF "Program not in the catalog." $(BUILD)/qemu-script-call.log
	@grep -aF "Job 2 exit status: 0x00000003" $(BUILD)/qemu-script-call.log
	@grep -aF "Job 1 Program: DEMO/STEPS (script) Exit status: 0x00000003" $(BUILD)/qemu-script-call.log
	@test "$$(grep -acF 'Hello from an Open400i program' $(BUILD)/qemu-script-call.log)" -ge 3
	@test "$$(grep -acF 'CALL failure monitored; job continues.' $(BUILD)/qemu-script-call.log)" -eq 8
	@grep -aF "> SNDMSG end" $(BUILD)/qemu-script-call.log
	@grep -aF "6 command(s) run." $(BUILD)/qemu-script-call.log
	@grep -aF "2 monitored failure(s)." $(BUILD)/qemu-script-call.log
	@grep -aF "Job 3 exit status: 0x00000000" $(BUILD)/qemu-script-call.log
	@grep -aF "Job 4 exit status: 0x00000000" $(BUILD)/qemu-script-call.log
	@grep -aF "Command failure monitored; job continues." $(BUILD)/qemu-script-call.log
	@grep -aF "  exec: SNDMSG libthere" $(BUILD)/qemu-script-call.log
	@grep -aE "^libthere.?$$" $(BUILD)/qemu-script-call.log
	@grep -aE "^goon.?$$" $(BUILD)/qemu-script-call.log
	@grep -aF "  exec: GOTO E" $(BUILD)/qemu-script-call.log
	@! grep -aF "> SNDMSG skipped" $(BUILD)/qemu-script-call.log
	@grep -aE "^atE.?$$" $(BUILD)/qemu-script-call.log
	@grep -aF "Usage: MONMSG [MSGID(OPNnnnn ...)] [EXEC(step)]" $(BUILD)/qemu-script-call.log
	@grep -aF "Job 5 exit status: 0x00000004" $(BUILD)/qemu-script-call.log
	@grep -aF "Job 7 submitted (script)." $(BUILD)/qemu-script-call.log
	@grep -aF "Job 8 submitted." $(BUILD)/qemu-script-call.log
	@grep -aE "^nocat.?$$" $(BUILD)/qemu-script-call.log
	@grep -aF "Job 6 exit status: 0x00000000" $(BUILD)/qemu-script-call.log
	@grep -aE "^second.?$$" $(BUILD)/qemu-script-call.log
	@grep -aF "Job 7 exit status: 0x00000000" $(BUILD)/qemu-script-call.log
	@grep -aF "Running queued job 8" $(BUILD)/qemu-script-call.log
	@grep -aF "Job 8 exit status: 0x00000000" $(BUILD)/qemu-script-call.log
	@test "$$(grep -acE "^Elapsed: [0-9]+ ms.?$$" $(BUILD)/qemu-script-call.log)" -ge 6
	@grep -aF "Calling script DEMO/IN1" $(BUILD)/qemu-script-call.log
	@grep -aE "^in1-child.?$$" $(BUILD)/qemu-script-call.log
	@grep -aE "^out-parent.?$$" $(BUILD)/qemu-script-call.log
	@grep -aF "Called script DEMO/IN1 ended, status 0x00000000, 2 command(s) run." $(BUILD)/qemu-script-call.log
	@grep -aE "^in2.?$$" $(BUILD)/qemu-script-call.log
	@! grep -aE "^(> SNDMSG )?in2-never" $(BUILD)/qemu-script-call.log
	@grep -aF "Called script DEMO/IN2 ended, status 0x00000003" $(BUILD)/qemu-script-call.log
	@grep -aF "A called script cannot CALL SCRIPT again." $(BUILD)/qemu-script-call.log
	@grep -aE "^deep-refused.?$$" $(BUILD)/qemu-script-call.log
	@grep -aE "^out-done.?$$" $(BUILD)/qemu-script-call.log
	@grep -aF "Job 9 exit status: 0x00000000" $(BUILD)/qemu-script-call.log
	@grep -aE "^got=a b.?$$" $(BUILD)/qemu-script-call.log
	@grep -aE "^n=42 s=hi!.?$$" $(BUILD)/qemu-script-call.log
	@grep -aE "^five-refused.?$$" $(BUILD)/qemu-script-call.log
	@grep -aE "^still=hi!.?$$" $(BUILD)/qemu-script-call.log
	@grep -aF "Job 10 exit status: 0x00000000" $(BUILD)/qemu-script-call.log
	@grep -aE "^rc=early.?$$" $(BUILD)/qemu-script-call.log
	@! grep -aE "^(> SNDMSG )?rt-never" $(BUILD)/qemu-script-call.log
	@! grep -aE "^(> SNDMSG )?rc-never" $(BUILD)/qemu-script-call.log
	@test "$$(grep -acF 'RETURN: script ends here.' $(BUILD)/qemu-script-call.log)" -eq 2
	@grep -aF "Job 11 exit status: 0x00000000" $(BUILD)/qemu-script-call.log

# Script variables: DCL/CHGVAR and &name substitution, a quoted VALUE, a
# self-referencing CHGVAR, and the two variable errors (exit status 4).
check-script-vars: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-script-vars-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-script-vars.log \
		--timeout 150 --choices "1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/V1 DCL VAR(&L) VALUE(WORK);DCL VAR(&M) VALUE('hi you');CRTLIB &L;CRTOBJ &L/A &M,CRTOBJ DEMO/V2 DCL VAR(&M) LEN(9) VALUE(x);CHGVAR VAR(&M) VALUE(&M y);SNDMSG &M;DSPOBJ WORK/A,CRTOBJ DEMO/E1 DCL VAR(&X) LEN(2) VALUE(abc),CRTOBJ DEMO/E2 SNDMSG &NOPE,SBMJOB SCRIPT DEMO/V1,SBMJOB SCRIPT DEMO/V2,SBMJOB SCRIPT DEMO/E1,SBMJOB SCRIPT DEMO/E2,RUNJOB,RUNJOB,RUNJOB,RUNJOB,CRTOBJ DEMO/V16 DCL VAR(&A1) VALUE(1);DCL VAR(&A2);DCL VAR(&A3);DCL VAR(&A4);DCL VAR(&A5);DCL VAR(&A6);DCL VAR(&A7);DCL VAR(&A8),ADDLINE DEMO/V16 DCL VAR(&B1);DCL VAR(&B2);DCL VAR(&B3);DCL VAR(&B4);DCL VAR(&B5);DCL VAR(&B6);DCL VAR(&B7);DCL VAR(&B8) VALUE(8),ADDLINE DEMO/V16 SNDMSG sum=&A1&B8;DCL VAR(&C17) VALUE(x),SBMJOB SCRIPT DEMO/V16,RUNJOB,SIGNOFF" -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-script-vars-test.img) -kernel $(TARGET)
	@grep -aF "  = CRTLIB WORK" $(BUILD)/qemu-script-vars.log
	@grep -aF "  = CRTOBJ WORK/A hi you" $(BUILD)/qemu-script-vars.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-script-vars.log
	@grep -aF "  = SNDMSG x y" $(BUILD)/qemu-script-vars.log
	@grep -aF "Job 2 exit status: 0x00000000" $(BUILD)/qemu-script-vars.log
	@grep -aF "VALUE is longer than the variable." $(BUILD)/qemu-script-vars.log
	@grep -aF "Job 3 exit status: 0x00000004" $(BUILD)/qemu-script-vars.log
	@grep -aF "Variable not declared: &NOPE" $(BUILD)/qemu-script-vars.log
	@grep -aF "Job 4 exit status: 0x00000004" $(BUILD)/qemu-script-vars.log
	@grep -aE "^sum=18.?$$" $(BUILD)/qemu-script-vars.log
	@grep -aF "Too many variables (16 per job)." $(BUILD)/qemu-script-vars.log
	@grep -aF "Job 5 exit status: 0x00000004" $(BUILD)/qemu-script-vars.log

# Script control flow: labels, GOTO, IF COND(... *EQ|*NE ...) THEN(...), a
# loop driven by CHGVAR, the step limit (exit 5), and a missing label (exit 4).
check-script-control: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-script-control-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-script-control.log \
		--timeout 150 --choices "1,learnme,learnme,HELP SCRIPT,CRTLIB DEMO,CRTOBJ DEMO/L DCL VAR(&N) VALUE(a);T: SNDMSG &N;IF COND(&N = a--) THEN(GOTO E);CHGVAR VAR(&N) VALUE(&N-);GOTO T;E: SNDMSG done,CRTOBJ DEMO/Q IF COND('a b' *NE 'a b') THEN(CALL nosuch);IF COND(x *EQ x) THEN(GOTO CMDLBL(Z));SNDMSG skipped;Z: SNDMSG end,CRTOBJ DEMO/INF X: GOTO X,CRTOBJ DEMO/BADL GOTO CMDLBL(NOWHERE),SBMJOB SCRIPT DEMO/L,SBMJOB SCRIPT DEMO/Q,SBMJOB SCRIPT DEMO/INF,SBMJOB SCRIPT DEMO/BADL,RUNJOB,RUNJOB,RUNJOB,RUNJOB,SIGNOFF" -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-script-control-test.img) -kernel $(TARGET)
	@grep -aF "    3 CALL failed, 4 variable/label/IF error, 5 over 256 steps." $(BUILD)/qemu-script-control.log
	@grep -aF "  = SNDMSG a-" $(BUILD)/qemu-script-control.log
	@grep -aF "  = SNDMSG a--" $(BUILD)/qemu-script-control.log
	@test "$$(grep -acF '  condition true' $(BUILD)/qemu-script-control.log)" -eq 2
	@grep -aF "> E: SNDMSG done" $(BUILD)/qemu-script-control.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-script-control.log
	@! grep -aF "Program not in the catalog." $(BUILD)/qemu-script-control.log
	@! grep -aF "> SNDMSG skipped" $(BUILD)/qemu-script-control.log
	@grep -aF "> Z: SNDMSG end" $(BUILD)/qemu-script-control.log
	@grep -aF "Job 2 exit status: 0x00000000" $(BUILD)/qemu-script-control.log
	@grep -aF "Step limit (256) reached; job stopped." $(BUILD)/qemu-script-control.log
	@grep -aF "Job 3 exit status: 0x00000005" $(BUILD)/qemu-script-control.log
	@grep -aF "Label not found: NOWHERE" $(BUILD)/qemu-script-control.log
	@grep -aF "Job 4 exit status: 0x00000004" $(BUILD)/qemu-script-control.log

# Script blocks: IF ... THEN(DO) / ENDDO / ELSE CMD(DO|step), nested IF/ELSE
# inside a block, and the two block errors (exit status 4).
check-script-blocks: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-script-blocks-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-script-blocks.log \
		--timeout 150 --choices "1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/B DCL VAR(&A) VALUE(x);IF COND(&A *EQ y) THEN(DO);SNDMSG wrong1;ENDDO;ELSE CMD(DO);SNDMSG right1;IF COND(&A *NE x) THEN(SNDMSG wrong2);ELSE CMD(SNDMSG right2);ENDDO;SNDMSG end1,CRTOBJ DEMO/C IF COND(a = a) THEN(DO);SNDMSG yes;ENDDO;ELSE CMD(DO);SNDMSG no;ENDDO;IF COND(a = a) THEN(SNDMSG one);ELSE CMD(SNDMSG two);SNDMSG fin,CRTOBJ DEMO/D ELSE CMD(SNDMSG x),CRTOBJ DEMO/E IF COND(a = b) THEN(DO);SNDMSG x,SBMJOB SCRIPT DEMO/B,SBMJOB SCRIPT DEMO/C,SBMJOB SCRIPT DEMO/D,CRTOBJ DEMO/W DCL VAR(&I) TYPE(*DEC) LEN(2);DOWHILE COND(&I *LT 5);CHGVAR VAR(&I) VALUE(&I + 1);IF COND(&I *EQ 2) THEN(ITERATE);IF COND(&I *EQ 4) THEN(LEAVE);SNDMSG it&I;ENDDO,ADDLINE DEMO/W DOWHILE COND(&I *GT 9);SNDMSG never;ENDDO;SNDMSG done&I,CRTOBJ DEMO/X DCL VAR(&N) TYPE(*DEC);DOWHILE COND(1 *EQ 1);CHGVAR VAR(&N) VALUE(&N + 1);IF COND(&N *GE 3) THEN(DO);SNDMSG stop&N;LEAVE;ENDDO;ENDDO;SNDMSG after&N;LEAVE,SBMJOB SCRIPT DEMO/E,RUNJOB,RUNJOB,RUNJOB,RUNJOB,SBMJOB SCRIPT DEMO/W,SBMJOB SCRIPT DEMO/X,RUNJOB *ALL,CRTOBJ DEMO/S DCL VAR(&I) TYPE(*DEC);DOWHILE COND(&I *LT 9);CHGVAR VAR(&I) VALUE(&I + 1);SELECT;WHEN COND(&I *EQ 1) THEN(SNDMSG one);WHEN COND(&I *LE 2) THEN(DO);SNDMSG pair;ENDDO,ADDLINE DEMO/S WHEN COND(&I *EQ 4) THEN(LEAVE);OTHERWISE CMD(SNDMSG other&I);ENDSELECT;ENDDO;SNDMSG end&I,CRTOBJ DEMO/T WHEN COND(a = a) THEN(SNDMSG x),SBMJOB SCRIPT DEMO/S,SBMJOB SCRIPT DEMO/T,RUNJOB *ALL,CRTOBJ DEMO/U DCL VAR(&K) TYPE(*DEC);DOUNTIL COND(&K *GE 2);CHGVAR VAR(&K) VALUE(&K + 1);SNDMSG u&K;ENDDO;DOUNTIL COND(1 = 1);SNDMSG once;ENDDO,CRTOBJ DEMO/F DCL VAR(&J) TYPE(*DEC) LEN(2);DOFOR VAR(&J) FROM(10) TO(4) BY(-3);IF COND(&J *EQ 7) THEN(ITERATE);SNDMSG f&J;ENDDO;SNDMSG fend&J;DOFOR VAR(&J) FROM(1) TO(0);SNDMSG never2;ENDDO,SBMJOB SCRIPT DEMO/U,SBMJOB SCRIPT DEMO/F,RUNJOB *ALL,SIGNOFF" -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-script-blocks-test.img) -kernel $(TARGET)
	@grep -aE "^right1.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aF "  else: SNDMSG right2" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^right2.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^end1.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^wrong1.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^wrong2.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^yes.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^one.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^fin.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^no.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^two.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aF "Job 2 exit status: 0x00000000" $(BUILD)/qemu-script-blocks.log
	@grep -aF "ELSE must follow an IF step or its ENDDO." $(BUILD)/qemu-script-blocks.log
	@grep -aF "Job 3 exit status: 0x00000004" $(BUILD)/qemu-script-blocks.log
	@grep -aF "DO or SELECT without a matching ENDDO or ENDSELECT." $(BUILD)/qemu-script-blocks.log
	@grep -aF "Job 4 exit status: 0x00000004" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^it1.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^it3.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^it2.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^it4.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^never.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^done4.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aF "Job 5 exit status: 0x00000000" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^stop3.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^after3.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aF "LEAVE outside a DOWHILE loop." $(BUILD)/qemu-script-blocks.log
	@grep -aF "Job 6 exit status: 0x00000004" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^one.?$$" $(BUILD)/qemu-script-blocks.log
	@test "$$(grep -acE "^pair.?$$" $(BUILD)/qemu-script-blocks.log)" = 1
	@grep -aE "^other3.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^other[124].?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^end4.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aF "Job 7 exit status: 0x00000000" $(BUILD)/qemu-script-blocks.log
	@grep -aF "WHEN must be inside SELECT." $(BUILD)/qemu-script-blocks.log
	@grep -aF "Job 8 exit status: 0x00000004" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^u1.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^u2.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^u3.?$$" $(BUILD)/qemu-script-blocks.log
	@test "$$(grep -acE "^once.?$$" $(BUILD)/qemu-script-blocks.log)" = 1
	@grep -aF "Job 9 exit status: 0x00000000" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^f10.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^f4.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^f7.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^fend1.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aE "^never2.?$$" $(BUILD)/qemu-script-blocks.log
	@grep -aF "Job 10 exit status: 0x00000000" $(BUILD)/qemu-script-blocks.log
	@grep -aE "^Elapsed: [0-9]+ ms.?$$" $(BUILD)/qemu-script-blocks.log
	@! grep -aF "Completion message not saved" $(BUILD)/qemu-script-blocks.log

# Script numbers and compound conditions: TYPE(*DEC) with + and -, numeric
# *LT/*LE/*GT, *AND and *OR, parentheses, *AND before *OR, a malformed COND, and *DEC overflow.
check-script-numbers: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-script-numbers-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-script-numbers.log \
		--timeout 150 --choices "1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/N DCL VAR(&I) TYPE(*DEC) LEN(3);T: CHGVAR VAR(&I) VALUE(&I + 1);IF COND(&I *LT 5 *AND &I *NE 3) THEN(SNDMSG n=&I);IF COND(&I *LE 6) THEN(GOTO T);SNDMSG last=&I,CRTOBJ DEMO/O IF COND(b *GT a *OR 1 *GT 2) THEN(SNDMSG or-ok);IF COND(10 *GT 9) THEN(SNDMSG num-ok);IF COND((a = b *OR c = c) *AND (1 *LT 2 *OR *NOT 1)) THEN(SNDMSG paren-ok),ADDLINE DEMO/O IF COND(a = a *OR b = c *AND 1 = 2) THEN(SNDMSG prec-ok);IF COND(*NOT) THEN(SNDMSG x),CRTOBJ DEMO/P DCL VAR(&D) TYPE(*DEC) LEN(1) VALUE(9);CHGVAR VAR(&D) VALUE(&D + 1),CRTOBJ DEMO/EX DCL VAR(&I) TYPE(*DEC) LEN(2);L: CHGVAR VAR(&I) VALUE(&I + 1);CRTOBJ DEMO/ITEM&I made;IF COND(&I *LT 3) THEN(GOTO L);IF COND(&I *EQ 3) THEN(SNDMSG three);ELSE CMD(SNDMSG odd),SBMJOB SCRIPT DEMO/N,SBMJOB SCRIPT DEMO/O,SBMJOB SCRIPT DEMO/P,SBMJOB SCRIPT DEMO/EX,RUNJOB,RUNJOB,RUNJOB,RUNJOB,WRKOBJ,ADDLINE DEMO/ML DCL VAR(&X) VALUE(hello),ADDLINE DEMO/ML SNDMSG &X world,DSPOBJ DEMO/ML,SBMJOB SCRIPT DEMO/ML,RUNJOB,CRTOBJ DEMO/CAT DCL VAR(&A) VALUE('ab  ');DCL VAR(&B) VALUE(cd);CHGVAR VAR(&A) VALUE(&A *TCAT &B *BCAT 'x y' *CAT !);SNDMSG [&A],ADDLINE DEMO/CAT CHGVAR VAR(&B) VALUE('p *CAT q');SNDMSG &B;CHGVAR VAR(&B) VALUE(*CAT z),SBMJOB SCRIPT DEMO/CAT,RUNJOB,CRTOBJ DEMO/SST DCL VAR(&S) VALUE(OPEN400I);SNDMSG <%SST(&S 1 4)>;CHGVAR VAR(&S) VALUE(%SST(&S 5 3) *CAT x);SNDMSG &S;IF COND(%SST(&S 1 1) *EQ 4) THEN(SNDMSG first4);SNDMSG %SST(&S 3 9),SBMJOB SCRIPT DEMO/SST,RUNJOB,CRTOBJ DEMO/LT DCL VAR(&S) VALUE('  ab c  ');SNDMSG <%TRIM(&S)>;SNDMSG len%LEN(&S);DCL VAR(&T) VALUE(%TRIM(&S) *CAT x);SNDMSG &T;IF COND(%LEN(&T) *EQ 5) THEN(SNDMSG five);SNDMSG %LEN(S),SBMJOB SCRIPT DEMO/LT,RUNJOB,CRTOBJ DEMO/SC DCL VAR(&S) VALUE(abcabc);DCL VAR(&P) TYPE(*DEC) VALUE(%SCAN('ca' &S));SNDMSG p&P;IF COND(%SCAN('zz' &S) *EQ 0) THEN(SNDMSG nozz);SNDMSG %SCAN(x &S),SBMJOB SCRIPT DEMO/SC,RUNJOB,CRTOBJ DEMO/RJ DCL VAR(&U) LEN(10);DCL VAR(&N) TYPE(*DEC) LEN(4);RTVJOBA USER(&U) NBR(&N);SNDMSG who=&U job=&N;RTVJOBA USER(&X),SBMJOB SCRIPT DEMO/RJ,RUNJOB,CRTOBJ DEMO/MD DCL VAR(&M) TYPE(*DEC);CHGVAR VAR(&M) VALUE(-7 * 6);SNDMSG m&M;CHGVAR VAR(&M) VALUE(&M / 5);SNDMSG d&M;CHGVAR VAR(&M) VALUE(99999 * 99999);SNDMSG never3,CRTOBJ DEMO/DZ DCL VAR(&Z) TYPE(*DEC) VALUE(4 / 0),SBMJOB SCRIPT DEMO/MD,SBMJOB SCRIPT DEMO/DZ,RUNJOB *ALL,CRTOBJ DEMO/LG DCL VAR(&F) TYPE(*LGL);DCL VAR(&A) VALUE(abc);IF COND(*NOT &F) THEN(SNDMSG f0);CHGVAR VAR(&F) VALUE(&A *EQ abc);IF COND(&F *AND %LEN(&A) *EQ 3) THEN(SNDMSG f1),ADDLINE DEMO/LG SNDMSG flag=&F;CHGVAR VAR(&F) VALUE(maybe),SBMJOB SCRIPT DEMO/LG,RUNJOB,DSPMSG,SIGNOFF" -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-script-numbers-test.img) -kernel $(TARGET)
	@grep -aE "^n=1.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^n=2.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^n=4.?$$" $(BUILD)/qemu-script-numbers.log
	@! grep -aE "^n=3.?$$" $(BUILD)/qemu-script-numbers.log
	@! grep -aE "^n=5.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^last=7.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^or-ok.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^num-ok.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^paren-ok.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^prec-ok.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Malformed COND" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 2 exit status: 0x00000004" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Result has more digits than LEN." $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 3 exit status: 0x00000004" $(BUILD)/qemu-script-numbers.log
	@grep -aF "  = CRTOBJ DEMO/ITEM3 made" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^three.?$$" $(BUILD)/qemu-script-numbers.log
	@! grep -aE "^odd.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 4 exit status: 0x00000000" $(BUILD)/qemu-script-numbers.log
	@grep -aF "DEMO/ITEM2" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Line added; object is 25 bytes." $(BUILD)/qemu-script-numbers.log
	@grep -aF "Line added; object is 41 bytes." $(BUILD)/qemu-script-numbers.log
	@grep -aE "^hello world.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 5 exit status: 0x00000000" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^\[abcd x y!\].?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^p \*CAT q.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "*CAT, *BCAT and *TCAT need a value on each side." $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 6 exit status: 0x00000004" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^<OPEN>.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^400x.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^first4.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "%SST is outside the variable's value." $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 7 exit status: 0x00000004" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^<ab c>.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^len8.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^ab cx.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^five.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Usage: %LEN(&name) or %TRIM(&name)" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 8 exit status: 0x00000004" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^p3.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^nozz.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Usage: %SCAN('text' &name) or %SCAN(&pattern &name)" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 9 exit status: 0x00000004" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^who=STUDENT job=10.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "USER() needs a declared variable." $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 10 exit status: 0x00000004" $(BUILD)/qemu-script-numbers.log
	@! grep -aF "Completion message not saved" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^m-42.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^d-8.?$$" $(BUILD)/qemu-script-numbers.log
	@! grep -aE "^never3.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 11 exit status: 0x00000004" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Division by zero." $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 12 exit status: 0x00000004" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^f0.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^f1.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aE "^flag=1.?$$" $(BUILD)/qemu-script-numbers.log
	@grep -aF "A *LGL value must be '0', '1' or a condition." $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 13 exit status: 0x00000004" $(BUILD)/qemu-script-numbers.log
	@grep -aF "Job 10 (DEMO/RJ) completed, exit status 0x00000004." $(BUILD)/qemu-script-numbers.log
	@! grep -aF "Job 1 (DEMO/N) completed" $(BUILD)/qemu-script-numbers.log

# Upgrade path: build the kernel from a pinned earlier commit (profile table
# v2, queue v1/v2, single legacy job log), use it to enroll a profile, run one
# job and leave one queued, then boot the current kernel on the same disk.
# The pinned commit must stay reachable in this repository's history.
LEGACY_COMMIT ?= 1be8cc9
LEGACY_DIR = $(BUILD)/legacy-$(LEGACY_COMMIT)
LEGACY_KERNEL = $(LEGACY_DIR)/build/open400i.elf

$(LEGACY_KERNEL):
	@mkdir -p $(LEGACY_DIR)
	@git archive $(LEGACY_COMMIT) | tar -x -C $(LEGACY_DIR)
	@$(MAKE) --no-print-directory -C $(LEGACY_DIR) build/open400i.elf

check-format-migration: $(TARGET) $(OBJECT_WRITER) $(LEGACY_KERNEL)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-migration-test.img \
		--program writer=$(OBJECT_WRITER)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-migration-old.log \
		--timeout 120 --choices '1,learnme,learnme,SBMJOB writer,SBMJOB writer,RUNJOB,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-migration-test.img) -kernel $(LEGACY_KERNEL)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-migration-new.log \
		--timeout 150 --choices 'nobody,student,learnme,WRKJOBQ,DSPJOB,WRKUSRPRF,HLDJOB 2,RLSJOB 2,RUNJOB,WRKJOBH,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-migration-test.img) -kernel $(TARGET)
	@grep -aF "Profiles migrated; SECADM administrator added" $(BUILD)/qemu-migration-new.log
	@grep -aF "Invalid profile." $(BUILD)/qemu-migration-new.log
	@grep -aF "Profile selected: STUDENT" $(BUILD)/qemu-migration-new.log
	@grep -aF "  2 writer READY" $(BUILD)/qemu-migration-new.log
	@grep -aF "Last completed job: 1 Program: writer Exit status: 0x00000000" $(BUILD)/qemu-migration-new.log
	@grep -aE "^  SECADM +100 +1 +SECADM +ENABLED +NOT SET" $(BUILD)/qemu-migration-new.log
	@grep -aF "Job 2 held." $(BUILD)/qemu-migration-new.log
	@grep -aF "Job 2 exit status: 0x00000000" $(BUILD)/qemu-migration-new.log
	@grep -aF "2 writer status=0x00000000" $(BUILD)/qemu-migration-new.log

# Job status index v1 -> v2: a test-only kernel build that still writes the
# v1 index (no finish times) runs five jobs; the current kernel then lists
# them (the one older than the retained logs without a time), adds a job,
# and rewrites the index as v2.
JIDX_V1_DIR = $(BUILD)/jobidx-v1
JIDX_V1_KERNEL = $(JIDX_V1_DIR)/open400i.elf

$(JIDX_V1_DIR)/kernel.o: kernel/kernel.c include/open400i.h include/open400i_abi.h | $(BUILD)
	@mkdir -p $(JIDX_V1_DIR)
	$(CC) $(CFLAGS) -DOPEN400I_JOBIDX_WRITE_V1 -c $< -o $@

$(JIDX_V1_KERNEL): $(filter-out $(BUILD)/kernel.o,$(OBJECTS)) $(JIDX_V1_DIR)/kernel.o linker.ld
	$(LD) $(LDFLAGS) -o $@ $(filter-out $(BUILD)/kernel.o,$(OBJECTS)) $(JIDX_V1_DIR)/kernel.o

check-jobidx-upgrade: $(TARGET) $(JIDX_V1_KERNEL) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-jobidx-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-jobidx-old.log \
		--timeout 120 --choices '1,learnme,learnme,CALL sample,CALL sample,CALL sample,CALL sample,CALL sample,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-jobidx-test.img) -kernel $(JIDX_V1_KERNEL)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-jobidx-new.log \
		--timeout 120 --choices '1,learnme,WRKJOBH,DSPJOB 1,CALL sample,WRKJOBH,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-jobidx-test.img) -kernel $(TARGET)
	@test "$$(grep -acE '^  1 sample status=0x00000000.?$$' $(BUILD)/qemu-jobidx-new.log)" -eq 2
	@test "$$(grep -acE '^  2 sample status=0x00000000.?$$' $(BUILD)/qemu-jobidx-new.log)" -eq 1
	@grep -aE "^  2 sample status=0x00000000 $(CLOCK_RE).?$$" $(BUILD)/qemu-jobidx-new.log
	@grep -aE "^  6 sample status=0x00000000 $(CLOCK_RE).?$$" $(BUILD)/qemu-jobidx-new.log
	@grep -aF "Job 1 Program: sample Exit status: 0x00000000" $(BUILD)/qemu-jobidx-new.log
	@! grep -aF "Job status index not updated." $(BUILD)/qemu-jobidx-new.log

# Security audit log (SYSTEM/AUDIT): sign-ons, bad passwords, password
# changes, profile administration, CHGTIMLMT and SIGNOFF are recorded across
# four boots; DSPAUDLOG is administrator-only; the 64-entry ring drops the
# oldest entries once full. A fifth boot, after a backup/damage/restore round
# trip, sees a damaged log replaced by one starting with LOG-RESET.
AUDIT_ROW = ^  [0-9 ]{5} $(CLOCK_RE) 
check-audit-log: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-audit-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-audit-1.log \
		--timeout 120 --choices '3,adminpw1,adminpw1,CRTUSRPRF CLERK,clerkt01,clerkt01,CHGUSRPRF CLERK DISABLE,CHGUSRPRF CLERK ENABLE,CHGTIMLMT 5,DSPAUDLOG,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-audit-test.img) -kernel $(TARGET)
	@grep -aF "Audit log: 6 of 64 entries kept; next sequence 7." $(BUILD)/qemu-audit-1.log
	@grep -aE "$(AUDIT_ROW)SECADM    PASSWORD-SET  -         0.?$$" $(BUILD)/qemu-audit-1.log
	@grep -aE "$(AUDIT_ROW)SECADM    SIGNON        -         0.?$$" $(BUILD)/qemu-audit-1.log
	@grep -aE "$(AUDIT_ROW)SECADM    CRTUSRPRF     CLERK     3000.?$$" $(BUILD)/qemu-audit-1.log
	@grep -aE "$(AUDIT_ROW)SECADM    DISABLE       CLERK     3000.?$$" $(BUILD)/qemu-audit-1.log
	@grep -aE "$(AUDIT_ROW)SECADM    ENABLE        CLERK     3000.?$$" $(BUILD)/qemu-audit-1.log
	@grep -aE "$(AUDIT_ROW)SECADM    CHGTIMLMT     -         5.?$$" $(BUILD)/qemu-audit-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-audit-2.log \
		--timeout 120 --choices '1,learnme,learnme,DSPAUDLOG,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-audit-test.img) -kernel $(TARGET)
	@grep -aF "Not authorized: security administrator required." $(BUILD)/qemu-audit-2.log
	@! grep -aF "Audit log:" $(BUILD)/qemu-audit-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-audit-3.log \
		--timeout 120 --choices '4,wrongpw1,4,clerkt01,clerkown,clerkown,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-audit-test.img) -kernel $(TARGET)
	@grep -aF "Invalid password." $(BUILD)/qemu-audit-3.log
	@grep -aF "Password changed." $(BUILD)/qemu-audit-3.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-audit-4.log \
		--timeout 180 --choices '3,adminpw1,DLTUSRPRF CLERK,DSPAUDLOG,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,CHGTIMLMT 3,DSPAUDLOG 3,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-audit-test.img) -kernel $(TARGET)
	@grep -aF "Audit log: 16 of 64 entries kept; next sequence 17." $(BUILD)/qemu-audit-4.log
	@grep -aE "$(AUDIT_ROW)SECADM    SIGNOFF       -         0.?$$" $(BUILD)/qemu-audit-4.log
	@grep -aE "$(AUDIT_ROW)STUDENT   PASSWORD-SET  -         0.?$$" $(BUILD)/qemu-audit-4.log
	@grep -aE "$(AUDIT_ROW)STUDENT   SIGNOFF       -         0.?$$" $(BUILD)/qemu-audit-4.log
	@grep -aE "$(AUDIT_ROW)-         BAD-PASSWORD  CLERK     3000.?$$" $(BUILD)/qemu-audit-4.log
	@grep -aE "$(AUDIT_ROW)CLERK     PASSWORD-SET  -         0.?$$" $(BUILD)/qemu-audit-4.log
	@grep -aE "$(AUDIT_ROW)CLERK     SIGNON        -         0.?$$" $(BUILD)/qemu-audit-4.log
	@grep -aE "^  14    $(CLOCK_RE) CLERK     SIGNOFF       -         0.?$$" $(BUILD)/qemu-audit-4.log
	@grep -aE "^  16    $(CLOCK_RE) SECADM    DLTUSRPRF     CLERK     3000.?$$" $(BUILD)/qemu-audit-4.log
	@grep -aF "Audit log: 64 of 64 entries kept; next sequence 67." $(BUILD)/qemu-audit-4.log
	@grep -aE "^  64    $(CLOCK_RE) SECADM    CHGTIMLMT     -         3.?$$" $(BUILD)/qemu-audit-4.log
	@grep -aE "^  66    $(CLOCK_RE) SECADM    CHGTIMLMT     -         3.?$$" $(BUILD)/qemu-audit-4.log
	@! grep -aE "^  63    $(CLOCK_RE) " $(BUILD)/qemu-audit-4.log
	@python3 tools/object_backup.py save $(BUILD)/qemu-audit-test.img $(BUILD)/qemu-audit-backup.json
	@python3 tools/damage_backup_object.py $(BUILD)/qemu-audit-backup.json SYSTEM/AUDIT
	@python3 tools/object_backup.py restore $(BUILD)/qemu-audit-test.img $(BUILD)/qemu-audit-backup.json
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-audit-5.log \
		--timeout 120 --choices '3,adminpw1,DSPAUDLOG,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-audit-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Audit log damaged; starting a new one.' $(BUILD)/qemu-audit-5.log)" -eq 1
	@grep -aF "Audit log: 2 of 64 entries kept; next sequence 3." $(BUILD)/qemu-audit-5.log
	@grep -aE "^  1     $(CLOCK_RE) -         LOG-RESET     -         0.?$$" $(BUILD)/qemu-audit-5.log
	@grep -aE "^  2     $(CLOCK_RE) SECADM    SIGNON        -         0.?$$" $(BUILD)/qemu-audit-5.log

# Administrator recovery: booting with -append open400.recover=secadm makes
# SECADM an enabled administrator with no password. A deleted SECADM is
# re-created under a new user ID; an existing one keeps its password history.
check-admin-recovery: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-recover-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-recover-1.log \
		--timeout 120 --choices '3,adminpw1,adminpw1,CRTUSRPRF OPS SECADM,opspw001,opspw001,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-recover-test.img) -kernel $(TARGET)
	@grep -aF "Profile OPS created with user ID 3000." $(BUILD)/qemu-recover-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-recover-2.log \
		--timeout 120 --choices '4,opspw001,opspw002,opspw002,DLTUSRPRF SECADM,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-recover-test.img) -kernel $(TARGET)
	@grep -aF "Profile deleted; user ID 100 is retired." $(BUILD)/qemu-recover-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-recover-3.log \
		--timeout 120 --choices 'SECADM,adminpw1,adminpw1,WRKUSRPRF,DSPAUDLOG 3,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) -append open400.recover=secadm \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-recover-test.img) -kernel $(TARGET)
	@grep -aF "Recovery: SECADM is enabled with no password; the next sign-on sets it." $(BUILD)/qemu-recover-3.log
	@grep -aE "^  SECADM +3001 +1 +SECADM +ENABLED +SET" $(BUILD)/qemu-recover-3.log
	@grep -aE "^  [0-9 ]{5} $(CLOCK_RE) -         RECOVERY      SECADM    1.?$$" $(BUILD)/qemu-recover-3.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-recover-4.log \
		--timeout 120 --choices 'SECADM,adminpw1,adminpw1,adminpw3,adminpw3,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) -append open400.recover=secadm \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-recover-test.img) -kernel $(TARGET)
	@grep -aF "Recovery: SECADM is enabled with no password; the next sign-on sets it." $(BUILD)/qemu-recover-4.log
	@grep -aF "New password matches one of the last 3; choose another." $(BUILD)/qemu-recover-4.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-recover-5.log \
		--timeout 120 --choices 'SECADM,adminpw3,DSPAUDLOG 5,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-recover-test.img) -kernel $(TARGET)
	@! grep -aF "Recovery:" $(BUILD)/qemu-recover-5.log
	@! grep -aF "Invalid password." $(BUILD)/qemu-recover-5.log
	@grep -aE "^  [0-9 ]{5} $(CLOCK_RE) -         RECOVERY      SECADM    0.?$$" $(BUILD)/qemu-recover-5.log

# Object authority commands: GRTOBJAUT/RVKOBJAUT/DSPOBJAUT. STUDENT and GUEST
# share group 10, so *GROUP *CHANGE lets GUEST replace and extend STUDENT's
# object but not delete it, change its authority, or create new objects in
# STUDENT's library; OTHER (group 20) gets nothing; *PUBLIC *USE is read-only.
check-object-authority: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-objaut-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-1.log \
		--timeout 120 --choices '1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/NOTE hello,GRTOBJAUT DEMO/NOTE *GROUP *CHANGE,DSPOBJAUT DEMO/NOTE,CRTOBJ DEMO/PUB public text,GRTOBJAUT DEMO/PUB *PUBLIC,GRTOBJAUT DEMO/PUB *PUBLIC *CHANGE,GRTOBJAUT DEMO/PUB *ALL,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Authority granted.' $(BUILD)/qemu-objaut-1.log)" -eq 2
	@grep -aE "^  Owner:   STUDENT.?$$" $(BUILD)/qemu-objaut-1.log
	@grep -aE "^  Group:   10.?$$" $(BUILD)/qemu-objaut-1.log
	@grep -aE "^  \*PUBLIC  \*EXCLUDE.?$$" $(BUILD)/qemu-objaut-1.log
	@grep -aE "^  \*GROUP   \*CHANGE.?$$" $(BUILD)/qemu-objaut-1.log
	@grep -aF "*PUBLIC *CHANGE is not supported; use *GROUP *CHANGE." $(BUILD)/qemu-objaut-1.log
	@grep -aF "Usage: GRTOBJAUT library/name *PUBLIC|*GROUP|profile [*USE|*CHANGE]" $(BUILD)/qemu-objaut-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-2.log \
		--timeout 120 --choices '2,guestpw1,guestpw1,CRTOBJ DEMO/NOTE from guest,ADDLINE DEMO/NOTE line2,DSPOBJ DEMO/NOTE,CRTOBJ DEMO/NEW x,DLTOBJ DEMO/NOTE,GRTOBJAUT DEMO/NOTE *PUBLIC,DSPOBJ DEMO/PUB,CRTOBJ DEMO/PUB x,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@grep -aF "Object created or replaced." $(BUILD)/qemu-objaut-2.log
	@grep -aE "^from guest.?$$" $(BUILD)/qemu-objaut-2.log
	@grep -aE "^line2.?$$" $(BUILD)/qemu-objaut-2.log
	@grep -aF "Library not found or access denied." $(BUILD)/qemu-objaut-2.log
	@grep -aF "Not authorized: only the owner or a security administrator can delete it." $(BUILD)/qemu-objaut-2.log
	@grep -aF "Not authorized: only the owner or a security administrator can change authority." $(BUILD)/qemu-objaut-2.log
	@grep -aE "^public text.?$$" $(BUILD)/qemu-objaut-2.log
	@grep -aF "Object creation failed." $(BUILD)/qemu-objaut-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-3.log \
		--timeout 120 --choices '3,adminpw1,adminpw1,CRTUSRPRF OTHER GROUP 20,otherpw1,otherpw1,RVKOBJAUT DEMO/PUB *PUBLIC,GRTOBJAUT DEMO/PUB *GROUP,DSPOBJAUT DEMO/PUB,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@grep -aF "Authority revoked." $(BUILD)/qemu-objaut-3.log
	@grep -aE "^  \*GROUP   \*USE.?$$" $(BUILD)/qemu-objaut-3.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-4.log \
		--timeout 120 --choices '4,otherpw1,otherpw2,otherpw2,CRTOBJ DEMO/NOTE hack,DSPOBJ DEMO/PUB,DSPOBJAUT DEMO/NOTE,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@grep -aF "Object creation failed." $(BUILD)/qemu-objaut-4.log
	@grep -aF "Object read failed or access denied." $(BUILD)/qemu-objaut-4.log
	@grep -aF "Object not found or access denied." $(BUILD)/qemu-objaut-4.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-5.log \
		--timeout 120 --choices '1,learnme,DSPOBJ DEMO/NOTE,RVKOBJAUT DEMO/NOTE *GROUP,DSPOBJAUT DEMO/NOTE,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@grep -aE "^from guest.?$$" $(BUILD)/qemu-objaut-5.log
	@grep -aE "^  \*GROUP   \*EXCLUDE.?$$" $(BUILD)/qemu-objaut-5.log
	@# Private authorities (2026-12-06): STUDENT grants OTHER *USE and *CHANGE.
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-6.log \
		--timeout 120 --choices '1,learnme,CRTOBJ DEMO/PRV secret,GRTOBJAUT DEMO/PRV other,GRTOBJAUT DEMO/PRV NOBODY,GRTOBJAUT DEMO/PRV STUDENT,CRTOBJ DEMO/RW rw,GRTOBJAUT DEMO/RW OTHER *CHANGE,DSPOBJAUT DEMO/RW,RVKOBJAUT DEMO/PRV GUEST,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Authority granted.' $(BUILD)/qemu-objaut-6.log)" -eq 2
	@grep -aF "Profile not found." $(BUILD)/qemu-objaut-6.log
	@grep -aF "The owner always has full authority." $(BUILD)/qemu-objaut-6.log
	@grep -aE "^  OTHER    \*CHANGE \(private\).?$$" $(BUILD)/qemu-objaut-6.log
	@grep -aF "That profile has no private authority to the object." $(BUILD)/qemu-objaut-6.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-7.log \
		--timeout 120 --choices '4,otherpw2,DSPOBJ DEMO/PRV,CRTOBJ DEMO/PRV x,CRTOBJ DEMO/RW changed,DSPOBJ DEMO/RW,DLTOBJ DEMO/RW,GRTOBJAUT DEMO/RW *PUBLIC,WRKOBJ,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@grep -aE "^secret.?$$" $(BUILD)/qemu-objaut-7.log
	@grep -aF "Object creation failed." $(BUILD)/qemu-objaut-7.log
	@grep -aF "Object created or replaced." $(BUILD)/qemu-objaut-7.log
	@grep -aE "^changed.?$$" $(BUILD)/qemu-objaut-7.log
	@grep -aF "Not authorized: only the owner or a security administrator can delete it." $(BUILD)/qemu-objaut-7.log
	@grep -aF "Not authorized: only the owner or a security administrator can change authority." $(BUILD)/qemu-objaut-7.log
	@grep -aE "^  DEMO/PRV +STUDENT" $(BUILD)/qemu-objaut-7.log
	@grep -aE "^  DEMO/RW +STUDENT" $(BUILD)/qemu-objaut-7.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-8.log \
		--timeout 120 --choices '2,guestpw1,DSPOBJ DEMO/PRV,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-8b.log \
		--timeout 120 --choices '1,learnme,RVKOBJAUT DEMO/RW OTHER,DLTOBJ DEMO/PRV,CRTOBJ DEMO/PRV again,GRTOBJAUT DEMO/PRV OTHER *USE,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@grep -aF "Object read failed or access denied." $(BUILD)/qemu-objaut-8.log
	@grep -aF "Authority revoked." $(BUILD)/qemu-objaut-8b.log
	@grep -aF "Authority granted." $(BUILD)/qemu-objaut-8b.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-9.log \
		--timeout 120 --choices '4,otherpw2,DSPOBJ DEMO/RW,DSPOBJ DEMO/PRV,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@# Authorization lists (2026-12-06): STUDENT's list STAFF secures DEMO/AL.
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-10.log \
		--timeout 120 --choices '1,learnme,CRTAUTL STAFF,CRTAUTL staff,CRTAUTL 9BAD,ADDAUTLE STAFF other,ADDAUTLE STAFF GUEST *CHANGE,ADDAUTLE STAFF NOBODY,CRTOBJ DEMO/AL listed,GRTOBJAUT DEMO/AL AUTL(NONE),GRTOBJAUT DEMO/AL AUTL(STAFF),DSPOBJAUT DEMO/AL,DSPAUTL STAFF,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@grep -aF "Authorization list created." $(BUILD)/qemu-objaut-10.log
	@grep -aF "An authorization list with that name exists." $(BUILD)/qemu-objaut-10.log
	@grep -aF "Usage: CRTAUTL name" $(BUILD)/qemu-objaut-10.log
	@test "$$(grep -acF 'Entry added or changed.' $(BUILD)/qemu-objaut-10.log)" -eq 2
	@grep -aF "Profile not found." $(BUILD)/qemu-objaut-10.log
	@grep -aF "Authorization list not found." $(BUILD)/qemu-objaut-10.log
	@grep -aF "Object secured by the authorization list." $(BUILD)/qemu-objaut-10.log
	@grep -aE "^  Authorization list: STAFF.?$$" $(BUILD)/qemu-objaut-10.log
	@grep -aF "Authorization list STAFF, owner STUDENT, 2 entries" $(BUILD)/qemu-objaut-10.log
	@grep -aE "^  OTHER +\*USE.?$$" $(BUILD)/qemu-objaut-10.log
	@grep -aE "^  GUEST +\*CHANGE.?$$" $(BUILD)/qemu-objaut-10.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-11.log \
		--timeout 120 --choices '4,otherpw2,DSPOBJ DEMO/AL,CRTOBJ DEMO/AL x,DLTAUTL STAFF,ADDAUTLE STAFF OTHER *CHANGE,RVKOBJAUT DEMO/AL AUTL,DSPAUTL,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@grep -aE "^listed.?$$" $(BUILD)/qemu-objaut-11.log
	@grep -aF "Object creation failed." $(BUILD)/qemu-objaut-11.log
	@test "$$(grep -acF "Not authorized: only the list's owner or a security administrator can change it." $(BUILD)/qemu-objaut-11.log)" -eq 2
	@grep -aF "Not authorized: only the owner or a security administrator can change authority." $(BUILD)/qemu-objaut-11.log
	@grep -aF "Authorization list STAFF, owner STUDENT, 2 entries" $(BUILD)/qemu-objaut-11.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-12.log \
		--timeout 120 --choices '1,learnme,DLTAUTL STAFF,RMVAUTLE STAFF OTHER,RMVAUTLE STAFF OTHER,RVKOBJAUT DEMO/AL AUTL,RVKOBJAUT DEMO/AL AUTL,DLTAUTL STAFF,DSPAUTL STAFF,CRTAUTL KEEP,ADDAUTLE KEEP OTHER,GRTOBJAUT DEMO/AL AUTL(KEEP),SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@grep -aF "The list still secures objects; release them first (RVKOBJAUT object AUTL)." $(BUILD)/qemu-objaut-12.log
	@grep -aF "Entry removed." $(BUILD)/qemu-objaut-12.log
	@grep -aF "That profile is not on the list." $(BUILD)/qemu-objaut-12.log
	@grep -aF "Object released from its authorization list." $(BUILD)/qemu-objaut-12.log
	@grep -aF "The object is not secured by a list." $(BUILD)/qemu-objaut-12.log
	@grep -aF "Authorization list deleted." $(BUILD)/qemu-objaut-12.log
	@grep -aF "Authorization list not found." $(BUILD)/qemu-objaut-12.log
	@grep -aF "Object secured by the authorization list." $(BUILD)/qemu-objaut-12.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-objaut-9b.log \
		--timeout 120 --choices '3,adminpw1,DSPOBJAUT DEMO/PRV,DLTUSRPRF OTHER,DSPOBJAUT DEMO/PRV,DSPAUTL KEEP,DSPAUDLOG,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-objaut-test.img) -kernel $(TARGET)
	@grep -aF "Object read failed or access denied." $(BUILD)/qemu-objaut-9.log
	@grep -aE "^again.?$$" $(BUILD)/qemu-objaut-9.log
	@test "$$(grep -acE '^  OTHER    \*USE \(private\).?$$' $(BUILD)/qemu-objaut-9b.log)" -eq 1
	@grep -aF "Profile deleted; user ID" $(BUILD)/qemu-objaut-9b.log
	@grep -aE "STUDENT +GRTPRVAUT +OTHER +2" $(BUILD)/qemu-objaut-9b.log
	@grep -aE "STUDENT +RVKPRVAUT +OTHER +0" $(BUILD)/qemu-objaut-9b.log
	@grep -aE "STUDENT +GRTPRVAUT +OTHER +1" $(BUILD)/qemu-objaut-9b.log
	@grep -aF "Authorization list KEEP, owner STUDENT, 0 entries" $(BUILD)/qemu-objaut-9b.log
	@grep -aE "STUDENT +CRTAUTL +STAFF +0" $(BUILD)/qemu-objaut-9b.log
	@grep -aE "STUDENT +ADDAUTLE +GUEST +2" $(BUILD)/qemu-objaut-9b.log
	@grep -aE "STUDENT +RMVAUTLE +OTHER +0" $(BUILD)/qemu-objaut-9b.log
	@grep -aE "STUDENT +SECAUTL +STAFF +1" $(BUILD)/qemu-objaut-9b.log
	@grep -aE "STUDENT +SECAUTL +STAFF +0" $(BUILD)/qemu-objaut-9b.log
	@grep -aE "STUDENT +DLTAUTL +STAFF +0" $(BUILD)/qemu-objaut-9b.log

# Record files: CRTPF/ADDRCD/CHGRCD/DLTRCD/DSPPFM/CLRPFM at the console, a
# script reading records with RTVRCD until MONMSG EXEC(LEAVE), group *CHANGE
# letting GUEST add a record, persistence, a damaged file refused, a program
# reading the file, and a keyed file (unique keys, key order, RTVRCD KEY()).
check-record-file: $(TARGET) $(RECORD_READER) $(RECORD_IO) $(RECORD_FIELDS)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-pf-test.img \
		--program recread=$(RECORD_READER) --program recio=$(RECORD_IO) --program recfld=$(RECORD_FIELDS)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pf-1.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTPF DEMO/CUST RCDLEN(12),ADDRCD DEMO/CUST alice,ADDRCD DEMO/CUST bob smith,ADDRCD DEMO/CUST carol,ADDRCD DEMO/CUST this is far too long,CHGRCD DEMO/CUST 2 bob jones,DLTRCD DEMO/CUST 3,DLTRCD DEMO/CUST 9,DSPPFM DEMO/CUST,CRTPF DEMO/CUST RCDLEN(5),CRTPF DEMO/BAD RCDLEN(200),DSPPFM DEMO/NOPE,CRTOBJ DEMO/READ DCL VAR(&N) TYPE(*DEC) LEN(2) VALUE(1);DCL VAR(&R) LEN(12);DOWHILE COND(&N *LT 10),ADDLINE DEMO/READ RTVRCD FILE(DEMO/CUST) RRN(&N) VAR(&R);MONMSG EXEC(LEAVE);SNDMSG rec&N=&R,ADDLINE DEMO/READ CHGVAR VAR(&N) VALUE(&N + 1);ENDDO;SNDMSG stopped-at-&N,SBMJOB SCRIPT DEMO/READ,RUNJOB,GRTOBJAUT DEMO/CUST *GROUP *CHANGE,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pf-test.img) -kernel $(TARGET)
	@grep -aF "File created; room for 1258 records." $(BUILD)/qemu-pf-1.log
	@grep -aF "Record 3 added." $(BUILD)/qemu-pf-1.log
	@grep -aF "Record is longer than RCDLEN(12)." $(BUILD)/qemu-pf-1.log
	@grep -aF "Record 2 changed." $(BUILD)/qemu-pf-1.log
	@grep -aF "Record 3 deleted." $(BUILD)/qemu-pf-1.log
	@grep -aF "Record 9 not found." $(BUILD)/qemu-pf-1.log
	@grep -aF "File DEMO/CUST: RCDLEN(12), 2 records, 1 deleted, room for 1255 more." $(BUILD)/qemu-pf-1.log
	@grep -aE "^  1     alice       \|.?$$" $(BUILD)/qemu-pf-1.log
	@grep -aE "^  2     bob jones   \|.?$$" $(BUILD)/qemu-pf-1.log
	@! grep -aE "^  3     carol" $(BUILD)/qemu-pf-1.log
	@grep -aF "An object with that name already exists." $(BUILD)/qemu-pf-1.log
	@grep -aF "Usage: CRTPF library/file RCDLEN(1-128)" $(BUILD)/qemu-pf-1.log
	@grep -aF "File not found." $(BUILD)/qemu-pf-1.log
	@grep -aE "^rec1=alice.?$$" $(BUILD)/qemu-pf-1.log
	@grep -aE "^rec2=bob jones.?$$" $(BUILD)/qemu-pf-1.log
	@grep -aE "^stopped-at-3.?$$" $(BUILD)/qemu-pf-1.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-pf-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pf-2.log \
		--timeout 120 --choices '2,guestpw1,guestpw1,ADDRCD DEMO/CUST dave,DSPPFM DEMO/CUST,CRTPF DEMO/G RCDLEN(5),SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pf-test.img) -kernel $(TARGET)
	@grep -aF "Record 4 added." $(BUILD)/qemu-pf-2.log
	@grep -aE "^  4     dave        \|.?$$" $(BUILD)/qemu-pf-2.log
	@grep -aF "Library not found or access denied." $(BUILD)/qemu-pf-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pf-3.log \
		--timeout 120 --choices '1,learnme,DSPPFM DEMO/CUST,CALL recread,CLRPFM DEMO/CUST,DSPPFM DEMO/CUST,CRTOBJ DEMO/CUST junk,DSPPFM DEMO/CUST,CRTPF DEMO/ITEM RCDLEN(20) KEYLEN(4),ADDRCD DEMO/ITEM B002 bolts,ADDRCD DEMO/ITEM A001 anvil,ADDRCD DEMO/ITEM B002 dup,CHGRCD DEMO/ITEM 2 B002 x,DSPPFM DEMO/ITEM,CRTPF DEMO/BADK RCDLEN(5) KEYLEN(6),CRTOBJ DEMO/LOOK DCL VAR(&R) LEN(20);RTVRCD FILE(DEMO/ITEM) KEY(A001) VAR(&R);SNDMSG got=&R,ADDLINE DEMO/LOOK RTVRCD FILE(DEMO/ITEM) KEY(Z999) VAR(&R);MONMSG EXEC(SNDMSG nokey),SBMJOB SCRIPT DEMO/LOOK,RUNJOB,CRTPF DEMO/PLAIN RCDLEN(5),CALL recio,DSPPFM DEMO/ITEM,CRTOBJ DEMO/WALK DCL VAR(&K) LEN(4);DCL VAR(&R) LEN(20);DCL VAR(&I) TYPE(*DEC) LEN(2),ADDLINE DEMO/WALK DOFOR VAR(&I) FROM(1) TO(9);RTVRCD FILE(DEMO/ITEM) KEYGT(&K) VAR(&R),ADDLINE DEMO/WALK MONMSG EXEC(LEAVE);SNDMSG walk=&R;CHGVAR VAR(&K) VALUE(%SST(&R 1 4));ENDDO,ADDLINE DEMO/WALK SNDMSG walked,SBMJOB SCRIPT DEMO/WALK,RUNJOB,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pf-test.img) -kernel $(TARGET)
	@grep -aE "^  4     dave        \|.?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^RRN 1: alice.?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^RRN 2: bob jones.?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^RRN 4: dave.?$$" $(BUILD)/qemu-pf-3.log
	@grep -aF "3 record(s) read by a program" $(BUILD)/qemu-pf-3.log
	@grep -aF "File cleared; 4 record slot(s) removed." $(BUILD)/qemu-pf-3.log
	@grep -aF "File DEMO/CUST: RCDLEN(12), 0 records, 0 deleted, room for 1258 more." $(BUILD)/qemu-pf-3.log
	@grep -aF "Not a record file, or the file is damaged." $(BUILD)/qemu-pf-3.log
	@test "$$(grep -acF 'Duplicate key; record 1 has it.' $(BUILD)/qemu-pf-3.log)" -eq 2
	@grep -aF "File DEMO/ITEM: RCDLEN(20) KEYLEN(4), 2 records, 0 deleted, room for 777 more." $(BUILD)/qemu-pf-3.log
	@grep -aE -A2 "^  RRN   DATA" $(BUILD)/qemu-pf-3.log | tr -d '\r' | grep -A1 "^  2     A001 anvil" | grep -q "^  1     B002 bolts"
	@grep -aF "Usage: CRTPF library/file RCDLEN(1-128) [KEYLEN(1-RCDLEN)]" $(BUILD)/qemu-pf-3.log
	@grep -aE "^got=A001 anvil.?$$" $(BUILD)/qemu-pf-3.log
	@grep -aF "Key not found." $(BUILD)/qemu-pf-3.log
	@grep -aE "^nokey.?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^key A001 \[A001 anvil\].?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^record 1 \[B002 bolts\].?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^key C003 \[C003 chain\].?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^duplicate A001: -17.?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^key on unkeyed file: -22.?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^next: RRN 2 \[A001 anvil\].?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^key order \(RRNs\): 213.?$$" $(BUILD)/qemu-pf-3.log
	@grep -aE "^update to a used key: -17.?$$" $(BUILD)/qemu-pf-3.log
	@grep -aF "Record I/O program OK" $(BUILD)/qemu-pf-3.log
	@grep -aF "File DEMO/ITEM: RCDLEN(20) KEYLEN(4), 2 records, 1 deleted, room for 776 more." $(BUILD)/qemu-pf-3.log
	@grep -aE "^  1     B002 bolts v2" $(BUILD)/qemu-pf-3.log
	@test "$$(grep -aE '^walk=' $(BUILD)/qemu-pf-3.log | tr -d '\r' | tr '\n' '|')" = "walk=A001 anvil|walk=B002 bolts v2|"
	@grep -aF "No higher key." $(BUILD)/qemu-pf-3.log
	@grep -aE "^walked.?$$" $(BUILD)/qemu-pf-3.log
	@# Field definitions (2026-12-06): CRTPF FIELDS(), DSPFFD, VALUES(), RTVRCD FIELD().
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pf-fields.log \
		--timeout 150 --choices '1,learnme,CRTPF DEMO/ITEMS FIELDS(ITEM:A6 QTY:S4 NOTE:A10) KEYFLD(item),CRTPF DEMO/BADF FIELDS(X:A10 Y:S12),CRTPF DEMO/BADF FIELDS(X:A6) RCDLEN(6),DSPFFD DEMO/ITEMS,DSPFFD DEMO/ITEM,ADDRCD DEMO/ITEMS VALUES(BOLT 5 '\''hex head'\''),ADDRCD DEMO/ITEMS VALUES(NUT -12 x),ADDRCD DEMO/ITEMS NAIL  abcd,ADDRCD DEMO/ITEMS VALUES(PIN 12345 a),ADDRCD DEMO/ITEMS VALUES(PIN 1.5 a),ADDRCD DEMO/ITEMS VALUES(PIN 1),ADDRCD DEMO/ITEMS VALUES(BOLT 1 dup),ADDRCD DEMO/ITEM VALUES(a),CHGRCD DEMO/ITEMS 1 VALUES(BOLT 7 '\''hex head'\''),DSPPFM DEMO/ITEMS,CRTOBJ DEMO/FS DCL VAR(&Q) TYPE(*DEC) LEN(4);DCL VAR(&N) LEN(10);RTVRCD FILE(DEMO/ITEMS) KEY(NUT) FIELD(QTY) VAR(&Q);CHGVAR VAR(&Q) VALUE(&Q + 2);SNDMSG q=&Q,ADDLINE DEMO/FS RTVRCD FILE(DEMO/ITEMS) RRN(1) FIELD(note) VAR(&N);SNDMSG n=&N;RTVRCD FILE(DEMO/ITEMS) RRN(1) FIELD(ITEM) VAR(&Q);SNDMSG fs-never,CRTOBJ DEMO/FB DCL VAR(&N) LEN(10);RTVRCD FILE(DEMO/ITEMS) RRN(1) FIELD(BOGUS) VAR(&N);SNDMSG fb-never,SBMJOB SCRIPT DEMO/FS,SBMJOB SCRIPT DEMO/FB,RUNJOB *ALL,CALL recfld,DSPPFM DEMO/ITEMS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pf-test.img) -kernel $(TARGET)
	@grep -aF "File created; room for 777 records." $(BUILD)/qemu-pf-fields.log
	@test "$$(grep -acF 'Usage: CRTPF library/file FIELDS(name:An|Sn ...) [KEYFLD(name)]' $(BUILD)/qemu-pf-fields.log)" -eq 2
	@grep -aF "File DEMO/ITEMS: 3 field(s), RCDLEN(20)" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^  ITEM        A     6       1     yes.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^  QTY         S     4       7     .?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^  NOTE        A     10      11    .?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aF "File DEMO/ITEM has no field definitions; each record is RCDLEN(20) characters." $(BUILD)/qemu-pf-fields.log
	@grep -aF "Record 2 added." $(BUILD)/qemu-pf-fields.log
	@grep -aF "Field QTY must be a number: digits, optionally starting with -." $(BUILD)/qemu-pf-fields.log
	@grep -aF "Value for QTY does not fit in 4 positions." $(BUILD)/qemu-pf-fields.log
	@grep -aF "Value for QTY is not a whole number." $(BUILD)/qemu-pf-fields.log
	@grep -aF "VALUES() needs one value per field (3), in order." $(BUILD)/qemu-pf-fields.log
	@grep -aF "Duplicate key; record 1 has it." $(BUILD)/qemu-pf-fields.log
	@grep -aF "VALUES() needs a file with fields (CRTPF ... FIELDS())." $(BUILD)/qemu-pf-fields.log
	@grep -aF "Record 1 changed." $(BUILD)/qemu-pf-fields.log
	@grep -aE "^  1     BOLT  0007hex head  \|.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^  2     NUT   -012x         \|.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^q=-10.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^n=hex head.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aF "Value is not a whole number, as a *DEC variable needs." $(BUILD)/qemu-pf-fields.log
	@grep -aF "No such field in the file." $(BUILD)/qemu-pf-fields.log
	@! grep -aE "^(fs|fb)-never" $(BUILD)/qemu-pf-fields.log
	@# MI call 20 and include/open400i_record.h (2026-12-06).
	@grep -aE "^field QTY S4 at 6.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^item BOLT qty 7 note hex head.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^item NUT qty -12 note x.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^qty now: 18.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^bad number: -22.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^cr kept: 1.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^record fields OK.?$$" $(BUILD)/qemu-pf-fields.log
	@grep -aE "^  2     NUT   0018by mi     \|.?$$" $(BUILD)/qemu-pf-fields.log

# Host-side backup and restore of the object store (tools/object_backup.py):
# save after building objects, damage them, restore, and check that data,
# authority and the STUDENT password came back; then restore the same
# backup into a freshly seeded disk and sign on there.
check-backup-restore: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-backup-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-backup-1.log \
		--timeout 120 --choices '1,learnme,learnme,CRTLIB DEMO,CRTPF DEMO/CUST RCDLEN(10),ADDRCD DEMO/CUST alice,ADDRCD DEMO/CUST bob,CRTOBJ DEMO/NOTE keep me,GRTOBJAUT DEMO/NOTE *PUBLIC,CRTOBJ DEMO/MK DCL VAR(&I) TYPE(*DEC) LEN(3);DOFOR VAR(&I) FROM(1) TO(80),ADDLINE DEMO/MK ADDLINE DEMO/BIG row &I xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,ADDLINE DEMO/MK ENDDO,SBMJOB SCRIPT DEMO/MK,RUNJOB,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-backup-test.img) -kernel $(TARGET)
	@python3 tools/object_backup.py save $(BUILD)/qemu-backup-test.img $(BUILD)/qemu-backup.json
	@python3 tools/object_backup.py list $(BUILD)/qemu-backup.json | grep -E "^DEMO/NOTE +owner=1000 +group=10 +flags=1 +bytes=7$$"
	@# 16 KiB objects (2026-12-06): an object over the old 4 KiB limit survives save and restore.
	@! grep -aF "Object would exceed" $(BUILD)/qemu-backup-1.log
	@python3 tools/object_backup.py list $(BUILD)/qemu-backup.json | grep -E "^DEMO/BIG +owner=1000 +group=10 +flags=0 +bytes=5[0-9]{3}$$"
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-backup-2.log \
		--timeout 120 --choices '1,learnme,DLTOBJ DEMO/NOTE,DLTOBJ DEMO/BIG,CLRPFM DEMO/CUST,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-backup-test.img) -kernel $(TARGET)
	@grep -aF "Object deleted." $(BUILD)/qemu-backup-2.log
	@python3 tools/object_backup.py restore $(BUILD)/qemu-backup-test.img $(BUILD)/qemu-backup.json
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-backup-3.log \
		--timeout 120 --choices '1,learnme,DSPOBJ DEMO/NOTE,DSPPFM DEMO/CUST,DSPOBJAUT DEMO/NOTE,DSPOBJ DEMO/BIG,DSPSYSSTS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-backup-test.img) -kernel $(TARGET)
	@! grep -aF "Incomplete object tail ignored" $(BUILD)/qemu-backup-3.log
	@! grep -aF "Set password" $(BUILD)/qemu-backup-3.log
	@grep -aE "^keep me.?$$" $(BUILD)/qemu-backup-3.log
	@grep -aE "^  2     bob       \|.?$$" $(BUILD)/qemu-backup-3.log
	@grep -aE "^  \*PUBLIC  \*USE.?$$" $(BUILD)/qemu-backup-3.log
	@grep -aE "^row 1 xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx.?$$" $(BUILD)/qemu-backup-3.log
	@grep -aE "^row 80 xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx.?$$" $(BUILD)/qemu-backup-3.log
	@# Multi-block disk reads (2026-12-06): the 5 KB value needs 11 sectors
	@# in 2 commands, so reads move more sectors than commands.
	@grep -aE "^row 40 xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx.?$$" $(BUILD)/qemu-backup-3.log
	@python3 -c 'import re,sys; t=open(sys.argv[1],errors="replace").read(); m=re.search(r"Disk reads: (\d+) commands, (\d+) sectors", t); print(m.group(0)); sys.exit(0 if int(m.group(2)) > int(m.group(1)) > 0 else 1)' $(BUILD)/qemu-backup-3.log
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-backup-fresh.img --program sample=$(USER_SAMPLE)
	@python3 tools/object_backup.py restore $(BUILD)/qemu-backup-fresh.img $(BUILD)/qemu-backup.json
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-backup-4.log \
		--timeout 120 --choices '1,learnme,DSPPFM DEMO/CUST,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-backup-fresh.img) -kernel $(TARGET)
	@! grep -aF "Invalid password." $(BUILD)/qemu-backup-4.log
	@grep -aE "^  1     alice     \|.?$$" $(BUILD)/qemu-backup-4.log

# Password rules: a password may not be the profile name (any case), and an
# owner's change must differ from the current password. Checked at first
# sign-on, CHGPWD, CRTUSRPRF, and CHGUSRPRF RESETPWD.
# Boots 5-6: CHGPWDRULE MINLEN/DIGIT, enforced on CHGPWD, audited, kept
# across boots, and refused to non-administrators.
check-password-rules: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-pwrules-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pwrules-1.log \
		--timeout 120 --choices '2,guest,guest,GUEST,GUEST,guestpw1,guestpw1,CHGPWD,guestpw1,guestpw1,guestpw1,guestpw2,guestpw2,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pwrules-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Password must not be the profile name.' $(BUILD)/qemu-pwrules-1.log)" -eq 2
	@grep -aF "New password must differ from the current one." $(BUILD)/qemu-pwrules-1.log
	@grep -aF "Password changed." $(BUILD)/qemu-pwrules-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pwrules-2.log \
		--timeout 120 --choices '3,adminpw1,adminpw1,CRTUSRPRF CLERK,clerk,clerk,CHGUSRPRF GUEST RESETPWD,Guest,Guest,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pwrules-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Password must not be the profile name.' $(BUILD)/qemu-pwrules-2.log)" -eq 2
	@grep -aF "Profile not created." $(BUILD)/qemu-pwrules-2.log
	@grep -aF "Password not reset." $(BUILD)/qemu-pwrules-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pwrules-3.log \
		--timeout 120 --choices '2,guestpw2,WRKUSRPRF,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pwrules-test.img) -kernel $(TARGET)
	@grep -aF "Next new user ID: 3000" $(BUILD)/qemu-pwrules-3.log
	@! grep -aF "Invalid password." $(BUILD)/qemu-pwrules-3.log
	@! grep -aF "Password expired" $(BUILD)/qemu-pwrules-3.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pwrules-4.log \
		--timeout 150 --choices '2,guestpw2,CHGPWD,guestpw2,guestpw1,guestpw1,guestpw3,guestpw3,CHGPWD,guestpw3,guestpw2,guestpw2,guestpw4,guestpw4,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pwrules-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'New password matches one of the last 3; choose another.' $(BUILD)/qemu-pwrules-4.log)" -eq 2
	@test "$$(grep -acF 'Password changed.' $(BUILD)/qemu-pwrules-4.log)" -eq 2
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pwrules-5.log \
		--timeout 150 --choices '3,adminpw1,DSPPWDRULE,CHGPWDRULE MINLEN(2),CHGPWDRULE,CHGPWDRULE MINLEN(8) DIGIT(*YES),CHGPWD,adminpw1,ab12,ab12,CHGPWD,adminpw1,adminpass,adminpass,CHGPWD,adminpw1,adminpw9,adminpw9,DSPAUDLOG 3,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pwrules-test.img) -kernel $(TARGET)
	@grep -aF "Password rules: at least 4 characters, no digit required, not the profile name, not one of the last 3, no expiry." $(BUILD)/qemu-pwrules-5.log
	@test "$$(grep -acF 'Usage: CHGPWDRULE [MINLEN(4-32)] [DIGIT(*YES|*NO)] [EXPDAYS(0-366)]' $(BUILD)/qemu-pwrules-5.log)" -eq 2
	@grep -aF "Password rules: at least 8 characters, a digit required, not the profile name, not one of the last 3, no expiry." $(BUILD)/qemu-pwrules-5.log
	@grep -aF "Password must be at least 8 characters." $(BUILD)/qemu-pwrules-5.log
	@grep -aF "Password must contain a digit." $(BUILD)/qemu-pwrules-5.log
	@test "$$(grep -acF 'Password changed.' $(BUILD)/qemu-pwrules-5.log)" -eq 1
	@grep -aE "SECADM +CHGPWDRULE +- +17" $(BUILD)/qemu-pwrules-5.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pwrules-6.log \
		--timeout 120 --choices '2,guestpw4,DSPPWDRULE,CHGPWDRULE MINLEN(4),SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pwrules-test.img) -kernel $(TARGET)
	@grep -aF "Password rules: at least 8 characters, a digit required, not the profile name, not one of the last 3, no expiry." $(BUILD)/qemu-pwrules-6.log
	@grep -aF "Not authorized: security administrator required." $(BUILD)/qemu-pwrules-6.log
	@! grep -aF "System settings damaged" $(BUILD)/qemu-pwrules-6.log

# Password expiry: CHGPWDRULE EXPDAYS(30) with the guest clock moved by
# -rtc base. A password set on 2026-01-01 is accepted on 01-20 and must be
# replaced on 02-05 (35 days old); the replacement is then accepted.
# DSPUSRPRF shows the password date and days left.
PWEXP_RUN = python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pwexp-$(1).log \
	--timeout 120 --choices '$(2)' -- $(QEMU) $(QEMU_ARGS) -rtc base=$(3) \
	$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pwexp-test.img) -kernel $(TARGET)

.PHONY: check-password-expiry
check-password-expiry: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-pwexp-test.img \
		--program sample=$(USER_SAMPLE)
	@$(call PWEXP_RUN,1,3$(COMMA)adminpw1$(COMMA)adminpw1$(COMMA)CHGPWDRULE EXPDAYS(400)$(COMMA)CHGPWDRULE EXPDAYS(30)$(COMMA)DSPPWDRULE$(COMMA)DSPUSRPRF STUDENT$(COMMA)DSPUSRPRF NOBODY$(COMMA)SIGNOFF,2026-01-01T09:00:00)
	@grep -aF "Usage: CHGPWDRULE [MINLEN(4-32)] [DIGIT(*YES|*NO)] [EXPDAYS(0-366)]" $(BUILD)/qemu-pwexp-1.log
	@test "$$(grep -acF 'not one of the last 3, expires after 30 days.' $(BUILD)/qemu-pwexp-1.log)" -eq 2
	@grep -aE "^Profile STUDENT:.?$$" $(BUILD)/qemu-pwexp-1.log
	@grep -aE "^  Password: not set.?$$" $(BUILD)/qemu-pwexp-1.log
	@grep -aF "Profile not found." $(BUILD)/qemu-pwexp-1.log
	@$(call PWEXP_RUN,2,1$(COMMA)learnme1$(COMMA)learnme1$(COMMA)SIGNOFF,2026-01-01T10:00:00)
	@$(call PWEXP_RUN,3,1$(COMMA)learnme1$(COMMA)DSPTIME$(COMMA)DSPUSRPRF$(COMMA)DSPUSRPRF SECADM$(COMMA)SIGNOFF,2026-01-20T10:00:00)
	@grep -aE "^Date and time: 2026-01-20 " $(BUILD)/qemu-pwexp-3.log
	@! grep -aF "Password expired" $(BUILD)/qemu-pwexp-3.log
	@grep -aE "^  User ID: 1000, group 10.?$$" $(BUILD)/qemu-pwexp-3.log
	@grep -aE "^  Password set on: 2026-01-01.?$$" $(BUILD)/qemu-pwexp-3.log
	@grep -aE "^  Password expires: in 11 day\(s\).?$$" $(BUILD)/qemu-pwexp-3.log
	@grep -aE "^  Objects owned: 0.?$$" $(BUILD)/qemu-pwexp-3.log
	@grep -aF "Not authorized: security administrator required." $(BUILD)/qemu-pwexp-3.log
	@$(call PWEXP_RUN,4,1$(COMMA)learnme1$(COMMA)learnme1$(COMMA)learnme1$(COMMA)learnme2$(COMMA)learnme2$(COMMA)DSPTIME$(COMMA)SIGNOFF,2026-02-05T10:00:00)
	@grep -aF "Your password is 35 days old; passwords expire after 30 days." $(BUILD)/qemu-pwexp-4.log
	@grep -aF "Password expired; choose a new password." $(BUILD)/qemu-pwexp-4.log
	@grep -aF "New password must differ from the current one." $(BUILD)/qemu-pwexp-4.log
	@grep -aF "Password changed." $(BUILD)/qemu-pwexp-4.log
	@grep -aE "^Date and time: 2026-02-05 " $(BUILD)/qemu-pwexp-4.log
	@$(call PWEXP_RUN,5,1$(COMMA)learnme2$(COMMA)DSPTIME$(COMMA)SIGNOFF,2026-02-05T11:00:00)
	@! grep -aF "Password expired" $(BUILD)/qemu-pwexp-5.log
	@grep -aE "^Date and time: 2026-02-05 " $(BUILD)/qemu-pwexp-5.log

# Data queues: create, send, display, a script that receives entries in
# order and monitors an empty queue, persistence, group *CHANGE access, and
# an MI program (apps/mi/dtaq_worker.c) using the data-queue syscalls and
# writing initialised .data, and the same program linked with text and data
# sharing a page, which the loader must refuse (code 0x109).
.PHONY: check-data-queue
check-data-queue: $(TARGET) $(DTAQ_WORKER) $(SHARED_PAGE_PROGRAM) $(DTAQ_KEYED)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-dtaq-test.img \
		--program dqwork=$(DTAQ_WORKER) --program dqold=$(SHARED_PAGE_PROGRAM) \
		--program dqkey=$(DTAQ_KEYED)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-dtaq-1.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTDTAQ DEMO/WORK MAXLEN(20),CRTDTAQ DEMO/BAD MAXLEN(0),SNDDTAQ DEMO/WORK first job,SNDDTAQ DEMO/WORK second,SNDDTAQ DEMO/WORK this entry is far too long,DSPDTAQ DEMO/WORK,CRTOBJ DEMO/EAT DCL VAR(&E) LEN(20);RCVDTAQ DTAQ(DEMO/WORK) VAR(&E);SNDMSG got=&E,ADDLINE DEMO/EAT RCVDTAQ DTAQ(DEMO/WORK) VAR(&E);SNDMSG got=&E,ADDLINE DEMO/EAT RCVDTAQ DTAQ(DEMO/WORK) VAR(&E);MONMSG EXEC(SNDMSG empty),ADDLINE DEMO/EAT SNDDTAQ DEMO/WORK from &E,SBMJOB SCRIPT DEMO/EAT,RUNJOB,DSPDTAQ DEMO/WORK,DSPPFM DEMO/WORK,GRTOBJAUT DEMO/WORK *GROUP *CHANGE,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-dtaq-test.img) -kernel $(TARGET)
	@grep -aF "Data queue created; room for 743 entries." $(BUILD)/qemu-dtaq-1.log
	@grep -aF "Usage: CRTDTAQ library/name MAXLEN(1-128)" $(BUILD)/qemu-dtaq-1.log
	@grep -aF "Entry sent; 2 waiting." $(BUILD)/qemu-dtaq-1.log
	@grep -aF "Entry is longer than MAXLEN(20)." $(BUILD)/qemu-dtaq-1.log
	@grep -aF "Data queue DEMO/WORK: MAXLEN(20), 2 entries, room for 741 more." $(BUILD)/qemu-dtaq-1.log
	@grep -aE "^got=first job.?$$" $(BUILD)/qemu-dtaq-1.log
	@grep -aE "^got=second.?$$" $(BUILD)/qemu-dtaq-1.log
	@grep -aF "Data queue is empty." $(BUILD)/qemu-dtaq-1.log
	@grep -aE "^empty.?$$" $(BUILD)/qemu-dtaq-1.log
	@grep -aF "Data queue DEMO/WORK: MAXLEN(20), 1 entries, room for 742 more." $(BUILD)/qemu-dtaq-1.log
	@grep -aE "^  1   from second.?$$" $(BUILD)/qemu-dtaq-1.log
	@grep -aF "Not a record file, or the file is damaged." $(BUILD)/qemu-dtaq-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-dtaq-2.log \
		--timeout 120 --choices '2,guestpw1,guestpw1,SNDDTAQ DEMO/WORK from guest,DSPDTAQ DEMO/WORK,CLRDTAQ DEMO/WORK,DSPDTAQ DEMO/WORK,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-dtaq-test.img) -kernel $(TARGET)
	@grep -aF "Entry sent; 2 waiting." $(BUILD)/qemu-dtaq-2.log
	@grep -aE "^  2   from guest.?$$" $(BUILD)/qemu-dtaq-2.log
	@grep -aF "Data queue cleared." $(BUILD)/qemu-dtaq-2.log
	@grep -aF "Data queue DEMO/WORK: MAXLEN(20), 0 entries, room for 743 more." $(BUILD)/qemu-dtaq-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-dtaq-3.log \
		--timeout 120 --choices '1,learnme,SNDDTAQ DEMO/WORK alpha,SNDDTAQ DEMO/WORK beta gamma,CALL dqwork,DSPDTAQ DEMO/WORK,CALL dqold,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-dtaq-test.img) -kernel $(TARGET)
	@grep -aE "^short buffer: -75.?$$" $(BUILD)/qemu-dtaq-3.log
	@grep -aE "^worker got: alpha.?$$" $(BUILD)/qemu-dtaq-3.log
	@grep -aE "^worker got: beta gamma.?$$" $(BUILD)/qemu-dtaq-3.log
	@grep -aE "^receive ended with -11 after 2 entries.?$$" $(BUILD)/qemu-dtaq-3.log
	@grep -aE "^sent; waiting now: 1.?$$" $(BUILD)/qemu-dtaq-3.log
	@grep -aE "^too long: -90.?$$" $(BUILD)/qemu-dtaq-3.log
	@grep -aE "^missing queue: -2.?$$" $(BUILD)/qemu-dtaq-3.log
	@grep -aF "Data queue worker OK" $(BUILD)/qemu-dtaq-3.log
	@grep -aE "^  1   worker done 2.?$$" $(BUILD)/qemu-dtaq-3.log
	@grep -aF "User program failed, code 0x00000109" $(BUILD)/qemu-dtaq-3.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-dtaq-4.log \
		--timeout 150 --choices '1,learnme,CRTDTAQ DEMO/KEYS MAXLEN(12) KEYLEN(3),CRTDTAQ DEMO/BADK MAXLEN(2) KEYLEN(3),SNDDTAQ DEMO/KEYS BBBone,SNDDTAQ DEMO/KEYS AAAtwo,SNDDTAQ DEMO/KEYS BBBthree,SNDDTAQ DEMO/KEYS CCCfour,DSPDTAQ DEMO/KEYS,CALL dqkey,SNDDTAQ DEMO/KEYS XXXa,SNDDTAQ DEMO/KEYS BBBk,SNDDTAQ DEMO/KEYS AAAk,CRTOBJ DEMO/K DCL VAR(&E) LEN(12);DCL VAR(&K) VALUE(BBB);RCVDTAQ DTAQ(DEMO/KEYS) VAR(&E) KEY(&K);SNDMSG k1=&E,ADDLINE DEMO/K RCVDTAQ DTAQ(DEMO/KEYS) VAR(&E) KEY(B) ORDER(*lt);SNDMSG k2=&E;RCVDTAQ DTAQ(DEMO/KEYS) VAR(&E) KEY(ZZZ);MONMSG EXEC(SNDMSG k3-none),ADDLINE DEMO/K RCVDTAQ DTAQ(DEMO/KEYS) VAR(&E) KEY(ABCD);MONMSG EXEC(SNDMSG k4-long);RCVDTAQ DTAQ(DEMO/WORK) VAR(&E) KEY(A);MONMSG EXEC(SNDMSG k5-unkeyed),ADDLINE DEMO/K RCVDTAQ DTAQ(DEMO/KEYS) VAR(&E) ORDER(*GT);MONMSG;SNDMSG k6-never,SBMJOB SCRIPT DEMO/K,RUNJOB,DSPDTAQ DEMO/KEYS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-dtaq-test.img) -kernel $(TARGET)
	@grep -aF "Usage: CRTDTAQ library/name MAXLEN(1-128) [KEYLEN(1-32, at most MAXLEN)]" $(BUILD)/qemu-dtaq-4.log
	@grep -aF "Data queue DEMO/KEYS: MAXLEN(12) KEYLEN(3), 4 entries, room for 1164 more." $(BUILD)/qemu-dtaq-4.log
	@test "$$(grep -acE '^keyed got: (BBBone|CCCfour|AAAtwo|BBBthree).?$$' $(BUILD)/qemu-dtaq-4.log)" -eq 4
	@test "$$(grep -aE '^keyed (got|result): ' $(BUILD)/qemu-dtaq-4.log | tr -d '\r' | tr '\n' '|')" = "keyed got: BBBone|keyed got: CCCfour|keyed result: -61|keyed result: -22|keyed result: -22|keyed got: AAAtwo|keyed got: BBBthree|keyed result: -11|"
	@grep -aF "Keyed data queue OK" $(BUILD)/qemu-dtaq-4.log
	@grep -aE "^k1=BBBk.?$$" $(BUILD)/qemu-dtaq-4.log
	@grep -aE "^k2=AAAk.?$$" $(BUILD)/qemu-dtaq-4.log
	@grep -aF "No entry with a matching key." $(BUILD)/qemu-dtaq-4.log
	@grep -aE "^k3-none.?$$" $(BUILD)/qemu-dtaq-4.log
	@test "$$(grep -acF 'KEY() needs a keyed queue and at most KEYLEN characters.' $(BUILD)/qemu-dtaq-4.log)" -eq 2
	@grep -aE "^k4-long.?$$" $(BUILD)/qemu-dtaq-4.log
	@grep -aE "^k5-unkeyed.?$$" $(BUILD)/qemu-dtaq-4.log
	@grep -aF "Usage: RCVDTAQ ... KEY(k) ORDER(*EQ|*NE|*GT|*GE|*LT|*LE)" $(BUILD)/qemu-dtaq-4.log
	@! grep -aE "^k6-never" $(BUILD)/qemu-dtaq-4.log
	@grep -aF "Data queue DEMO/KEYS: MAXLEN(12) KEYLEN(3), 1 entries, room for 1167 more." $(BUILD)/qemu-dtaq-4.log
	@grep -aE "^  1   XXXa.?$$" $(BUILD)/qemu-dtaq-4.log

# User-program faults (2026-12-06): eight kinds of crash, each ending only
# its own job with a plain-language reason; the console, a script with
# MONMSG, and a normal program all carry on afterwards.
.PHONY: check-inquiry
check-inquiry: $(TARGET) $(USER_SAMPLE)
	@# Inquiry messages (2026-12-06): SNDUSRMSG waits for the operator's reply.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-inquiry-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-inquiry.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/INQ DCL VAR(&R) LEN(3);DCL VAR(&D) TYPE(*DEC) LEN(2);SNDUSRMSG MSG(Nightly run starting),ADDLINE DEMO/INQ SNDUSRMSG MSG('\''Continue the run?'\'') VALUES(Y N) DFT(N) MSGRPY(&R);SNDMSG r1=&R,ADDLINE DEMO/INQ SNDUSRMSG MSG(Again?) VALUES(Y N) DFT(N) MSGRPY(&R);SNDMSG r2=&R,ADDLINE DEMO/INQ SNDUSRMSG MSG(How many?) MSGRPY(&D);SNDMSG d=&D;SNDUSRMSG MSG(x) DFT(Y);SNDMSG never,CRTOBJ DEMO/BAD DCL VAR(&Z) LEN(1);SNDUSRMSG MSG(q) VALUES(A B) DFT(C) MSGRPY(&Z);SNDMSG bad-never,SBMJOB SCRIPT DEMO/INQ,SBMJOB SCRIPT DEMO/BAD,RUNJOB,maybe,y,<ENTER>,abc,123,42,RUNJOB,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-inquiry-test.img) -kernel $(TARGET)
	@grep -aE "^Message from job [0-9]+: Nightly run starting.?$$" $(BUILD)/qemu-inquiry.log
	@grep -aE "^Inquiry from job [0-9]+: Continue the run\?.?$$" $(BUILD)/qemu-inquiry.log
	@test "$$(grep -acE '^  Replies: Y N.?$$' $(BUILD)/qemu-inquiry.log)" -eq 2
	@test "$$(grep -acE '^  Default \(empty reply\): N.?$$' $(BUILD)/qemu-inquiry.log)" -eq 2
	@grep -aF "Reply not valid; use one of the replies listed." $(BUILD)/qemu-inquiry.log
	@grep -aE "^r1=Y.?$$" $(BUILD)/qemu-inquiry.log
	@grep -aE "^r2=N.?$$" $(BUILD)/qemu-inquiry.log
	@grep -aF "Value is not a whole number, as a *DEC variable needs." $(BUILD)/qemu-inquiry.log
	@grep -aF "Value is longer than the variable." $(BUILD)/qemu-inquiry.log
	@grep -aE "^d=42.?$$" $(BUILD)/qemu-inquiry.log
	@test "$$(grep -acF 'VALUES() and DFT() need MSGRPY(&var).' $(BUILD)/qemu-inquiry.log)" -eq 1
	@grep -aF "DFT() must be one of the VALUES()." $(BUILD)/qemu-inquiry.log
	@! grep -aE "^(bad-)?never" $(BUILD)/qemu-inquiry.log
	@test "$$(grep -acF 'Job log saved' $(BUILD)/qemu-inquiry.log)" -eq 2

.PHONY: check-storage-error
check-storage-error: $(TARGET) $(USER_SAMPLE)
	@# Storage-error recovery (2026-12-06): QEMU's blkdebug driver fails one
	@# write at the sector right after the log's end; the next call remounts.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-storage-error.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-storage-error-1.log \
		--timeout 120 --choices '1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/KEEP before,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-storage-error.img) -kernel $(TARGET)
	@tail=$$(python3 tools/object_backup.py tail $(BUILD)/qemu-storage-error.img) && \
		printf '[inject-error]\nevent = "write_aio"\nerrno = "5"\nsector = "%s"\nonce = "on"\n' \
		$$((tail + 1)) > $(BUILD)/qemu-storage-error.cfg
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-storage-error-2.log \
		--timeout 120 --choices '1,learnme,CRTOBJ DEMO/A first,DSPOBJ DEMO/A,DSPOBJ DEMO/KEEP,CRTOBJ DEMO/B second,DSPSYSSTS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		-drive file=blkdebug:$(BUILD)/qemu-storage-error.cfg:$(BUILD)/qemu-storage-error.img,if=scsi,format=raw \
		-kernel $(TARGET)
	@grep -aF "Could not write audit record." $(BUILD)/qemu-storage-error-2.log
	@test "$$(grep -acF 'Object created or replaced.' $(BUILD)/qemu-storage-error-2.log)" -eq 2
	@grep -aE "^first.?$$" $(BUILD)/qemu-storage-error-2.log
	@grep -aE "^before.?$$" $(BUILD)/qemu-storage-error-2.log
	@grep -aE "^  Storage recoveries: 1.?$$" $(BUILD)/qemu-storage-error-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-storage-error-3.log \
		--timeout 120 --choices '1,learnme,DSPOBJ DEMO/B,DSPOBJ DEMO/KEEP,DSPSYSSTS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-storage-error.img) -kernel $(TARGET)
	@! grep -aF "Incomplete object tail ignored" $(BUILD)/qemu-storage-error-3.log
	@grep -aE "^second.?$$" $(BUILD)/qemu-storage-error-3.log
	@grep -aE "^before.?$$" $(BUILD)/qemu-storage-error-3.log
	@grep -aE "^  Storage recoveries: 0.?$$" $(BUILD)/qemu-storage-error-3.log

.PHONY: check-save-restore
check-save-restore: $(TARGET) $(USER_SAMPLE)
	@# Save files (2026-12-06): SAVLIB, RSTLIB and DSPSAVF inside the guest.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-savf-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-savf-1.log \
		--timeout 180 --choices '1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/NOTE hello,GRTOBJAUT DEMO/NOTE *PUBLIC,CRTPF DEMO/CUST RCDLEN(10),ADDRCD DEMO/CUST alice,CRTLIB BKUP,SAVLIB LIB(DEMO) SAVF(BKUP/DEMOSAV),DSPSAVF SAVF(BKUP/DEMOSAV),DLTOBJ DEMO/NOTE,CLRPFM DEMO/CUST,RSTLIB SAVF(BKUP/DEMOSAV),DSPOBJ DEMO/NOTE,DSPOBJAUT DEMO/NOTE,DSPPFM DEMO/CUST,RSTLIB SAVF(BKUP/DEMOSAV) RSTLIB(COPY),DSPOBJ COPY/NOTE,WRKLIB,SAVLIB LIB(NONE) SAVF(BKUP/X),DSPSAVF SAVF(DEMO/NOTE),DSPSAVF SAVF(BKUP/NONE),SAVLIB LIB(DEMO),CRTLIB BIG2,CRTOBJ BKUP/MX DCL VAR(&I) TYPE(*DEC) LEN(3);DOFOR VAR(&I) FROM(1) TO(80),ADDLINE BKUP/MX ADDLINE BIG2/X row &I xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,ADDLINE BKUP/MX ENDDO,CRTOBJ BKUP/MY DCL VAR(&I) TYPE(*DEC) LEN(3);DOFOR VAR(&I) FROM(1) TO(80),ADDLINE BKUP/MY ADDLINE BIG2/Y row &I xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,ADDLINE BKUP/MY ENDDO,CRTOBJ BKUP/MZ DCL VAR(&I) TYPE(*DEC) LEN(3);DOFOR VAR(&I) FROM(1) TO(80),ADDLINE BKUP/MZ ADDLINE BIG2/Z row &I xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,ADDLINE BKUP/MZ ENDDO,SBMJOB SCRIPT BKUP/MX,SBMJOB SCRIPT BKUP/MY,SBMJOB SCRIPT BKUP/MZ,RUNJOB *ALL,SAVLIB LIB(BIG2) SAVF(BKUP/BIGSAV),SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-savf-test.img) -kernel $(TARGET)
	@grep -aE "^2 object\(s\) saved, [0-9]+ bytes\..?$$" $(BUILD)/qemu-savf-1.log
	@grep -aF "Save file BKUP/DEMOSAV: library DEMO, 2 object(s)" $(BUILD)/qemu-savf-1.log
	@grep -aE "^  NOTE +5 bytes.?$$" $(BUILD)/qemu-savf-1.log
	@test "$$(grep -acF '2 object(s) restored.' $(BUILD)/qemu-savf-1.log)" -eq 2
	@grep -aE "^hello.?$$" $(BUILD)/qemu-savf-1.log
	@grep -aE "^  \*PUBLIC  \*USE.?$$" $(BUILD)/qemu-savf-1.log
	@grep -aE "^  1     alice     \|.?$$" $(BUILD)/qemu-savf-1.log
	@test "$$(grep -acE '^hello.?$$' $(BUILD)/qemu-savf-1.log)" -eq 2
	@grep -aE "^  COPY.?$$" $(BUILD)/qemu-savf-1.log
	@grep -aF "Library not found, or not yours." $(BUILD)/qemu-savf-1.log
	@grep -aF "Not a save file, or the save file is damaged." $(BUILD)/qemu-savf-1.log
	@grep -aF "Save file not found." $(BUILD)/qemu-savf-1.log
	@grep -aF "Usage: SAVLIB LIB(lib) SAVF(lib/name)" $(BUILD)/qemu-savf-1.log
	@grep -aF "The library does not fit in one save file (16384 bytes); nothing saved." $(BUILD)/qemu-savf-1.log
	@! grep -aF "exit status: 0x00000005" $(BUILD)/qemu-savf-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-savf-2.log \
		--timeout 120 --choices '2,guestpw1,guestpw1,RSTLIB SAVF(BKUP/DEMOSAV),SAVLIB LIB(DEMO) SAVF(BKUP/G),RSTLIB SAVF(BKUP/DEMOSAV) RSTLIB(DEMO),SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-savf-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Save file read failed or access denied.' $(BUILD)/qemu-savf-2.log)" -eq 2
	@grep -aF "Library not found, or not yours." $(BUILD)/qemu-savf-2.log

.PHONY: check-message-id
check-message-id: $(TARGET) $(USER_SAMPLE)
	@# Message IDs for command failures (2026-12-06): MONMSG MSGID(...),
	@# RCVMSG MSGID(&v) and DSPMSGD.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-msgid-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-msgid.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTPF DEMO/CUST RCDLEN(10),ADDRCD DEMO/CUST alice,CRTOBJ DEMO/MI DCL VAR(&M) LEN(8);DSPOBJ DEMO/NONE;MONMSG MSGID(OPN0013) EXEC(SNDMSG wrong),ADDLINE DEMO/MI MONMSG MSGID(OPN0074 opn0002) EXEC(SNDMSG right);RCVMSG MSGID(&M);SNDMSG got=&M,ADDLINE DEMO/MI CRTLIB DEMO;MONMSG MSGID(OPN0017);RCVMSG MSGID(&M);SNDMSG dup=&M,ADDLINE DEMO/MI DLTLIB DEMO;MONMSG MSGID(OPN0000) EXEC(SNDMSG any);RCVMSG MSGID(&M);SNDMSG del=&M,ADDLINE DEMO/MI RTVRCD FILE(DEMO/CUST) RRN(9) VAR(&M);MONMSG MSGID(OPN0061) EXEC(SNDMSG eof),ADDLINE DEMO/MI RTVRCD FILE(DEMO/NOPE) RRN(1) VAR(&M);MONMSG MSGID(OPN0002);SNDMSG nofile,ADDLINE DEMO/MI DSPOBJ DEMO/NONE;MONMSG MSGID(OPN0013);SNDMSG goes-on,ADDLINE DEMO/MI CALL nosuch;MONMSG MSGID(OPN0003) EXEC(SNDMSG bad);MONMSG MSGID(OPN0002 OPN0003),ADDLINE DEMO/MI RCVMSG MSGID(&M);SNDMSG call=&M;CALL SCRIPT DEMO/STOP;MONMSG MSGID(OPN0002),ADDLINE DEMO/MI SNDMSG never,CRTOBJ DEMO/STOP CALL nosuch,CRTOBJ DEMO/SYN DCL VAR(&M) LEN(8);RCVMSG MSGID(&M);SNDMSG none=[&M];CRTLIB DEMO,ADDLINE DEMO/SYN MONMSG MSGID(XYZ1234);SNDMSG syn-never,SBMJOB SCRIPT DEMO/MI,RUNJOB,SBMJOB SCRIPT DEMO/SYN,RUNJOB,DSPMSGD,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-msgid-test.img) -kernel $(TARGET)
	@grep -aF "> MONMSG MSGID(OPN0013) EXEC(SNDMSG wrong)" $(BUILD)/qemu-msgid.log
	@! grep -aE "^wrong.?$$" $(BUILD)/qemu-msgid.log
	@grep -aE "^right.?$$" $(BUILD)/qemu-msgid.log
	@grep -aE "^got=OPN0002.?$$" $(BUILD)/qemu-msgid.log
	@grep -aE "^dup=OPN0017.?$$" $(BUILD)/qemu-msgid.log
	@grep -aE "^any.?$$" $(BUILD)/qemu-msgid.log
	@grep -aE "^del=OPN0039.?$$" $(BUILD)/qemu-msgid.log
	@grep -aE "^eof.?$$" $(BUILD)/qemu-msgid.log
	@grep -aE "^nofile.?$$" $(BUILD)/qemu-msgid.log
	@grep -aF "Message OPN0002 not monitored." $(BUILD)/qemu-msgid.log
	@grep -aE "^goes-on.?$$" $(BUILD)/qemu-msgid.log
	@! grep -aE "^bad.?$$" $(BUILD)/qemu-msgid.log
	@grep -aE "^call=OPN0002.?$$" $(BUILD)/qemu-msgid.log
	@grep -aF "Message OPN0003 not monitored." $(BUILD)/qemu-msgid.log
	@grep -aF "Job stopped (no matching MONMSG after the CALL)." $(BUILD)/qemu-msgid.log
	@! grep -aE "^never.?$$" $(BUILD)/qemu-msgid.log
	@test "$$(grep -acE '^Message OPN00(02|17|39|61) monitored; job continues..?$$' $(BUILD)/qemu-msgid.log)" -eq 6
	@grep -aF "Job 1 exit status: 0x00000003" $(BUILD)/qemu-msgid.log
	@grep -aE "^none=\[\].?$$" $(BUILD)/qemu-msgid.log
	@grep -aF "Usage: MONMSG [MSGID(OPNnnnn ...)] [EXEC(step)]" $(BUILD)/qemu-msgid.log
	@! grep -aE "^syn-never.?$$" $(BUILD)/qemu-msgid.log
	@grep -aF "Job 2 exit status: 0x00000004" $(BUILD)/qemu-msgid.log
	@grep -aF "  OPN0061  no such record, entry, key or list member" $(BUILD)/qemu-msgid.log

.PHONY: check-exceptions
check-exceptions: $(TARGET) $(TEST_HOOKS_TARGET) $(FAULT_PROGRAM) $(USER_SAMPLE)
	@# Exception framework (2026-12-06): the newer vectors end only the
	@# program; a fault in the kernel itself reports and stops the system.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-exc-test.img \
		--program fault=$(FAULT_PROGRAM) --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-exc-1.log \
		--timeout 120 --choices '1,learnme,learnme,CALL fault PARM(far),CALL fault PARM(farjump),CALL fault PARM(vector),CALL fault PARM(vsx),CALL fault PARM(trap),CALL sample,CRTLIB KEEP,CRTOBJ KEEP/A after faults,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-exc-test.img) -kernel $(TARGET)
	@grep -aE "^User fault VEC=A .* DAR=0x0000000030000000 " $(BUILD)/qemu-exc-1.log
	@grep -aE "^Program ended: it used an address outside its storage, 0x30000000\..?$$" $(BUILD)/qemu-exc-1.log
	@grep -aE "^User fault VEC=B PC=0x7000000000000000 " $(BUILD)/qemu-exc-1.log
	@grep -aE "^Program ended: it jumped to an address outside its storage, 0x7000000000000000\..?$$" $(BUILD)/qemu-exc-1.log
	@grep -aE "^Program ended: vector instructions are not available\..?$$" $(BUILD)/qemu-exc-1.log
	@grep -aE "^Program ended: VSX instructions are not available\..?$$" $(BUILD)/qemu-exc-1.log
	@grep -aE "^Program ended: trap instruction\..?$$" $(BUILD)/qemu-exc-1.log
	@test "$$(grep -acE '^User fault VEC=' $(BUILD)/qemu-exc-1.log)" -eq 5
	@! grep -aF "fault did not happen" $(BUILD)/qemu-exc-1.log
	@! grep -aF "Kernel exception" $(BUILD)/qemu-exc-1.log
	@grep -aF "Hello from an Open400i program" $(BUILD)/qemu-exc-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-exc-2.log \
		--timeout 120 --stop-marker 'Restart the system.' --choices '1,learnme,TESTKEXC ILLEGAL,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-exc-test.img) -kernel $(TEST_HOOKS_TARGET)
	@grep -aE "^Kernel exception VEC=7 PC=0x[0-9A-F]{16} SRR1=0x[0-9A-F]{16} DAR=" $(BUILD)/qemu-exc-2.log
	@grep -aF "System stopped: the kernel itself failed. Restart the system." $(BUILD)/qemu-exc-2.log
	@! grep -aF "Open400i> SIGNOFF" $(BUILD)/qemu-exc-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-exc-3.log \
		--timeout 120 --stop-marker 'Restart the system.' --choices '1,learnme,CALL sample,TESTKEXC TRAP,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-exc-test.img) -kernel $(TEST_HOOKS_TARGET)
	@grep -aF "Hello from an Open400i program" $(BUILD)/qemu-exc-3.log
	@grep -aE "^Kernel exception VEC=7 PC=0x[0-9A-F]{16} SRR1=0x[0-9A-F]{11}2" $(BUILD)/qemu-exc-3.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-exc-4.log \
		--timeout 120 --choices '1,learnme,DSPOBJ KEEP/A,TESTKEXC TRAP,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-exc-test.img) -kernel $(TARGET)
	@grep -aE "^after faults.?$$" $(BUILD)/qemu-exc-4.log
	@! grep -aF "Kernel exception" $(BUILD)/qemu-exc-4.log
	@! grep -aF "Incomplete object tail ignored" $(BUILD)/qemu-exc-4.log

.PHONY: check-dates
check-dates: $(TARGET) $(USER_SAMPLE)
	@# Date fields and date arithmetic (2026-12-06): L fields in CRTPF
	@# FIELDS(), VALUES(... *CURRENT), %DAYS and %ADDDAYS in scripts.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-dates-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-dates.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTPF DEMO/ORD FIELDS(ITEM:A4 DUE:L) KEYFLD(ITEM),CRTPF DEMO/BAD FIELDS(ITEM:A4 DUE:L8),DSPFFD DEMO/ORD,ADDRCD DEMO/ORD VALUES(BOLT 2026-12-31),ADDRCD DEMO/ORD VALUES(NUT 2026-02-30),ADDRCD DEMO/ORD VALUES(PIN 2024-02-29),ADDRCD DEMO/ORD VALUES(WASH *current),ADDRCD DEMO/ORD CLIP2026-1-1,DSPPFM DEMO/ORD,CRTOBJ DEMO/DT DCL VAR(&D) LEN(10);DCL VAR(&N) TYPE(*DEC) LEN(7),ADDLINE DEMO/DT RTVRCD FILE(DEMO/ORD) KEY(BOLT) FIELD(DUE) VAR(&D),ADDLINE DEMO/DT CHGVAR VAR(&N) VALUE(%DAYS(2026-12-06 &D));SNDMSG left=&N,ADDLINE DEMO/DT SNDMSG next=%ADDDAYS(&D 1);SNDMSG back=%adddays(2024-03-01 -1),ADDLINE DEMO/DT SNDMSG span=%DAYS(0001-01-01 9999-12-31);SNDMSG past=%DAYS(&D 2026-01-01),ADDLINE DEMO/DT SNDMSG bad=%DAYS(2026-02-30 &D);SNDMSG bad-never,SBMJOB SCRIPT DEMO/DT,RUNJOB,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-dates-test.img) -kernel $(TARGET)
	@grep -aE "^  DUE +L +10 +5 *.?$$" $(BUILD)/qemu-dates.log
	@grep -aF "Usage: CRTPF library/file FIELDS(name:An|Sn|L ...)" $(BUILD)/qemu-dates.log
	@test "$$(grep -acF 'Field DUE must be a date: YYYY-MM-DD.' $(BUILD)/qemu-dates.log)" -eq 2
	@grep -aE "BOLT2026-12-31" $(BUILD)/qemu-dates.log
	@grep -aE "PIN 2024-02-29" $(BUILD)/qemu-dates.log
	@grep -aE "WASH20[2-9][0-9]-[01][0-9]-[0-3][0-9]" $(BUILD)/qemu-dates.log
	@! grep -aE "^  [0-9]+ +NUT " $(BUILD)/qemu-dates.log
	@grep -aE "^left=25.?$$" $(BUILD)/qemu-dates.log
	@grep -aE "^next=2027-01-01.?$$" $(BUILD)/qemu-dates.log
	@grep -aE "^back=2024-02-29.?$$" $(BUILD)/qemu-dates.log
	@grep -aE "^span=3652058.?$$" $(BUILD)/qemu-dates.log
	@grep -aE "^past=-364.?$$" $(BUILD)/qemu-dates.log
	@grep -aF "Not a date (YYYY-MM-DD): 2026-02-30" $(BUILD)/qemu-dates.log
	@! grep -aE "^bad-never.?$$" $(BUILD)/qemu-dates.log
	@grep -aF "Job 1 exit status: 0x00000004" $(BUILD)/qemu-dates.log

.PHONY: check-user-fault
check-user-fault: $(TARGET) $(FAULT_PROGRAM) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-fault-test.img \
		--program fault=$(FAULT_PROGRAM) --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-fault.log \
		--timeout 180 --choices '1,learnme,learnme,CALL fault PARM(null),CALL fault PARM(kread),CALL fault PARM(text),CALL fault PARM(illegal),CALL fault PARM(priv),CALL fault PARM(jump),CALL fault PARM(stack),CALL fault PARM(align),CRTLIB DEMO,CRTOBJ DEMO/F CALL fault PARM(null);MONMSG EXEC(SNDMSG caught);CALL sample;SNDMSG after,SBMJOB SCRIPT DEMO/F,RUNJOB,CALL sample,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-fault-test.img) -kernel $(TARGET)
	@test "$$(grep -acE '^User fault VEC=' $(BUILD)/qemu-fault.log)" -eq 9
	@grep -aE "^Program ended: it wrote to storage it may not change, at 0x0\..?$$" $(BUILD)/qemu-fault.log
	@grep -aE "^Program ended: it read storage it may not use, at 0x10000\..?$$" $(BUILD)/qemu-fault.log
	@grep -aE "^Program ended: it wrote to storage it may not change, at 0x100000[0-9A-F]{2}\..?$$" $(BUILD)/qemu-fault.log
	@grep -aE "^Program ended: illegal instruction\..?$$" $(BUILD)/qemu-fault.log
	@grep -aE "^Program ended: privileged instruction\..?$$" $(BUILD)/qemu-fault.log
	@grep -aE "^Program ended: it jumped to an address it may not run, 0x0\..?$$" $(BUILD)/qemu-fault.log
	@grep -aE "^Program ended: it wrote to storage it may not change, at 0x101F[0-9A-F]{4}\..?$$" $(BUILD)/qemu-fault.log
	@grep -aE "^Program ended: unaligned storage access, at 0x[0-9A-F]+1\..?$$" $(BUILD)/qemu-fault.log
	@! grep -aF "fault did not happen" $(BUILD)/qemu-fault.log
	@test "$$(grep -acF 'User program failed, code 0xFFFFFFFF' $(BUILD)/qemu-fault.log)" -eq 8
	@grep -aE "^caught.?$$" $(BUILD)/qemu-fault.log
	@grep -aE "^after.?$$" $(BUILD)/qemu-fault.log
	@test "$$(grep -acF 'Hello from an Open400i program' $(BUILD)/qemu-fault.log)" -eq 2

# Program parameters: CALL program PARM(...) from the console and a script,
# quoting, the 4-value limit, and that a later run sees none. Results:
# SET_RESULT shown on the console, RTNVAL(&v) in a script (also after a
# failing program), a too-short or *DEC variable refused, over 32 refused.
.PHONY: check-call-parm
check-call-parm: $(TARGET) $(SHOW_PARMS)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-parm-test.img \
		--program parms=$(SHOW_PARMS)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-parm.log \
		--timeout 120 --choices '1,learnme,learnme,CALL parms PARM(one '\''two words'\'' '\''it'\'''\''s'\''),CALL parms,CALL parms PARM(1 2 3 4 5),CALL nosuch PARM(a),CALL parms,CALL parms PARM(x,CRTLIB DEMO,CRTOBJ DEMO/P DCL VAR(&V) VALUE(hello);DCL VAR(&R) LEN(8);CALL parms PARM(&V b) RTNVAL(&R);MONMSG EXEC(SNDMSG rc),ADDLINE DEMO/P SNDMSG got=&R;CALL parms RTNVAL(&R);SNDMSG none=&R end,CRTOBJ DEMO/Q DCL VAR(&S) LEN(3);CALL parms RTNVAL(&S);SNDMSG q-ok;CALL parms PARM(abcd) RTNVAL(&S);MONMSG;SNDMSG q-never,CRTOBJ DEMO/D DCL VAR(&D) TYPE(*DEC);CALL parms RTNVAL(&D);MONMSG;SNDMSG d-never,SBMJOB SCRIPT DEMO/P,SBMJOB SCRIPT DEMO/Q,SBMJOB SCRIPT DEMO/D,RUNJOB *ALL,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-parm-test.img) -kernel $(TARGET)
	@grep -aE "^parm 1: \[one\].?$$" $(BUILD)/qemu-parm.log
	@grep -aE "^parm 2: \[two words\].?$$" $(BUILD)/qemu-parm.log
	@grep -aE "^parm 3: \[it's\].?$$" $(BUILD)/qemu-parm.log
	@grep -aE "^3 parameter\(s\).?$$" $(BUILD)/qemu-parm.log
	@test "$$(grep -acE '^0 parameter\(s\).?$$' $(BUILD)/qemu-parm.log)" -eq 5
	@test "$$(grep -acF 'Usage: CALL program [PARM(value ...)] [RTNVAL(&var)] (up to 4 values of 32 characters)' $(BUILD)/qemu-parm.log)" -eq 2
	@grep -aF "Unknown command or program. Enter HELP." $(BUILD)/qemu-parm.log
	@grep -aE "^parm 1: \[hello\].?$$" $(BUILD)/qemu-parm.log
	@grep -aE "^parm 2: \[b\].?$$" $(BUILD)/qemu-parm.log
	@grep -aE "^2 parameter\(s\).?$$" $(BUILD)/qemu-parm.log
	@grep -aE "^rc.?$$" $(BUILD)/qemu-parm.log
	@grep -aE "^Program result: 3:one.?$$" $(BUILD)/qemu-parm.log
	@test "$$(grep -acE '^Program result: 0:.?$$' $(BUILD)/qemu-parm.log)" -eq 2
	@grep -aE "got=2:hello.?$$" $(BUILD)/qemu-parm.log
	@grep -aE "none=0: end.?$$" $(BUILD)/qemu-parm.log
	@grep -aF "Value is longer than the variable." $(BUILD)/qemu-parm.log
	@grep -aE "^q-ok.?$$" $(BUILD)/qemu-parm.log
	@! grep -aE "^(q|d)-never" $(BUILD)/qemu-parm.log
	@grep -aF "RTNVAL() needs a *CHAR variable." $(BUILD)/qemu-parm.log
	@! grep -aF "was not refused" $(BUILD)/qemu-parm.log

# Message queues: direct, *ALL, and script-sent messages; the sign-on notice;
# DSPMSG marks messages read; CLRMSGQ empties the queue.
check-message-queue: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-message-test.img \
		--program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-message-1.log \
		--timeout 120 --choices '1,learnme,learnme,SNDMSG TOUSR(guest) hello guest,SNDMSG TOUSR(NOBODY) x,SNDMSG TOUSR(*ALL) system notice,SNDMSG hi,CRTLIB DEMO,CRTOBJ DEMO/NOTIFY SNDMSG TOUSR(GUEST) batch done,SBMJOB SCRIPT DEMO/NOTIFY,RUNJOB,DSPMSG,SNDMSG TOUSR(SECADM) m2,SNDMSG TOUSR(SECADM) m3,SNDMSG TOUSR(SECADM) m4,SNDMSG TOUSR(SECADM) m5,SNDMSG TOUSR(SECADM) m6,SNDMSG TOUSR(SECADM) m7,SNDMSG TOUSR(SECADM) m8,SNDMSG TOUSR(SECADM) m9,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-message-test.img) -kernel $(TARGET)
	@grep -aF "Message sent." $(BUILD)/qemu-message-1.log
	@grep -aF "Profile not found." $(BUILD)/qemu-message-1.log
	@grep -aF "Message sent to 3 profile(s)." $(BUILD)/qemu-message-1.log
	@grep -aF "Usage: SNDMSG TOUSR(profile|*ALL) text" $(BUILD)/qemu-message-1.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-message-1.log
	@grep -aF "  NEW  From STUDENT: system notice" $(BUILD)/qemu-message-1.log
	@grep -aF "  NEW  From *SYSTEM: Job 1 (DEMO/NOTIFY) completed, exit status 0x00000000." $(BUILD)/qemu-message-1.log
	@grep -aF "Message queue full (all unread) for SECADM." $(BUILD)/qemu-message-1.log
	@test "$$(grep -acF 'Message queue full' $(BUILD)/qemu-message-1.log)" -eq 1
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-message-2.log \
		--timeout 120 --choices 'guest,guestpw1,guestpw1,DSPMSG,DSPMSG,CLRMSGQ,DSPMSG,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-message-test.img) -kernel $(TARGET)
	@grep -aF "You have 3 new message(s). Use DSPMSG." $(BUILD)/qemu-message-2.log
	@grep -aF "  NEW  From STUDENT: hello guest" $(BUILD)/qemu-message-2.log
	@grep -aF "  NEW  From STUDENT: batch done" $(BUILD)/qemu-message-2.log
	@grep -aF "       From STUDENT: hello guest" $(BUILD)/qemu-message-2.log
	@grep -aF "Message queue cleared." $(BUILD)/qemu-message-2.log
	@grep -aF "No messages." $(BUILD)/qemu-message-2.log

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
		--timeout 80 --choices 1,learnme,WRKJOBQ,RUNJOB,DSPJOB,WRKJOBQ,DSPMSG,SIGNOFF -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-job-queue-test.img) -kernel $(TARGET)
	@grep -aF "Running queued job 1" $(BUILD)/qemu-job-queue-run.log
	@grep -aF "Last completed job: 1 Program: writer Exit status: 0x00000000" $(BUILD)/qemu-job-queue-run.log
	@grep -aF "  NEW  From *SYSTEM: Job 1 (writer) completed, exit status 0x00000000." $(BUILD)/qemu-job-queue-run.log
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

$(BUILD)/record-file-model-test: tests/record_file_model.c kernel/record_file.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
		-o $@ tests/record_file_model.c kernel/record_file.c

.PHONY: check-record-file-model
check-record-file-model: $(BUILD)/record-file-model-test
	$(BUILD)/record-file-model-test

$(BUILD)/data-queue-model-test: tests/data_queue_model.c kernel/data_queue.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
		-o $@ tests/data_queue_model.c kernel/data_queue.c

.PHONY: check-data-queue-model
check-data-queue-model: $(BUILD)/data-queue-model-test
	$(BUILD)/data-queue-model-test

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
