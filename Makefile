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


# Release version (the VERSION file; the kernel's boot line must match it).
VERSION := $(shell cat VERSION)

# Final kernel executable.

TARGET = $(BUILD)/open400i.elf
USER_SAMPLE = $(BUILD)/mi-hello.elf
OBJECT_WRITER = $(BUILD)/mi-object-writer.elf
OBJECT_READER = $(BUILD)/mi-object-reader.elf
SYSTEM_PROBE = $(BUILD)/mi-system-probe.elf
RECORD_READER = $(BUILD)/mi-record-reader.elf
RECORD_IO = $(BUILD)/mi-record-io.elf
SCREEN_FORM = $(BUILD)/mi-screen-form.elf
RECORD_FIELDS = $(BUILD)/mi-record-fields.elf
SHOW_PARMS = $(BUILD)/mi-show-parms.elf
DTAQ_KEYED = $(BUILD)/mi-dtaq-keyed.elf
FAULT_PROGRAM = $(BUILD)/mi-fault.elf
DTAQ_WORKER = $(BUILD)/mi-dtaq-worker.elf
SHARED_PAGE_PROGRAM = $(BUILD)/mi-shared-page.elf
SPIN_PROGRAM = $(BUILD)/mi-spin.elf
LONGRUN_PROGRAM = $(BUILD)/mi-longrun.elf
SIDE_PROGRAM = $(BUILD)/mi-sidejob.elf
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
         -ffile-prefix-map=$(CURDIR)=. \
         -DOPEN400I_RAM_MIB=$(QEMU_RAM_MIB) \
         -Iinclude


# ============================================================================
# ASSEMBLER OPTIONS
# ============================================================================

ASFLAGS = -ffile-prefix-map=$(CURDIR)=. \
          -mcpu=power8 \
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
          $(BUILD)/stream_file.o \
          $(BUILD)/record_file.o \
          $(BUILD)/decimal.o \
          $(BUILD)/net.o \
          $(BUILD)/sql.o \
          $(BUILD)/tn5250.o \
          $(BUILD)/qrcode.o \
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

$(BUILD)/decimal.o: kernel/decimal.c include/open400i.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/tn5250.o: kernel/tn5250.c include/open400i.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/qrcode.o: kernel/qrcode.c include/open400i_qr.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/sql.o: kernel/sql.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/net.o: kernel/net.c include/open400i.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/stream_file.o: kernel/stream_file.c include/open400i.h include/open400i_abi.h | $(BUILD)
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
              -ffile-prefix-map=$(CURDIR)=. -Iinclude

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

$(BUILD)/mi-screen-form.o: apps/mi/screen_form.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(SCREEN_FORM): $(BUILD)/mi-entry.o $(BUILD)/mi-screen-form.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-screen-form.o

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

$(BUILD)/mi-sidejob.o: apps/mi/sidejob.c include/open400i_abi.h | $(BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(SIDE_PROGRAM): $(BUILD)/mi-entry.o $(BUILD)/mi-sidejob.o apps/mi/user.ld
	$(CC) -nostdlib -static -Wl,--build-id=none -Wl,-T,apps/mi/user.ld \
		-o $@ $(BUILD)/mi-entry.o $(BUILD)/mi-sidejob.o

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
QEMU_RUN_DISK ?= $(BUILD)/open400i-data.img
QEMU_STORAGE_ARGS = -drive file=$(1),if=scsi,format=raw

# The run disk was build/open400-data.img before 0.6.0; an old one is kept
# (renamed) instead of seeding a new, empty disk.
$(QEMU_RUN_DISK): $(USER_PROGRAM_FILES) | $(BUILD)
	@if [ -f $(BUILD)/open400-data.img ] && [ ! -f $@ ]; then \
		mv $(BUILD)/open400-data.img $@ && touch $@ && echo "Kept the old run disk as $@"; \
	else python3 tools/seed_qemu_disk.py $@ $(USER_PROGRAM_ARGS); fi

# Disks from before 2026-12-06 have 12 MiB; growing one to 64 MiB adds the
# stream-file area (zeros read as an empty one) and keeps everything else.
# The printer (2026-12-09): a second virtual terminal that writes to a file
# (appending, so it keeps what earlier runs printed).
PRINTER_FILE ?= $(BUILD)/printer.txt
PRINTER_ARGS = -chardev file,id=printer,path=$(PRINTER_FILE),append=on \
               -device spapr-vty,chardev=printer,reg=0x71000020

run: $(TARGET) $(QEMU_RUN_DISK)
	@python3 -c 'import os,sys; p=sys.argv[1]; n=256*1024*1024; s=os.path.getsize(p); (s<n) and (os.truncate(p,n), print("Grew", p, "to 256 MiB for stream files"))' $(QEMU_RUN_DISK)
	@echo "Printer output goes to $(PRINTER_FILE)."
	$(QEMU) $(QEMU_ARGS) $(PRINTER_ARGS) $(call QEMU_STORAGE_ARGS,$(QEMU_RUN_DISK)) -kernel $(TARGET)

# A disk for trying the compilers: OCC, COBOL, RPG and the SQL precompiler,
# the examples, and try.txt (languages/try-languages.txt), which says what to
# type. `make run-languages` makes the disk only when it is missing, so what
# you build on it stays; `make languages-disk` makes it again, empty of your
# work, after the compilers changed. `make cobol` downloads GnuCOBOL and GMP.
LANGUAGES_DISK ?= $(BUILD)/open400i-languages.img
LANGUAGES_DISK_ARGS = $(USER_PROGRAM_ARGS) --program OCC=$(BUILD)/occ.elf \
	$$(cat $(BUILD)/cobol/out/files.txt $(BUILD)/rpg/out/files.txt $(BUILD)/sql/out/files.txt | sed 's/^/--file /') \
	--file try.txt=languages/try-languages.txt --file hello.c=languages/c/examples/hello.c \
	$(foreach f,$(wildcard languages/cobol/examples/*.cob languages/cobol/examples/*.cpy \
		languages/rpg/examples/*.rpgle languages/sql/examples/*),--file $(notdir $(f))=$(f))
LANGUAGES_DISK_INPUTS = $(TARGET) $(USER_PROGRAM_FILES) $(BUILD)/occ.elf \
	$(BUILD)/cobol/out/files.txt $(BUILD)/rpg/out/files.txt $(BUILD)/sql/out/files.txt languages/try-languages.txt

.PHONY: languages-disk run-languages
languages-disk: $(LANGUAGES_DISK_INPUTS)
	python3 tools/seed_qemu_disk.py $(LANGUAGES_DISK) $(LANGUAGES_DISK_ARGS)

run-languages: $(LANGUAGES_DISK_INPUTS)
	@[ -f $(LANGUAGES_DISK) ] || python3 tools/seed_qemu_disk.py $(LANGUAGES_DISK) $(LANGUAGES_DISK_ARGS)
	@echo "Sign on, then: DSPSTMF try.txt"
	$(QEMU) $(QEMU_ARGS) $(PRINTER_ARGS) $(call QEMU_STORAGE_ARGS,$(LANGUAGES_DISK)) -kernel $(TARGET)

# The languages disk works as try.txt says: it lists the files and one
# example in each language compiles and runs (on a copy, not your disk).
.PHONY: check-languages-disk
check-languages-disk: $(LANGUAGES_DISK_INPUTS)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-langdisk-test.img $(LANGUAGES_DISK_ARGS)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-langdisk.log --timeout 1200 --separator '|' \
		--choices '1|learnme|learnme|DSPSTMF try.txt|CRTBNDC PGM(HELLO) SRCSTMF(hello.c)|CALL HELLO PARM(Ada)|CRTBNDCBL PGM(HELLOCBL) SRCSTMF(hello.cob)|CALL HELLOCBL|CRTBNDRPG PGM(HELLORPG) SRCSTMF(hello.rpgle)|CALL HELLORPG|CRTLIB SQLDEMO|CRTSQLRPG PGM(ORDSQL) SRCSTMF(ordsql.rpgle)|CALL ORDSQL|0' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-langdisk-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-langdisk.log; \
	grep -aF "Trying the compilers on Open400i" $$L; \
	grep -aF "Hello, Ada, from a program compiled inside Open400i!" $$L; \
	grep -aF "Hello from COBOL on Open400i" $$L; \
	grep -aF "DSPLY  Hello from RPG on Open400i" $$L; \
	grep -aF "DSPLY  ADA total: 900, then SQLSTATE 02000" $$L; \
	test "$$(grep -ac "exit status: 0x00000000" $$L)" -eq 12; \
	grep -aF "Timer interrupt OK" $$L; \
	echo "The languages disk works"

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
	grep -F "Open400i $(VERSION) booted on QEMU pseries" $(BUILD)/qemu-boot.log; \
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
	@# Idle (2026-12-11): waits for a key sleep with H_CEDE until a tick.
	@grep -aE "^  Idle sleeps: [1-9][0-9]*, device interrupts: [0-9]+ \(from 1 device\(s\)\)" $(BUILD)/qemu-clock.log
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
	@grep -aF "File created; room for 10080 records." $(BUILD)/qemu-pf-1.log
	@grep -aF "Record 3 added." $(BUILD)/qemu-pf-1.log
	@grep -aF "Record is longer than RCDLEN(12)." $(BUILD)/qemu-pf-1.log
	@grep -aF "Record 2 changed." $(BUILD)/qemu-pf-1.log
	@grep -aF "Record 3 deleted." $(BUILD)/qemu-pf-1.log
	@grep -aF "Record 9 not found." $(BUILD)/qemu-pf-1.log
	@grep -aF "File DEMO/CUST: RCDLEN(12), 2 records, 1 deleted, room for 10077 more." $(BUILD)/qemu-pf-1.log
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
	@grep -aF "File DEMO/CUST: RCDLEN(12), 0 records, 0 deleted, room for 10080 more." $(BUILD)/qemu-pf-3.log
	@grep -aF "Not a record file, or the file is damaged." $(BUILD)/qemu-pf-3.log
	@test "$$(grep -acF 'Duplicate key; record 1 has it.' $(BUILD)/qemu-pf-3.log)" -eq 2
	@grep -aF "File DEMO/ITEM: RCDLEN(20) KEYLEN(4), 2 records, 0 deleted, room for 6238 more." $(BUILD)/qemu-pf-3.log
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
	@grep -aF "File DEMO/ITEM: RCDLEN(20) KEYLEN(4), 2 records, 1 deleted, room for 6237 more." $(BUILD)/qemu-pf-3.log
	@grep -aE "^  1     B002 bolts v2" $(BUILD)/qemu-pf-3.log
	@test "$$(grep -aE '^walk=' $(BUILD)/qemu-pf-3.log | tr -d '\r' | tr '\n' '|')" = "walk=A001 anvil|walk=B002 bolts v2|"
	@grep -aF "No higher key." $(BUILD)/qemu-pf-3.log
	@grep -aE "^walked.?$$" $(BUILD)/qemu-pf-3.log
	@# Field definitions (2026-12-06): CRTPF FIELDS(), DSPFFD, VALUES(), RTVRCD FIELD().
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pf-fields.log \
		--timeout 150 --choices '1,learnme,CRTPF DEMO/ITEMS FIELDS(ITEM:A6 QTY:S4 NOTE:A10) KEYFLD(item),CRTPF DEMO/BADF FIELDS(X:A10 Y:S12),CRTPF DEMO/BADF FIELDS(X:A6) RCDLEN(6),DSPFFD DEMO/ITEMS,DSPFFD DEMO/ITEM,ADDRCD DEMO/ITEMS VALUES(BOLT 5 '\''hex head'\''),ADDRCD DEMO/ITEMS VALUES(NUT -12 x),ADDRCD DEMO/ITEMS NAIL  abcd,ADDRCD DEMO/ITEMS VALUES(PIN 12345 a),ADDRCD DEMO/ITEMS VALUES(PIN 1.5 a),ADDRCD DEMO/ITEMS VALUES(PIN 1),ADDRCD DEMO/ITEMS VALUES(BOLT 1 dup),ADDRCD DEMO/ITEM VALUES(a),CHGRCD DEMO/ITEMS 1 VALUES(BOLT 7 '\''hex head'\''),DSPPFM DEMO/ITEMS,CRTOBJ DEMO/FS DCL VAR(&Q) TYPE(*DEC) LEN(4);DCL VAR(&N) LEN(10);RTVRCD FILE(DEMO/ITEMS) KEY(NUT) FIELD(QTY) VAR(&Q);CHGVAR VAR(&Q) VALUE(&Q + 2);SNDMSG q=&Q,ADDLINE DEMO/FS RTVRCD FILE(DEMO/ITEMS) RRN(1) FIELD(note) VAR(&N);SNDMSG n=&N;RTVRCD FILE(DEMO/ITEMS) RRN(1) FIELD(ITEM) VAR(&Q);SNDMSG fs-never,CRTOBJ DEMO/FB DCL VAR(&N) LEN(10);RTVRCD FILE(DEMO/ITEMS) RRN(1) FIELD(BOGUS) VAR(&N);SNDMSG fb-never,SBMJOB SCRIPT DEMO/FS,SBMJOB SCRIPT DEMO/FB,RUNJOB *ALL,CALL recfld,DSPPFM DEMO/ITEMS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pf-test.img) -kernel $(TARGET)
	@grep -aF "File created; room for 6238 records." $(BUILD)/qemu-pf-fields.log
	@test "$$(grep -acF 'Usage: CRTPF library/file FIELDS(name:An|Sn|Sn.p|L|T|Z ...) [KEYFLD(name [*DESCEND] ...)] [UNIQUE(*YES|*NO)]' $(BUILD)/qemu-pf-fields.log)" -eq 2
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
		--timeout 180 --choices '1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/NOTE hello,GRTOBJAUT DEMO/NOTE *PUBLIC,CRTPF DEMO/CUST RCDLEN(10),ADDRCD DEMO/CUST alice,CRTLIB BKUP,SAVLIB LIB(DEMO) SAVF(BKUP/DEMOSAV),DSPSAVF SAVF(BKUP/DEMOSAV),DLTOBJ DEMO/NOTE,CLRPFM DEMO/CUST,RSTLIB SAVF(BKUP/DEMOSAV),DSPOBJ DEMO/NOTE,DSPOBJAUT DEMO/NOTE,DSPPFM DEMO/CUST,RSTLIB SAVF(BKUP/DEMOSAV) RSTLIB(COPY),DSPOBJ COPY/NOTE,WRKLIB,SAVLIB LIB(NONE) SAVF(BKUP/X),DSPSAVF SAVF(DEMO/NOTE),DSPSAVF SAVF(BKUP/NONE),SAVLIB LIB(DEMO),CRTLIB BIG2,CRTOBJ BKUP/MX DCL VAR(&I) TYPE(*DEC) LEN(3);DOFOR VAR(&I) FROM(1) TO(80),ADDLINE BKUP/MX ADDLINE BIG2/X row &I xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,ADDLINE BKUP/MX ENDDO,CRTOBJ BKUP/MY DCL VAR(&I) TYPE(*DEC) LEN(3);DOFOR VAR(&I) FROM(1) TO(80),ADDLINE BKUP/MY ADDLINE BIG2/Y row &I xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,ADDLINE BKUP/MY ENDDO,CRTOBJ BKUP/MZ DCL VAR(&I) TYPE(*DEC) LEN(3);DOFOR VAR(&I) FROM(1) TO(80),ADDLINE BKUP/MZ ADDLINE BIG2/Z row &I xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,ADDLINE BKUP/MZ ENDDO,SBMJOB SCRIPT BKUP/MX,SBMJOB SCRIPT BKUP/MY,SBMJOB SCRIPT BKUP/MZ,RUNJOB *ALL,SAVLIB LIB(BIG2) SAVF(BKUP/BIGSAV),DSPSAVF SAVF(BKUP/BIGSAV),SAVLIB LIB(BIG2) SAVF(BKUP/ABCDEFGHIJKLMN),DLTOBJ BIG2/X,DLTOBJ BIG2/Z,RSTLIB SAVF(BKUP/BIGSAV),DSPOBJ BIG2/X,SAVLIB LIB(DEMO) SAVF(BKUP/BIGSAV),DSPSAVF SAVF(BKUP/BIGSAV),WRKOBJ,SAVLIB LIB(BIG2) SAVF(BKUP/BIGSAV),DLTOBJ BKUP/BIGSAV.2,RSTLIB SAVF(BKUP/BIGSAV),SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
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
	@grep -aF "Library not found, or not yours: NONE." $(BUILD)/qemu-savf-1.log
	@grep -aF "Not a save file, or the save file is damaged." $(BUILD)/qemu-savf-1.log
	@grep -aF "Save file not found." $(BUILD)/qemu-savf-1.log
	@grep -aF "Usage: SAVLIB LIB(lib ...) SAVF(lib/name)" $(BUILD)/qemu-savf-1.log
	@# Multi-part save files (2026-12-06): the 18 KB library takes 2 parts.
	@grep -aE "^3 object\(s\) saved, 1[89][0-9]{3} bytes in 2 parts\..?$$" $(BUILD)/qemu-savf-1.log
	@grep -aF "Save file BKUP/BIGSAV: library BIG2, 3 object(s), in 2 parts" $(BUILD)/qemu-savf-1.log
	@grep -aF "This library needs a save file in parts; its name may have at most 13 characters." $(BUILD)/qemu-savf-1.log
	@test "$$(grep -acF '3 object(s) restored.' $(BUILD)/qemu-savf-1.log)" -eq 1
	@grep -aE "^row 80 xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx.?$$" $(BUILD)/qemu-savf-1.log
	@grep -aF "Save file BKUP/BIGSAV: library DEMO, 2 object(s)" $(BUILD)/qemu-savf-1.log
	@! grep -aE "^  BKUP/BIGSAV\.2 " $(BUILD)/qemu-savf-1.log
	@grep -aF "Save file part 2 is missing, damaged, or from another save." $(BUILD)/qemu-savf-1.log
	@test "$$(grep -acF 'Not a save file, or the save file is damaged.' $(BUILD)/qemu-savf-1.log)" -eq 2
	@! grep -aF "exit status: 0x00000005" $(BUILD)/qemu-savf-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-savf-2.log \
		--timeout 120 --choices '2,guestpw1,guestpw1,RSTLIB SAVF(BKUP/DEMOSAV),SAVLIB LIB(DEMO) SAVF(BKUP/G),RSTLIB SAVF(BKUP/DEMOSAV) RSTLIB(DEMO),SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-savf-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Save file read failed or access denied.' $(BUILD)/qemu-savf-2.log)" -eq 2
	@grep -aF "Library not found, or not yours: DEMO." $(BUILD)/qemu-savf-2.log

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
	@grep -aF "  OPN0061  20   no such record, entry, key or list member" $(BUILD)/qemu-msgid.log
	@grep -aF "  OPN0005  50   storage error" $(BUILD)/qemu-msgid.log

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
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTPF DEMO/ORD FIELDS(ITEM:A4 DUE:L) KEYFLD(ITEM),CRTPF DEMO/BAD FIELDS(ITEM:A4 DUE:L8),DSPFFD DEMO/ORD,ADDRCD DEMO/ORD VALUES(BOLT 2026-12-31),ADDRCD DEMO/ORD VALUES(NUT 2026-02-30),ADDRCD DEMO/ORD VALUES(PIN 2024-02-29),ADDRCD DEMO/ORD VALUES(WASH *current),ADDRCD DEMO/ORD CLIP2026-1-1,DSPPFM DEMO/ORD,CRTOBJ DEMO/DT DCL VAR(&D) LEN(10);DCL VAR(&N) TYPE(*DEC) LEN(7),ADDLINE DEMO/DT RTVRCD FILE(DEMO/ORD) KEY(BOLT) FIELD(DUE) VAR(&D),ADDLINE DEMO/DT CHGVAR VAR(&N) VALUE(%DAYS(2026-12-06 &D));SNDMSG left=&N,ADDLINE DEMO/DT SNDMSG next=%ADDDAYS(&D 1);SNDMSG back=%adddays(2024-03-01 -1),ADDLINE DEMO/DT SNDMSG span=%DAYS(0001-01-01 9999-12-31);SNDMSG past=%DAYS(&D 2026-01-01),ADDLINE DEMO/DT SNDMSG bad=%DAYS(2026-02-30 &D);SNDMSG bad-never,SBMJOB SCRIPT DEMO/DT,RUNJOB,CRTPF DEMO/TM FIELDS(ITEM:A4 AT:T) KEYFLD(ITEM),DSPFFD DEMO/TM,ADDRCD DEMO/TM VALUES(BOLT 23:59:59),ADDRCD DEMO/TM VALUES(LATE 24:00:00),ADDRCD DEMO/TM VALUES(NOW *CURRENT),DSPPFM DEMO/TM,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-dates-test.img) -kernel $(TARGET)
	@grep -aE "^  DUE +L +10 +5 *.?$$" $(BUILD)/qemu-dates.log
	@grep -aF "Usage: CRTPF library/file FIELDS(name:An|Sn|Sn.p|L|T|Z ...)" $(BUILD)/qemu-dates.log
	@# Time fields (2026-12-06).
	@grep -aE "^  AT +T +8 +5 *.?$$" $(BUILD)/qemu-dates.log
	@grep -aF "Field AT must be a time: HH:MM:SS." $(BUILD)/qemu-dates.log
	@grep -aE "^  [0-9]+ +BOLT23:59:59" $(BUILD)/qemu-dates.log
	@grep -aE "^  [0-9]+ +NOW [0-2][0-9]:[0-5][0-9]:[0-5][0-9]" $(BUILD)/qemu-dates.log
	@! grep -aE "^  [0-9]+ +LATE" $(BUILD)/qemu-dates.log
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

.PHONY: check-timestamps
check-timestamps: $(TARGET) $(USER_SAMPLE)
	@# Timestamp fields and arithmetic (2026-12-06): Z fields in CRTPF
	@# FIELDS(), VALUES(... *CURRENT), %SECS and %ADDSECS in scripts.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-timestamps-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-timestamps.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTPF DEMO/EV FIELDS(ID:S4 AT:Z NOTE:A10) KEYFLD(ID),CRTPF DEMO/BAD FIELDS(ID:S4 AT:Z8),DSPFFD DEMO/EV,ADDRCD DEMO/EV VALUES(1 2026-12-06-10.30.00 start),ADDRCD DEMO/EV VALUES(2 *CURRENT now),ADDRCD DEMO/EV VALUES(3 2026-12-06-10.61.00 badtime),ADDRCD DEMO/EV VALUES(4 2026-12-06 short),DSPPFM DEMO/EV,CRTOBJ DEMO/TS DCL VAR(&T) LEN(19);DCL VAR(&N) TYPE(*DEC) LEN(9);DCL VAR(&S) LEN(19),ADDLINE DEMO/TS RTVRCD FILE(DEMO/EV) KEY(0001) FIELD(AT) VAR(&S),ADDLINE DEMO/TS CHGVAR VAR(&T) VALUE(%ADDSECS(2026-12-31-23.59.30 45));SNDMSG t=&T,ADDLINE DEMO/TS CHGVAR VAR(&N) VALUE(%SECS(&S &T));SNDMSG n=&N,ADDLINE DEMO/TS SNDMSG back=%addsecs(&S -37800);SNDMSG neg=%SECS(&T &S),ADDLINE DEMO/TS SNDMSG bad=%SECS(2026-12-06 &T);SNDMSG bad-never,SBMJOB SCRIPT DEMO/TS,RUNJOB,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-timestamps-test.img) -kernel $(TARGET)
	@grep -aE "^  AT +Z +19 +5 *.?$$" $(BUILD)/qemu-timestamps.log
	@grep -aF "Usage: CRTPF library/file FIELDS(name:An|Sn|Sn.p|L|T|Z ...)" $(BUILD)/qemu-timestamps.log
	@test "$$(grep -acF 'Field AT must be a timestamp: YYYY-MM-DD-HH.MM.SS.' $(BUILD)/qemu-timestamps.log)" -eq 2
	@grep -aE "^  [0-9]+ +00012026-12-06-10\.30\.00start" $(BUILD)/qemu-timestamps.log
	@grep -aE "^  [0-9]+ +000220[2-9][0-9]-[01][0-9]-[0-3][0-9]-[0-2][0-9]\.[0-5][0-9]\.[0-5][0-9]now" $(BUILD)/qemu-timestamps.log
	@! grep -aE "^  [0-9]+ +000[34]" $(BUILD)/qemu-timestamps.log
	@grep -aE "^t=2027-01-01-00\.00\.15.?$$" $(BUILD)/qemu-timestamps.log
	@grep -aE "^n=2208615.?$$" $(BUILD)/qemu-timestamps.log
	@grep -aE "^back=2026-12-06-00\.00\.00.?$$" $(BUILD)/qemu-timestamps.log
	@grep -aE "^neg=-2208615.?$$" $(BUILD)/qemu-timestamps.log
	@grep -aF "Not a timestamp (YYYY-MM-DD-HH.MM.SS): 2026-12-06" $(BUILD)/qemu-timestamps.log
	@! grep -aE "^bad-never.?$$" $(BUILD)/qemu-timestamps.log
	@grep -aF "Job 1 exit status: 0x00000004" $(BUILD)/qemu-timestamps.log

.PHONY: check-decimal
check-decimal: $(TARGET) $(USER_SAMPLE) check-decimal-model
	@# Decimal places for *DEC (2026-12-06): LEN(digits places), exact
	@# arithmetic cut to the variable's places, comparison by value.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-decimal-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-decimal.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/PK DCL VAR(&P) TYPE(*DEC) LEN(9 2) VALUE(12.5);SNDMSG p=&P;DCL VAR(&Q) TYPE(*DEC) LEN(9 2),ADDLINE DEMO/PK CHGVAR VAR(&Q) VALUE(&P * 1.075);SNDMSG q=&Q;CHGVAR VAR(&Q) VALUE(10 / 3);SNDMSG d=&Q,ADDLINE DEMO/PK CHGVAR VAR(&Q) VALUE(-0.004);SNDMSG z=&Q;CHGVAR VAR(&Q) VALUE(-7.999);SNDMSG m=&Q,ADDLINE DEMO/PK DCL VAR(&I) TYPE(*DEC) LEN(5);CHGVAR VAR(&I) VALUE(7.9);SNDMSG i=&I,ADDLINE DEMO/PK DCL VAR(&B) TYPE(*DEC) LEN(15 5) VALUE(1234567890.12345);SNDMSG b=&B,ADDLINE DEMO/PK CHGVAR VAR(&B) VALUE(&B * 2);SNDMSG b2=&B;IF COND(&P *GT 9.75) THEN(SNDMSG gt-ok),ADDLINE DEMO/PK CHGVAR VAR(&Q) VALUE(9999999.99 + 0.01);SNDMSG over-never,CRTOBJ DEMO/BADL DCL VAR(&X) TYPE(*DEC) LEN(3 4);SNDMSG badl-never,SBMJOB SCRIPT DEMO/PK,SBMJOB SCRIPT DEMO/BADL,RUNJOB *ALL,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-decimal-test.img) -kernel $(TARGET)
	@grep -aE "^p=12\.50.?$$" $(BUILD)/qemu-decimal.log
	@grep -aE "^q=13\.43.?$$" $(BUILD)/qemu-decimal.log
	@grep -aE "^d=3\.33.?$$" $(BUILD)/qemu-decimal.log
	@grep -aE "^z=0\.00.?$$" $(BUILD)/qemu-decimal.log
	@grep -aE "^m=-7\.99.?$$" $(BUILD)/qemu-decimal.log
	@grep -aE "^i=7.?$$" $(BUILD)/qemu-decimal.log
	@grep -aE "^b=1234567890\.12345.?$$" $(BUILD)/qemu-decimal.log
	@grep -aE "^b2=2469135780\.24690.?$$" $(BUILD)/qemu-decimal.log
	@grep -aE "^gt-ok.?$$" $(BUILD)/qemu-decimal.log
	@grep -aF "Result has more digits than LEN." $(BUILD)/qemu-decimal.log
	@! grep -aE "^over-never" $(BUILD)/qemu-decimal.log
	@grep -aF "LEN(digits places) for *DEC: 1-15 digits, 0 to that many places." $(BUILD)/qemu-decimal.log
	@! grep -aE "^badl-never" $(BUILD)/qemu-decimal.log
	@test "$$(grep -acE '^Job [12] exit status: 0x00000004' $(BUILD)/qemu-decimal.log)" -eq 2

.PHONY: check-reply-list
check-reply-list: $(TARGET) $(USER_SAMPLE)
	@# System reply list and severities (2026-12-06): ADDRPYLE, RMVRPYLE,
	@# WRKRPYLE, CHGJOB INQMSGRPY(), SNDUSRMSG MSGID(), RCVMSG SEV().
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-rpyl-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-rpyl-1.log \
		--timeout 150 --choices '3,adminpw1,adminpw1,WRKRPYLE,ADDRPYLE SEQNBR(20) MSGID(USR0001) RPY(y),ADDRPYLE SEQNBR(10) MSGID(usr0001) CMPDTA(payroll) RPY(N),ADDRPYLE SEQNBR(30) MSGID(*any) RPY(*DFT),ADDRPYLE SEQNBR(15) MSGID(USR0002) RPY(MAYBE),ADDRPYLE SEQNBR(10) MSGID(USR0003) RPY(Y),ADDRPYLE SEQNBR(5) MSGID(US0001) RPY(Y),WRKRPYLE,CRTLIB DEMO,CRTOBJ DEMO/RL DCL VAR(&R) LEN(7);DCL VAR(&S) TYPE(*DEC) LEN(2);CHGJOB INQMSGRPY(*SYSRPYL),ADDLINE DEMO/RL SNDUSRMSG MSG('\''Run payroll now?'\'') MSGID(USR0001) VALUES(Y N) MSGRPY(&R),ADDLINE DEMO/RL SNDMSG a=&R;SNDUSRMSG MSG('\''Run backup?'\'') MSGID(usr0001) VALUES(Y N) MSGRPY(&R),ADDLINE DEMO/RL SNDMSG b=&R;SNDUSRMSG MSG(Other?) MSGID(USR0002) VALUES(Y N) DFT(N) MSGRPY(&R),ADDLINE DEMO/RL SNDMSG c=&R;SNDUSRMSG MSG(Plain?) MSGRPY(&R);SNDMSG d=&R,ADDLINE DEMO/RL CHGJOB INQMSGRPY(*DFT);SNDUSRMSG MSG(Dft?) VALUES(Y N) DFT(Y) MSGRPY(&R),ADDLINE DEMO/RL SNDMSG e=&R;CHGJOB INQMSGRPY(*RQD),ADDLINE DEMO/RL SNDUSRMSG MSG(Ask?) VALUES(Y N) DFT(Y) MSGRPY(&R);SNDMSG f=&R,ADDLINE DEMO/RL DSPOBJ DEMO/NONE;MONMSG MSGID(OPN0002);RCVMSG MSGID(&R) SEV(&S),ADDLINE DEMO/RL SNDMSG g=&R/&S;CHGJOB INQMSGRPY(*NO);SNDMSG never,SBMJOB SCRIPT DEMO/RL,RUNJOB,ok,n,RMVRPYLE SEQNBR(15),RMVRPYLE SEQNBR(15),WRKRPYLE,DSPMSGD,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-rpyl-test.img) -kernel $(TARGET)
	@grep -aE "^System reply list: 0 of 16 entries.?$$" $(BUILD)/qemu-rpyl-1.log
	@test "$$(grep -acE '^Reply list entry [0-9]+ added..?$$' $(BUILD)/qemu-rpyl-1.log)" -eq 4
	@grep -aF "That sequence number is already in the reply list." $(BUILD)/qemu-rpyl-1.log
	@grep -aF "Usage: ADDRPYLE SEQNBR(1-9999) MSGID(abcnnnn|*ANY) [CMPDTA(text)] RPY(reply|*DFT)" $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^System reply list: 4 of 16 entries.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aE -A4 "^  SEQ   MSGID" $(BUILD)/qemu-rpyl-1.log | tr -d '\r' | head -5 | tr '\n' '|' | \
		grep -qE "\|  10    USR0001  N +payroll\|  15    USR0002  MAYBE +\|  20    USR0001  Y +\|  30    \*ANY     \*DFT +\|"
	@grep -aE "^Inquiry USR0001 from job [0-9]+: Run payroll now\?.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^Reply \(reply list entry 10\): N.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^a=N.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^Reply \(reply list entry 20\): Y.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^b=Y.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aF "Reply list entry 15 gives a reply the inquiry does not allow; skipped." $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^Reply \(reply list entry 30\): N.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^c=N.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aF "Reply list entry 30 says *DFT, but the inquiry has no default; skipped." $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^d=OK.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^Reply \(the default, INQMSGRPY\(\*DFT\)\): Y.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^e=Y.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^f=N.?$$" $(BUILD)/qemu-rpyl-1.log
	@test "$$(grep -acE '^Reply: ' $(BUILD)/qemu-rpyl-1.log)" -eq 2
	@grep -aE "^g=OPN0002/30.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aF "Usage: CHGJOB [INQMSGRPY(*RQD|*DFT|*SYSRPYL)] [ENDSEV(0-99|*NONE)]" $(BUILD)/qemu-rpyl-1.log
	@! grep -aE "^never.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aF "Job 1 exit status: 0x00000004" $(BUILD)/qemu-rpyl-1.log
	@grep -aF "Reply list entry 15 removed." $(BUILD)/qemu-rpyl-1.log
	@grep -aF "No reply list entry has that sequence number." $(BUILD)/qemu-rpyl-1.log
	@grep -aE "^System reply list: 3 of 16 entries.?$$" $(BUILD)/qemu-rpyl-1.log
	@grep -aF "  OPN0013  40   not authorized" $(BUILD)/qemu-rpyl-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-rpyl-2.log \
		--timeout 120 --choices '2,guestpw1,guestpw1,WRKRPYLE,ADDRPYLE SEQNBR(40) MSGID(*ANY) RPY(Y),RMVRPYLE SEQNBR(10),SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-rpyl-test.img) -kernel $(TARGET)
	@grep -aE "^System reply list: 3 of 16 entries.?$$" $(BUILD)/qemu-rpyl-2.log
	@grep -aE "^  10    USR0001  N +payroll.?$$" $(BUILD)/qemu-rpyl-2.log
	@test "$$(grep -acF 'Not authorized: security administrator required.' $(BUILD)/qemu-rpyl-2.log)" -eq 2

.PHONY: check-large-file
check-large-file: $(TARGET) $(USER_SAMPLE)
	@# Objects up to 64 KiB (2026-12-06): a record file of 300 124-byte
	@# records (37 KB) is stored as 3 hidden parts written as one group.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-large-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-large-1.log \
		--timeout 240 --choices '1,learnme,learnme,CRTLIB BIGF,CRTPF BIGF/ITEMS FIELDS(K:S4 TXT:A120) KEYFLD(K),CRTOBJ BIGF/FILL1 DCL VAR(&I) TYPE(*DEC) LEN(4);DOFOR VAR(&I) FROM(1) TO(80),ADDLINE BIGF/FILL1 ADDRCD BIGF/ITEMS VALUES(&I '\''row &I of the big file'\'');ENDDO;SNDMSG filled1,CRTOBJ BIGF/FILL2 DCL VAR(&I) TYPE(*DEC) LEN(4);DOFOR VAR(&I) FROM(81) TO(160),ADDLINE BIGF/FILL2 ADDRCD BIGF/ITEMS VALUES(&I '\''row &I of the big file'\'');ENDDO;SNDMSG filled2,CRTOBJ BIGF/FILL3 DCL VAR(&I) TYPE(*DEC) LEN(4);DOFOR VAR(&I) FROM(161) TO(240),ADDLINE BIGF/FILL3 ADDRCD BIGF/ITEMS VALUES(&I '\''row &I of the big file'\'');ENDDO;SNDMSG filled3,CRTOBJ BIGF/FILL4 DCL VAR(&I) TYPE(*DEC) LEN(4);DOFOR VAR(&I) FROM(241) TO(300),ADDLINE BIGF/FILL4 ADDRCD BIGF/ITEMS VALUES(&I '\''row &I of the big file'\'');ENDDO;SNDMSG filled4,SBMJOB SCRIPT BIGF/FILL1,SBMJOB SCRIPT BIGF/FILL2,SBMJOB SCRIPT BIGF/FILL3,SBMJOB SCRIPT BIGF/FILL4,RUNJOB *ALL,DSPPFM BIGF/ITEMS,WRKOBJ,DSPSYSSTS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-large-test.img) -kernel $(TARGET)
	@test "$$(grep -acE '^filled[1-4].?$$' $(BUILD)/qemu-large-1.log)" -eq 4
	@test "$$(grep -acE '^Job [1-4] exit status: 0x00000000' $(BUILD)/qemu-large-1.log)" -eq 4
	@grep -aE "^File BIGF/ITEMS: RCDLEN\(124\) KEYLEN\(4\), 300 records, 0 deleted, room for 748 more\..?$$" $(BUILD)/qemu-large-1.log
	@grep -aE "^  300   0300row 300 of the big file" $(BUILD)/qemu-large-1.log
	@# Queued disk I/O (2026-12-06): 16 KiB value batches go out as 4
	@# commands in flight at once, and some answers overtake earlier ones.
	@python3 -c 'import re,sys; t=open(sys.argv[1],errors="replace").read(); m=re.search(r"Disk queue: (\d+) queued transfers, up to (\d+) commands in flight, (\d+) answered out of order", t); print(m.group(0)); sys.exit(0 if int(m.group(1)) > 0 and m.group(2) == "4" else 1)' $(BUILD)/qemu-large-1.log
	@grep -aE "^  BIGF/ITEMS +STUDENT +37552.?$$" $(BUILD)/qemu-large-1.log
	@! grep -aF "ITEMS#" $(BUILD)/qemu-large-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-large-2.log \
		--timeout 240 --choices '1,learnme,CRTOBJ BIGF/LOOK DCL VAR(&T) LEN(4),ADDLINE BIGF/LOOK RTVRCD FILE(BIGF/ITEMS) KEY(0250) FIELD(K) VAR(&T);SNDMSG got=&T,SBMJOB SCRIPT BIGF/LOOK,RUNJOB,CRTLIB BKUP,SAVLIB LIB(BIGF) SAVF(BKUP/BIGFSAV),RSTLIB SAVF(BKUP/BIGFSAV) RSTLIB(COPY),DSPPFM COPY/ITEMS,CLRPFM BIGF/ITEMS,ADDRCD BIGF/ITEMS VALUES(7 seven),DSPSYSSTS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-large-test.img) -kernel $(TARGET)
	@grep -aE "^got=250.?$$" $(BUILD)/qemu-large-2.log
	@grep -aE "object\(s\) saved, [0-9]+ bytes in [23] parts\..?$$" $(BUILD)/qemu-large-2.log
	@grep -aE "^File COPY/ITEMS: RCDLEN\(124\) KEYLEN\(4\), 300 records" $(BUILD)/qemu-large-2.log
	@grep -aE "^  250   0250row 250 of the big file" $(BUILD)/qemu-large-2.log
	@grep -aF "File cleared; 300 record slot(s) removed." $(BUILD)/qemu-large-2.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-large-3.log \
		--timeout 120 --choices '1,learnme,DSPPFM BIGF/ITEMS,DLTOBJ COPY/ITEMS,DSPSYSSTS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-large-test.img) -kernel $(TARGET)
	@grep -aE "^File BIGF/ITEMS: RCDLEN\(124\) KEYLEN\(4\), 1 records" $(BUILD)/qemu-large-3.log
	@grep -aE "^  1     0007seven" $(BUILD)/qemu-large-3.log
	@python3 tools/object_backup.py save $(BUILD)/qemu-large-test.img $(BUILD)/qemu-large-backup.json > /dev/null
	@! grep -aF "ITEMS#" $(BUILD)/qemu-large-backup.json

.PHONY: check-screens
check-screens: $(TARGET) $(USER_SAMPLE)
	@# Display files (2026-12-06): SNDRCVF/SNDF draw a screen with ANSI
	@# cursor control and read its IN fields; F3 ends it.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-screens-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-screens.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTOBJ DEMO/ORDF TEXT 1 30 '\''Order entry'\'';TEXT 3 2 '\''Item:'\'';IN ITEM 3 10 A6;TEXT 4 2 Qty:,ADDLINE DEMO/ORDF IN QTY 4 10 S4;OUT MSG 6 2 A30;TEXT 23 2 '\''F3=Exit  F12=Cancel'\'',CRTOBJ DEMO/ORD DCL VAR(&ITEM) LEN(6);DCL VAR(&QTY) TYPE(*DEC) LEN(4);DCL VAR(&MSG) LEN(30),ADDLINE DEMO/ORD DCL VAR(&K) LEN(5);CHGVAR VAR(&ITEM) VALUE(BOLT),ADDLINE DEMO/ORD CHGVAR VAR(&MSG) VALUE('\''Enter an order'\'');SNDRCVF DSPF(DEMO/ORDF) FKEY(&K),ADDLINE DEMO/ORD SNDMSG got=&ITEM/&QTY/&K;SNDRCVF DSPF(DEMO/ORDF) FKEY(&K),ADDLINE DEMO/ORD SNDMSG again=&ITEM/&QTY/&K;SNDF DSPF(DEMO/ORDF);SNDMSG shown,CRTOBJ DEMO/BADF TEXT 30 2 x,CRTOBJ DEMO/BAD DCL VAR(&A) LEN(2);SNDRCVF DSPF(DEMO/BADF);SNDMSG bad-never,CRTOBJ DEMO/NOVAR IN NOPE 1 1 A2,CRTOBJ DEMO/BAD2 DCL VAR(&A) LEN(2);SNDRCVF DSPF(DEMO/NOVAR);SNDMSG bad2-never,SBMJOB SCRIPT DEMO/ORD,SBMJOB SCRIPT DEMO/BAD,SBMJOB SCRIPT DEMO/BAD2,RUNJOB *ALL,<ENTER>,12x,12,nut,<F3>,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-screens-test.img) -kernel $(TARGET)
	@grep -aF "$$(printf '\033[2J\033[1;30HOrder entry\033[3;2HItem:\033[3;10HBOLT__')" $(BUILD)/qemu-screens.log
	@grep -aF "$$(printf '\033[4;10H0___\033[6;2HEnter an order                \033[23;2HF3=Exit  F12=Cancel')" $(BUILD)/qemu-screens.log
	@grep -aF "Value must be a whole number (digits, optional -)." $(BUILD)/qemu-screens.log
	@grep -aE "^got=BOLT/12/ENTER.?$$" $(BUILD)/qemu-screens.log
	@grep -aF "$$(printf '\033[4;10H12__')" $(BUILD)/qemu-screens.log
	@grep -aE "^again=nut/12/F3.?$$" $(BUILD)/qemu-screens.log
	@grep -aF "Screen ended with ENTER." $(BUILD)/qemu-screens.log
	@grep -aF "Screen ended with F3." $(BUILD)/qemu-screens.log
	@grep -aE "^shown.?$$" $(BUILD)/qemu-screens.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-screens.log
	@grep -aF "Display file line 1 is not TEXT row col 'text', IN name row col An|Sn, or OUT name row col An|Sn" $(BUILD)/qemu-screens.log
	@grep -aF "Display file line 1: field needs a declared variable (name without &)." $(BUILD)/qemu-screens.log
	@! grep -aE "^bad2?-never" $(BUILD)/qemu-screens.log
	@grep -aF "Job 2 exit status: 0x00000004" $(BUILD)/qemu-screens.log
	@grep -aF "Job 3 exit status: 0x00000004" $(BUILD)/qemu-screens.log

.PHONY: check-concurrent-jobs
check-concurrent-jobs: $(TARGET) $(USER_SAMPLE)
	@# Concurrent script jobs (2026-12-06): RUNJOB *ALL MAXACT(3) interleaves
	@# the jobs step by step; DLYJOB and RCVDTAQ WAIT() give way, so the
	@# consumer receives what the producer sends while both are active.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-concurrent-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-concurrent.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTDTAQ DEMO/Q MAXLEN(20),CRTOBJ DEMO/CONS DCL VAR(&V) LEN(20);SNDMSG cons-wait;RCVDTAQ DTAQ(DEMO/Q) VAR(&V) WAIT(20);SNDMSG cons-got=&V,CRTOBJ DEMO/PROD SNDMSG prod-start;DLYJOB DLY(2);SNDDTAQ DEMO/Q hello;SNDMSG prod-sent,CRTOBJ DEMO/CNT SNDMSG c1;CALL sample;SNDMSG c2;SNDMSG c3,CRTOBJ DEMO/LATE DCL VAR(&V) LEN(20);RCVDTAQ DTAQ(DEMO/Q) VAR(&V) WAIT(1);MONMSG EXEC(SNDMSG late-empty),SBMJOB SCRIPT DEMO/CONS,SBMJOB SCRIPT DEMO/PROD,SBMJOB SCRIPT DEMO/CNT,SBMJOB SCRIPT DEMO/LATE,RUNJOB *ALL MAXACT(9),RUNJOB *ALL MAXACT(3),DSPJOB 1,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-concurrent-test.img) -kernel $(TARGET)
	@grep -aF "Usage: RUNJOB *ALL [MAXACT(1-4)]" $(BUILD)/qemu-concurrent.log
	@grep -aF "Running 4 script job(s), up to 3 at a time." $(BUILD)/qemu-concurrent.log
	@python3 -c 'import sys; t=open(sys.argv[1],errors="replace").read(); i=lambda w: t.index("\n"+w); ok=i("prod-start")<i("c1")<i("cons-wait")<i("c3")<i("late-empty")<i("prod-sent")<i("cons-got=hello"); print("order ok" if ok else "order wrong"); sys.exit(0 if ok else 1)' $(BUILD)/qemu-concurrent.log
	@grep -aE "^late-empty.?$$" $(BUILD)/qemu-concurrent.log
	@# A program step runs on the job's own stack (since 2026-12-14 in time
	@# slices, see check-side-by-side).
	@grep -aF "Program exit status: 0x00000000" $(BUILD)/qemu-concurrent.log
	@grep -aE "^RUNJOB \*ALL MAXACT finished: 4 job\(s\), at most 3 active at once, [0-9]+ turn\(s\) given way, [0-9]+ program time slice\(s\)\..?$$" $(BUILD)/qemu-concurrent.log
	@test "$$(grep -acE '^Job [1-4] exit status: 0x00000000' $(BUILD)/qemu-concurrent.log)" -eq 4
	@# Each job keeps its own log: DSPJOB 1 (the consumer) shows its lines
	@# only, so cons-got appears twice and the counter's c1 once.
	@test "$$(grep -acE '^cons-got=hello.?$$' $(BUILD)/qemu-concurrent.log)" -eq 2
	@test "$$(grep -acE '^c1.?$$' $(BUILD)/qemu-concurrent.log)" -eq 1

.PHONY: check-screens-block
check-screens-block: $(TARGET) $(USER_SAMPLE)
	@# Richer screens (2026-12-06): HI/RI/UL attributes, an SFL list of a
	@# record file paged with F7/F8, and MODE(*BLOCK) input (Tab and
	@# Shift-Tab move, typing replaces, Enter checks and submits all).
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-screens-block-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-screens-block.log \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB DEMO,CRTPF DEMO/IT FIELDS(N:S2 NAME:A10) KEYFLD(N),ADDRCD DEMO/IT VALUES(1 alpha),ADDRCD DEMO/IT VALUES(2 beta),ADDRCD DEMO/IT VALUES(3 gamma),ADDRCD DEMO/IT VALUES(4 delta),ADDRCD DEMO/IT VALUES(5 epsilon),CRTOBJ DEMO/BF TEXT 1 30 '\''Block entry'\'' HI;IN A 3 2 A6 UL;IN B 4 2 S4;OUT M 5 2 A20 RI,ADDLINE DEMO/BF SFL 7 2 DEMO/IT;TEXT 23 2 '\''F3=Exit  F7/F8=Page'\'',CRTOBJ DEMO/BS DCL VAR(&A) LEN(6) VALUE(abc);DCL VAR(&B) TYPE(*DEC) LEN(4) VALUE(5),ADDLINE DEMO/BS DCL VAR(&M) LEN(20) VALUE(note);DCL VAR(&K) LEN(5),ADDLINE DEMO/BS SNDRCVF DSPF(DEMO/BF) FKEY(&K) MODE(*BLOCK);SNDMSG got=&A/&B/&K,ADDLINE DEMO/BS SNDRCVF DSPF(DEMO/BF) FKEY(&K) MODE(*block);SNDMSG second=&A/&B/&K,CRTOBJ DEMO/BADS SFL 20 6 DEMO/IT,CRTOBJ DEMO/BADA TEXT 1 1 x XX,CRTOBJ DEMO/BX DCL VAR(&A) LEN(2);SNDRCVF DSPF(DEMO/BADS);SNDMSG bads-never,ADDLINE DEMO/BX SNDRCVF DSPF(DEMO/BADA),CRTOBJ DEMO/BY SNDRCVF DSPF(DEMO/BADA);SNDMSG bada-never,SBMJOB SCRIPT DEMO/BS,SBMJOB SCRIPT DEMO/BX,SBMJOB SCRIPT DEMO/BY,RUNJOB *ALL,<F8>,<F8>,xyz<TAB>,12x,34,<BTAB>,<F3>,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-screens-block-test.img) -kernel $(TARGET)
	@grep -aF "$$(printf '\033[1;30H\033[1mBlock entry\033[0m')" $(BUILD)/qemu-screens-block.log
	@grep -aF "$$(printf '\033[3;2H\033[4mabc___\033[0m')" $(BUILD)/qemu-screens-block.log
	@grep -aF "$$(printf '\033[5;2H\033[7mnote                \033[0m')" $(BUILD)/qemu-screens-block.log
	@grep -aF "$$(printf '\033[7;1H\033[2K01alpha')" $(BUILD)/qemu-screens-block.log
	@grep -aF "$$(printf '\033[8;1H\033[2K02beta')" $(BUILD)/qemu-screens-block.log
	@grep -aF "$$(printf '\033[9;71HMore...')" $(BUILD)/qemu-screens-block.log
	@grep -aF "$$(printf '\033[7;1H\033[2K03gamma')" $(BUILD)/qemu-screens-block.log
	@grep -aF "$$(printf '\033[7;1H\033[2K05epsilon')" $(BUILD)/qemu-screens-block.log
	@grep -aF "$$(printf '\033[9;71HBottom')" $(BUILD)/qemu-screens-block.log
	@grep -aF "Value must be a whole number (digits, optional -)." $(BUILD)/qemu-screens-block.log
	@grep -aE "^got=xyz/34/ENTER.?$$" $(BUILD)/qemu-screens-block.log
	@grep -aE "^second=xyz/34/F3.?$$" $(BUILD)/qemu-screens-block.log
	@grep -aF "is not SFL row rows lib/file [SELECT opt key] (rows 1-23, row + rows at most 24, one list," $(BUILD)/qemu-screens-block.log
	@grep -aF "then HI, RI or UL)." $(BUILD)/qemu-screens-block.log
	@! grep -aE "^bad[sa]-never" $(BUILD)/qemu-screens-block.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-screens-block.log
	@grep -aF "Job 2 exit status: 0x00000004" $(BUILD)/qemu-screens-block.log
	@grep -aF "Job 3 exit status: 0x00000004" $(BUILD)/qemu-screens-block.log

.PHONY: check-network
check-network: $(TARGET) $(USER_SAMPLE)
	@# Networking (2026-12-06): the pSeries virtual LAN driver and the small
	@# IPv4 stack. The guest pings QEMU's user-mode gateway and DNS address,
	@# and tools/net_udp_check.py sends datagrams through a host forward to
	@# the guest's UDP echo port while the console test runs.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-network-test.img --program sample=$(USER_SAMPLE)
	@PORT=$$(python3 -c 'import socket; s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/net_udp_check.py --port $$PORT --timeout 90 > $(BUILD)/qemu-network-udp.log 2>&1 & \
	UDP=$$!; \
	python3 tools/qemu_console_check.py --log $(BUILD)/qemu-network.log \
		--timeout 150 --choices '1,learnme,learnme,PING 10.0.2.2,PING 10.0.2.3 COUNT(2),PING 10.0.2,PING 10.0.2.2 COUNT(11),NETSTAT,SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=udp:127.0.0.1:$$PORT-:7 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-network-test.img) -kernel $(TARGET); \
	STATUS=$$?; wait $$UDP; UDP_STATUS=$$?; cat $(BUILD)/qemu-network-udp.log; \
	test $$STATUS -eq 0 && test $$UDP_STATUS -eq 0
	@grep -aF "Network: virtual LAN up, address 10.0.2.15" $(BUILD)/qemu-network.log
	@grep -aF "PING 10.0.2.2: 3 of 3 replies." $(BUILD)/qemu-network.log
	@grep -aF "PING 10.0.2.3: 2 of 2 replies." $(BUILD)/qemu-network.log
	@grep -aE "^Echo 3: reply from 10\.0\.2\.2 in [0-9]+ us" $(BUILD)/qemu-network.log
	@test "$$(grep -acF 'Usage: PING a.b.c.d [COUNT(1-10)]' $(BUILD)/qemu-network.log)" -eq 2
	@grep -aE "^Interface: virtual LAN, MAC ([0-9a-f]{2}:){5}[0-9a-f]{2}" $(BUILD)/qemu-network.log
	@grep -aE "^  ARP replies: [1-9][0-9]*, pings answered: 0, UDP echoed: [1-9]" $(BUILD)/qemu-network.log
	@grep -aE "^  Frames in: [0-9]+, out: [0-9]+, dropped: 0" $(BUILD)/qemu-network.log

.PHONY: check-remote-console
check-remote-console: $(TARGET) $(USER_SAMPLE)
	@# Remote console (2026-12-06): TCP port 23 in the guest, reached through
	@# a QEMU host forward. tools/net_session_check.py signs on and runs
	@# commands over TCP (reconnecting once, and checking that a second
	@# connection is turned away); the serial console shows the same session.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-remote-test.img --program sample=$(USER_SAMPLE)
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/net_session_check.py --log $(BUILD)/qemu-remote.log --serial-log $(BUILD)/qemu-remote-serial.log --port $$PORT \
		--timeout 150 --choices '1,learnme,learnme,CRTLIB NETLIB,<RECONNECT>,nope,learnme,WRKLIB,HELP,NETSTAT,SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:23 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-remote-test.img) -kernel $(TARGET)
	@test "$$(grep -acF 'Remote console connected from 10.0.2.2 (it shares this console).' $(BUILD)/qemu-remote.log)" -eq 2
	@grep -aF "Remote console closed by 10.0.2.2." $(BUILD)/qemu-remote-serial.log
	@grep -aF "Console locked: a remote connection arrived while STUDENT is signed on." $(BUILD)/qemu-remote.log
	@test "$$(grep -acF 'Invalid password.' $(BUILD)/qemu-remote.log)" -eq 1
	@grep -aF "Console unlocked." $(BUILD)/qemu-remote.log
	@grep -aF "Profile selected: STUDENT" $(BUILD)/qemu-remote.log
	@grep -aF "Library created." $(BUILD)/qemu-remote.log
	@grep -aE "^  NETLIB.?$$" $(BUILD)/qemu-remote.log
	@grep -aF "DSPMSGD lists the message IDs and severities of command failures." $(BUILD)/qemu-remote.log
	@grep -aF "  Remote console: connected, connections so far: 2" $(BUILD)/qemu-remote.log
	@grep -aF "Open400i> SIGNOFF" $(BUILD)/qemu-remote-serial.log
	@grep -aF "Boot halted by selection" $(BUILD)/qemu-remote.log

.PHONY: check-sql
check-sql: $(TARGET) $(USER_SAMPLE)
	@# SQL subset (2026-12-06), used the way the M5 goal reads: a client on
	@# the remote console (TCP) creates and queries a small database, uses
	@# transactions, saves the library, empties the table and restores it.
	@# Script jobs own their transactions (commit, rollback at job end).
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-sql-test.img --program sample=$(USER_SAMPLE)
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/net_session_check.py --log $(BUILD)/qemu-sql.log --serial-log $(BUILD)/qemu-sql-serial.log --port $$PORT \
		--timeout 200 --separator '|' --choices '1|learnme|learnme|CRTLIB SHOP|CRTLIB BKUP|SQL CREATE TABLE SHOP/ITEMS (ID INT PRIMARY KEY, NAME CHAR(12), PRICE DECIMAL(7), ADDED DATE)|SQL INSERT INTO SHOP/ITEMS VALUES (1, '\''apple'\'', 120, '\''2026-12-01'\''), (2, '\''bread'\'', 250, '\''2026-12-02'\''), (3, '\''cheese'\'', 990, '\''2026-12-03'\'')|SQL INSERT INTO SHOP/ITEMS (ID, NAME, ADDED) VALUES (4, '\''it'\'''\''s'\'', '\''2026-12-04'\'')|SQL SELECT * FROM SHOP/ITEMS|SQL SELECT NAME, PRICE FROM SHOP/ITEMS WHERE PRICE > 100 AND PRICE < 900 OR NAME LIKE '\''i%'\'' ORDER BY PRICE DESC|SQL SELECT COUNT(*), SUM(PRICE), AVG(PRICE), MAX(NAME) FROM SHOP/ITEMS|SQL INSERT INTO SHOP/ITEMS VALUES (1, '\''dup'\'', 1, '\''2026-12-01'\'')|SQL INSERT INTO SHOP/ITEMS VALUES (5, '\''bad'\'', 1, '\''2026-02-30'\'')|SQL BEGIN|SQL UPDATE SHOP/ITEMS SET PRICE = PRICE + 5 WHERE ID <= 2|SQL DELETE FROM SHOP/ITEMS WHERE ID = 3|SQL SELECT COUNT(*) FROM SHOP/ITEMS|SQL ROLLBACK|SQL BEGIN|SQL UPDATE SHOP/ITEMS SET PRICE = PRICE * 2 WHERE NAME = '\''apple'\''|SQL COMMIT|SQL SELECT ID, PRICE FROM SHOP/ITEMS WHERE ID = 1|SQL UPDATE SHOP/ITEMS SET ID = 2 WHERE ID = 1|SQL SELECT X FROM SHOP/ITEMS|SAVLIB LIB(SHOP) SAVF(BKUP/SHOPSAV)|SQL DELETE FROM SHOP/ITEMS|SQL SELECT COUNT(*) FROM SHOP/ITEMS|RSTLIB SAVF(BKUP/SHOPSAV)|SQL SELECT ID, NAME FROM SHOP/ITEMS ORDER BY ID DESC FETCH FIRST 2 ROWS ONLY|CRTOBJ SHOP/J1 SQL BEGIN;SQL INSERT INTO SHOP/ITEMS VALUES (8, '\''job8'\'', 8, '\''2026-12-08'\'');SQL COMMIT|CRTOBJ SHOP/J2 SQL BEGIN;SQL INSERT INTO SHOP/ITEMS VALUES (9, '\''job9'\'', 9, '\''2026-12-09'\'')|CRTOBJ SHOP/J3 SQL SELECT COUNT(*) FROM SHOP/ITEMS|SBMJOB SCRIPT SHOP/J1|SBMJOB SCRIPT SHOP/J2|RUNJOB|RUNJOB|SQL SELECT ID FROM SHOP/ITEMS WHERE ID > 4|SQL BEGIN|SBMJOB SCRIPT SHOP/J3|RUNJOB|SQL ROLLBACK|SQL BEGIN|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:23 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-sql-test.img) -kernel $(TARGET)
	@tr -d '\r' < $(BUILD)/qemu-sql.log > $(BUILD)/qemu-sql.log.txt
	@grep -aF "File created; room for 3358 records." $(BUILD)/qemu-sql.log.txt
	@grep -aF "3 rows inserted." $(BUILD)/qemu-sql.log.txt
	@grep -aE "^        4  it's                0  2026-12-04$$" $(BUILD)/qemu-sql.log.txt
	@grep -aE "^bread             250$$" $(BUILD)/qemu-sql.log.txt
	@grep -aE "^it's                0$$" $(BUILD)/qemu-sql.log.txt
	@grep -aE "^COUNT\(\*\)      SUM\(PRICE\)    AVG\(PRICE\)    MAX\(NAME\)$$" $(BUILD)/qemu-sql.log.txt
	@grep -aE "^4             1360          340.00        it's$$" $(BUILD)/qemu-sql.log.txt
	@grep -aF "Duplicate key: a row with that primary key exists." $(BUILD)/qemu-sql.log.txt
	@grep -aF "Column ADDED needs a date 'YYYY-MM-DD'." $(BUILD)/qemu-sql.log.txt
	@grep -aF "Transaction rolled back: 3 row changes dropped." $(BUILD)/qemu-sql.log.txt
	@grep -aE "^3$$" $(BUILD)/qemu-sql.log.txt
	@grep -aF "Transaction committed: 1 row change." $(BUILD)/qemu-sql.log.txt
	@grep -aE "^        1      240$$" $(BUILD)/qemu-sql.log.txt
	@grep -aF "Duplicate key: the update would repeat a primary key." $(BUILD)/qemu-sql.log.txt
	@grep -aF "No column X in that table." $(BUILD)/qemu-sql.log.txt
	@grep -aF "4 rows deleted." $(BUILD)/qemu-sql.log.txt
	@grep -aE "^0$$" $(BUILD)/qemu-sql.log.txt
	@grep -aE "^        4  it's$$" $(BUILD)/qemu-sql.log.txt
	@grep -aE "^        3  cheese$$" $(BUILD)/qemu-sql.log.txt
	@grep -aF "Open SQL transaction rolled back." $(BUILD)/qemu-sql.log.txt
	@grep -aE "^        8$$" $(BUILD)/qemu-sql.log.txt
	@! grep -aE "^        9$$" $(BUILD)/qemu-sql.log.txt
	@grep -aF "Another job has an SQL transaction open; try again later." $(BUILD)/qemu-sql.log.txt
	@grep -aF "Transaction rolled back: 0 row changes dropped." $(BUILD)/qemu-sql.log.txt
	@grep -aF "Open SQL transaction rolled back." $(BUILD)/qemu-sql-serial.log

.PHONY: check-5250
check-5250: $(TARGET) $(USER_SAMPLE)
	@# 5250 sessions (2026-12-06): TCP port 5250 in the guest. tools/tn5250_check.py
	@# is a small 5250 emulator: it negotiates Telnet 5250 and answers each
	@# screen (Write To Display + Read MDT Fields) by filling its input fields
	@# or pressing an attention key. The sign-on password is a non-display
	@# field; a display file (SNDRCVF) becomes one 5250 screen with all its
	@# input fields, paged with F7/F8 and ended with Enter or F3.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-5250-test.img --program sample=$(USER_SAMPLE)
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-5250.log --serial-log $(BUILD)/qemu-5250-serial.log --port $$PORT \
		--timeout 150 --choices '1|learnme|learnme|1|1|<ENTER>|<F12>|<F12>|4|2|<F3>|CRTLIB DEMO|CRTPF DEMO/IT FIELDS(N:S2 NAME:A10) KEYFLD(N)|ADDRCD DEMO/IT VALUES(1 alpha)|ADDRCD DEMO/IT VALUES(2 beta)|ADDRCD DEMO/IT VALUES(3 gamma)|ADDRCD DEMO/IT VALUES(4 delta)|ADDRCD DEMO/IT VALUES(5 epsilon)|CRTOBJ DEMO/BF TEXT 1 30 '\''Block entry'\'' HI;IN A 3 2 A6 UL|ADDLINE DEMO/BF IN B 4 2 S4;OUT M 5 2 A20 RI|ADDLINE DEMO/BF SFL 7 2 DEMO/IT;TEXT 23 2 '\''F3=Exit  F7/F8=Page'\''|CRTOBJ DEMO/BS DCL VAR(&A) LEN(6) VALUE(abc)|ADDLINE DEMO/BS DCL VAR(&B) TYPE(*DEC) LEN(4) VALUE(5)|ADDLINE DEMO/BS DCL VAR(&M) LEN(20) VALUE(note);DCL VAR(&K) LEN(5)|ADDLINE DEMO/BS SNDRCVF DSPF(DEMO/BF) FKEY(&K) MODE(*BLOCK)|ADDLINE DEMO/BS SNDMSG got=&A/&B/&K|ADDLINE DEMO/BS SNDRCVF DSPF(DEMO/BF) FKEY(&K)|ADDLINE DEMO/BS SNDMSG second=&A/&B/&K|SBMJOB SCRIPT DEMO/BS|RUNJOB *ALL|<F8>|<F8>|xyz<TAB>12x|<TAB>34|<F3>|NETSTAT|MENU|1|1|5|5|<ENTER>|<F12>|<F12>|3|2|STUDENT<TAB>hello from the send screen|<ENTER>|1|5|<ENTER>|4|<F3>|<F12>|2|2|5|<ENTER>|<F3>|<F12>|8|<ENTER>|9|<ENTER>|90' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-5250-test.img) -kernel $(TARGET)
	@grep -aF "fields [(12, 46, 10, 36), (13, 46, 32, 39)]" $(BUILD)/qemu-5250.log
	@grep -aF "MIT License. Copyright (c) 2026 Mihai-Nicolae Popescu. See About, option 8." $(BUILD)/qemu-5250.log
	@grep -aE "^ +Sign On$$" $(BUILD)/qemu-5250.log
	@test "$$(grep -acE '^ MAIN +Open400i Main Menu +System: OPEN400I$$' $(BUILD)/qemu-5250.log)" -eq 8
	@grep -aF "About Open400i, version $(VERSION)" $(BUILD)/qemu-5250.log
	@grep -aF "Source: https://github.com/MikeWylde/Open400i (MIT License)" $(BUILD)/qemu-5250.log
	@grep -aF "Profile: https://www.linkedin.com/in/popescumihai92/" $(BUILD)/qemu-5250.log
	@grep -aF "you can support this project and donate here:" $(BUILD)/qemu-5250.log
	@grep -aF "    https://revolut.me/mihain2n2" $(BUILD)/qemu-5250.log
	@grep -aF "this one is drawn on the system console." $(BUILD)/qemu-5250.log
	@grep -aE "^ LIBOBJ +Libraries and Objects" $(BUILD)/qemu-5250.log
	@grep -aE "^ WRKLIB +Work with Libraries +System: OPEN400I$$" $(BUILD)/qemu-5250.log
	@grep -aE "^ +\(No entries\)$$" $(BUILD)/qemu-5250.log
	@grep -aE "^      DEMO$$" $(BUILD)/qemu-5250.log
	@grep -aE "^ Type options, press Enter\. +Library: DEMO$$" $(BUILD)/qemu-5250.log
	@grep -aE "^> DSPOBJ DEMO/[A-Z]+$$" $(BUILD)/qemu-5250.log
	@grep -aE "^ SNDMSG +Send a Message +System: OPEN400I$$" $(BUILD)/qemu-5250.log
	@grep -aF "> SNDMSG TOUSR(STUDENT) hello from the send screen" $(BUILD)/qemu-5250.log
	@grep -aF -- "--- message waiting light on" $(BUILD)/qemu-5250.log
	@grep -aF "New messages are waiting: Messages menu, option 1." $(BUILD)/qemu-5250.log
	@grep -aE "^    \* STUDENT   hello from the send screen$$" $(BUILD)/qemu-5250.log
	@grep -aE "^ DSPMSG +Message Details" $(BUILD)/qemu-5250.log
	@grep -aF "1 message removed." $(BUILD)/qemu-5250.log
	@grep -aE "^ WRKJOBH +Work with Job History" $(BUILD)/qemu-5250.log
	@grep -aE "^      1 DEMO/BS status=0x00000000 " $(BUILD)/qemu-5250.log
	@# Option 5 shows job 1's log again: its summary line, after the one RUNJOB printed.
	@test "$$(grep -ac '^8 command(s) run.$$' $(BUILD)/qemu-5250.log)" -eq 2
	@grep -aF "Press Enter to continue." $(BUILD)/qemu-5250.log
	@grep -aE "^ ===> SQL SELECT \* FROM$$" $(BUILD)/qemu-5250.log
	@grep -aF "Complete the command, then press Enter." $(BUILD)/qemu-5250.log
	@grep -aF "Profile selected: STUDENT" $(BUILD)/qemu-5250.log
	@grep -aF "fields [(3, 2, 6, 36), (4, 2, 4, 36)]" $(BUILD)/qemu-5250.log
	@grep -aE "^ note$$" $(BUILD)/qemu-5250.log
	@grep -aE "^03gamma$$" $(BUILD)/qemu-5250.log
	@grep -aE "^05epsilon$$" $(BUILD)/qemu-5250.log
	@grep -aF "Value must be a whole number (digits, optional -)." $(BUILD)/qemu-5250.log
	@grep -aF "got=xyz/34/ENTER" $(BUILD)/qemu-5250-serial.log
	@grep -aE "^second=xyz/34/F3$$" $(BUILD)/qemu-5250.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-5250.log
	@grep -aF "  Remote console: 5250 session, connections so far: 1" $(BUILD)/qemu-5250.log
	@grep -aF "> SIGNOFF" $(BUILD)/qemu-5250-serial.log
	@grep -aF "Boot halted by selection" $(BUILD)/qemu-5250-serial.log

# ============================================================================
# THE C COMPILER (occ, languages/c)
# ============================================================================
# occ is Open400i's own C compiler (2026-12-06): it writes PPC64 ELF
# programs directly. occ-host is a build of it for the development machine;
# occ.elf is occ compiled by occ-host for Open400i, with the headers and the
# C library built in (occ-builtin.c). It runs there as the catalog program
# OCC behind CRTBNDC.
OCC_DIR = languages/c
OCC_SOURCES = $(OCC_DIR)/lex.c $(OCC_DIR)/pp.c $(OCC_DIR)/type.c $(OCC_DIR)/parse.c \
	$(OCC_DIR)/gen.c $(OCC_DIR)/main.c $(OCC_DIR)/link.c
OCC_LIBRARY = $(wildcard $(OCC_DIR)/include/*.h $(OCC_DIR)/include/sys/*.h $(OCC_DIR)/lib/*.c)

$(BUILD)/occ-builtin.c: $(OCC_LIBRARY) $(OCC_DIR)/mkbuiltin.py | $(BUILD)
	@python3 $(OCC_DIR)/mkbuiltin.py $@

$(BUILD)/occ-host: $(OCC_SOURCES) $(OCC_DIR)/occ.h $(BUILD)/occ-builtin.c | $(BUILD)
	$(HOST_CC) -std=gnu11 -O1 -Wall -Wno-unused-function -I$(OCC_DIR) \
		-DOCC_BASE=\"$(CURDIR)/$(OCC_DIR)\" -o $@ $(OCC_SOURCES) $(BUILD)/occ-builtin.c

$(BUILD)/occ.elf: $(BUILD)/occ-host $(OCC_SOURCES) $(OCC_DIR)/occ.h $(BUILD)/occ-builtin.c
	$(BUILD)/occ-host -I$(OCC_DIR) -DOCC_BASE='"<builtin>"' -o $@ $(OCC_SOURCES) $(BUILD)/occ-builtin.c

$(BUILD)/occ-basic.elf: $(OCC_DIR)/tests/basic.c $(BUILD)/occ-host
	$(BUILD)/occ-host -o $@ $<

$(BUILD)/occ-float.elf: $(OCC_DIR)/tests/float.c $(BUILD)/occ-host
	$(BUILD)/occ-host -o $@ $<

$(BUILD)/occ-hello.elf: $(OCC_DIR)/examples/hello.c $(BUILD)/occ-host
	$(BUILD)/occ-host -o $@ $<

# The occ language and floating-point checks run as catalog programs. Then
# CRTBNDC compiles hello.c inside Open400i and CALL runs it; the line editor
# writes a file that DSPSTMF shows and DLTSTMF deletes; and occ compiles
# itself inside Open400i (from occ.lst). That copy must be byte-for-byte the
# host-built occ.elf, and the HI.PGM it writes the host-built hello.
OCC_CHECK_FILES = --file hello.c=$(OCC_DIR)/examples/hello.c \
	$(foreach f,lex.c pp.c type.c parse.c gen.c main.c link.c occ.h,--file $(f)=$(OCC_DIR)/$(f)) \
	--file builtin.c=$(BUILD)/occ-builtin.c --file occ.lst=$(BUILD)/occ.lst

.PHONY: check-occ
check-occ: $(TARGET) $(BUILD)/occ.elf $(BUILD)/occ-basic.elf $(BUILD)/occ-float.elf $(BUILD)/occ-hello.elf
	@printf '%s\n' '-DOCC_BASE="<builtin>"' 'lex.c pp.c type.c parse.c gen.c main.c link.c builtin.c' > $(BUILD)/occ.lst
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-occ-test.img --program OCCBASIC=$(BUILD)/occ-basic.elf \
		--program OCCFLOAT=$(BUILD)/occ-float.elf --program OCC=$(BUILD)/occ.elf $(OCC_CHECK_FILES)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-occ.log --timeout 600 --separator '|' \
		--choices '1|learnme|learnme|CALL OCCBASIC|CALL OCCFLOAT|CRTBNDC PGM(HELLO) SRCSTMF(hello.c)|CALL HELLO PARM(Open400i-check)|EDTSTMF note.txt|A|first line|second line|.|I 2|inserted|.|L|X|DSPSTMF note.txt|CRTBNDC PGM(OCC2) SRCSTMF(occ.lst)|CALL OCC2 PARM(-o HI.PGM hello.c)|CALL HI|WRKSTMF|DLTSTMF note.txt|DSPSTMF note.txt|0' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-occ-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-occ.log; \
	grep -aF "Stream files mounted" $$L; \
	grep -aE "^occ checks: [0-9]+ run, 0 failed.?$$" $$L; \
	grep -aE "^occ float checks: [0-9]+ run, 0 failed.?$$" $$L; \
	grep -aF "Compiling hello.c into program HELLO (stream file HELLO.PGM)." $$L; \
	grep -aF "Hello, Open400i-check, from a program compiled inside Open400i!" $$L; \
	grep -aF "  5 squared is 25" $$L; \
	test "$$(grep -acF "Hello, Open400i, from a program compiled inside Open400i!" $$L)" -eq 1; \
	grep -aF "Saved 32 bytes." $$L; \
	grep -aE "^   2  inserted.?$$" $$L; \
	grep -aF "Stream file deleted." $$L; \
	grep -aF "  (no such stream file)" $$L; \
	grep -aF "OCC2.PGM" $$L; \
	test "$$(grep -ac "exit status: 0x00000000" $$L)" -eq 7; \
	grep -aF "Timer interrupt OK" $$L; \
	python3 tools/stream_files.py $(BUILD)/qemu-occ-test.img get OCC2.PGM $(BUILD)/occ-from-guest.elf; \
	cmp $(BUILD)/occ-from-guest.elf $(BUILD)/occ.elf; \
	python3 tools/stream_files.py $(BUILD)/qemu-occ-test.img get HI.PGM $(BUILD)/occ-hello-from-guest.elf; \
	cmp $(BUILD)/occ-hello-from-guest.elf $(BUILD)/occ-hello.elf; \
	echo "occ compiled itself inside Open400i: identical to the host build"

# ============================================================================
# COBOL (GnuCOBOL built with occ, languages/cobol)
# ============================================================================
# `make cobol` fetches GnuCOBOL 3.2 and GMP 6.3.0 from ftp.gnu.org (SHA-256
# checked; TARBALLS=dir takes them from a folder instead), builds them with
# the cross compiler to learn the compile commands, and then compiles every
# file again with occ. build/cobol/out/files.txt lists the stream files an
# Open400i disk needs: COBC.PGM (cobc), cobol/libcob.a, cobol/libgmp.a,
# headers, the default configuration and cobol/cobol.lst.
COBOL_OUT = $(BUILD)/cobol/out
COBOL_FILES = $(COBOL_OUT)/files.txt
COBOL_EXAMPLES = languages/cobol/examples

$(COBOL_FILES): $(BUILD)/occ-host languages/cobol/build_cobol.py languages/cobol/config_open400i.py \
		languages/cobol/open400i_call.c languages/cobol/open400i_fileio.c \
		languages/cobol/open400i_sql.c languages/cobol/open400i_screen.c languages/sql/o4sql.h
	python3 languages/cobol/build_cobol.py $(BUILD)/occ-host $(BUILD) $(if $(TARBALLS),--tarballs $(TARBALLS))

.PHONY: cobol
cobol: $(COBOL_FILES)

# CRTBNDCBL compiles two COBOL programs inside Open400i (cobc writes C, occ
# compiles it with libcob), and CALL runs them: decimal arithmetic, edited
# pictures, a table, a sequential stream file written and read back, STRING,
# INSPECT and intrinsic functions. A missing source ends in cobc's message.
.PHONY: check-cobol
check-cobol: $(TARGET) $(BUILD)/occ.elf $(COBOL_FILES) $(BUILD)/rpg/out/files.txt
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-cobol-test.img --program OCC=$(BUILD)/occ.elf \
		$$(sed 's/^/--file /' $(COBOL_FILES)) $$(sed 's/^/--file /' $(BUILD)/rpg/out/files.txt) \
		--file hello.cob=$(COBOL_EXAMPLES)/hello.cob --file orders.cob=$(COBOL_EXAMPLES)/orders.cob \
		--file ask.cob=$(COBOL_EXAMPLES)/ask.cob --file copyuse.cob=$(COBOL_EXAMPLES)/copyuse.cob \
		--file CUSTREC.cpy=$(COBOL_EXAMPLES)/CUSTREC.cpy --file parms.cob=$(COBOL_EXAMPLES)/parms.cob \
		--file callcob.cob=$(COBOL_EXAMPLES)/callcob.cob \
		--file undefined_name.cob=languages/cobol/tests/undefined_name.cob \
		--file addtax.rpgle=languages/rpg/examples/addtax.rpgle \
		--file taxlog.rpgle=languages/rpg/examples/taxlog.rpgle
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-cobol.log --timeout 900 --separator '|' \
		--choices '1|learnme|learnme|CRTBNDCBL PGM(HELLO) SRCSTMF(hello.cob)|CALL HELLO|CRTBNDCBL PGM(ORDERS) SRCSTMF(orders.cob)|CALL ORDERS|DSPSTMF orders.dat|CRTBNDCBL PGM(NONE) SRCSTMF(missing.cob)|CRTBNDCBL PGM(ASK) SRCSTMF(ask.cob)|CALL ASK|Grace|41|CRTBNDCBL PGM(COPYUSE) SRCSTMF(copyuse.cob)|CALL COPYUSE|CRTBNDCBL PGM(PARMS) SRCSTMF(parms.cob)|CALL PARMS PARM(Ada 42)|CRTBNDCBL PGM(UNDEF) SRCSTMF(undefined_name.cob)|CRTBNDRPG PGM(ADDTAX) SRCSTMF(addtax.rpgle)|CRTBNDRPG PGM(TAXLOG) SRCSTMF(taxlog.rpgle)|CRTBNDCBL PGM(CALLCOB) SRCSTMF(callcob.cob)|CALL CALLCOB|0' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-cobol-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-cobol.log; \
	grep -aF "Compiling hello.cob into program HELLO, step 1 of 2" $$L; \
	grep -aF "Step 2 of 2: occ compiles HELLO.c into HELLO.PGM." $$L; \
	grep -aF "Hello from COBOL on Open400i" $$L; \
	grep -aE "^Total: +183\.75.?$$" $$L; \
	grep -aE "^Divided by 7: +26\.25.?$$" $$L; \
	grep -aF "Wrote orders.dat, status 00" $$L; \
	grep -aE "^DISKETTE +x0010 = +.25\.00.?$$" $$L; \
	grep -aE "^TERMINAL +x0002 = +.2,500\.00.?$$" $$L; \
	grep -aE "^PRINTER RIB +x0005 = +.19\.95.?$$" $$L; \
	grep -aE "^Orders read: 003  grand total: +.2,544\.95.?$$" $$L; \
	grep -aF "OPEN400I RUNS COBOL" $$L; \
	grep -aF "Square root of 2: 1.41421356" $$L; \
	grep -aF "TERMINAL    00020125000" $$L; \
	grep -aF "COBOL compile failed in cobc" $$L; \
	grep -aF "Hello Grace, next year you will be 42." $$L; \
	grep -aE "^Copybook record: ADA +1234\.50.?$$" $$L; \
	test "$$(grep -ac "^Parameters: 02" $$L)" -eq 2; \
	test "$$(grep -aEc "^Parameter: Ada.?$$" $$L)" -eq 2; \
	test "$$(grep -aEc "^Parameter: 42.?$$" $$L)" -eq 2; \
	grep -aF "error: 'NOWHERE' is not defined" $$L; \
	test "$$(grep -ac "COBOL compile failed in cobc" $$L)" -eq 2; \
	grep -aF "DSPLY  TAXLOG: zone A at 20.00%" $$L; \
	grep -aE "^After ADDTAX, amount: +120\.00.?$$" $$L; \
	grep -aE "^Rate used: +20\.00.?$$" $$L; \
	grep -aF "Return code: +000000000" $$L; \
	grep -aF "NOSUCH is not a program" $$L; \
	test "$$(grep -ac "exit status: 0x00000000" $$L)" -eq 22; \
	grep -aF "Timer interrupt OK" $$L; \
	echo "COBOL compiled and ran inside Open400i"

# COBOL INDEXED, RELATIVE and SEQUENTIAL files on record files: a keyed
# physical file, a logical file over it (another key), and file status when
# a program does not fit the file (examples/custfile.cob, tests/file_status.cob).
.PHONY: check-cobol-files
check-cobol-files: $(TARGET) $(BUILD)/occ.elf $(COBOL_FILES)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-cobfile-test.img --program OCC=$(BUILD)/occ.elf \
		$$(sed 's/^/--file /' $(COBOL_FILES)) --file custfile.cob=$(COBOL_EXAMPLES)/custfile.cob \
		--file file_status.cob=languages/cobol/tests/file_status.cob
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-cobfile.log --timeout 900 --separator '|' \
		--choices '1|learnme|learnme|CRTLIB SHOP|CRTPF SHOP/CUST FIELDS(ID:A5 NAME:A12 BAL:S7) KEYFLD(ID)|CRTLF SHOP/CUSTNAME PFILE(SHOP/CUST) KEYFLD(NAME)|CRTBNDCBL PGM(CUSTFILE) SRCSTMF(custfile.cob)|CALL CUSTFILE|DSPPFM SHOP/CUST|CRTBNDCBL PGM(FILESTAT) SRCSTMF(file_status.cob)|CALL FILESTAT|0' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-cobfile-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-cobfile.log; \
	grep -aF "OPEN I-O: 00" $$L; \
	grep -aF "WRITE: 00" $$L; \
	grep -aF "WRITE same key: 22" $$L; \
	grep -aF "READ C0002: 00 Linus" $$L; \
	grep -aF "READ C0009: invalid key 23" $$L; \
	test "$$(grep -a "^Next: " $$L | cut -c7-11 | tr '\n' ' ')" = "C0002 C0003 C0004 "; \
	grep -aF "End of file: 10" $$L; \
	grep -aF "REWRITE: 00" $$L; \
	grep -aF "DELETE: 00" $$L; \
	grep -aF "DELETE again: 23" $$L; \
	grep -aF "Last: C0003 00" $$L; \
	grep -aF "Before it: C0002 00" $$L; \
	test "$$(grep -aA3 "^By name, through" $$L | grep -aoE "C000[0-9]" | tr -d '\n')" = C0001C0003C0002; \
	grep -aF "Name starting Li: Linus        00" $$L; \
	grep -aF "READ Grace by name: C0003 00" $$L; \
	grep -aF "RRN 2: C0001Ada         0000125 00" $$L; \
	grep -aF "RRN 4: deleted, 23" $$L; \
	grep -aF "WRITE RRN 6: 24" $$L; \
	grep -aF "WRITE RRN 5: 00" $$L; \
	test "$$(grep -a "^Arrival order: " $$L | cut -c16-20 | tr -d '\n')" = C0003C0001C0002C0005; \
	grep -aF "File SHOP/CUST: RCDLEN(24) KEYLEN(5), 4 records, 1 deleted" $$L; \
	grep -aF "No such file: 35" $$L; \
	grep -aF "Optional, missing: 05" $$L; \
	grep -aF "Read it: 10" $$L; \
	grep -aF "Record length 20: 39" $$L; \
	grep -aF "Key not the file's: 39" $$L; \
	test "$$(grep -ac "exit status: 0x00000000" $$L)" -eq 6; \
	grep -aF "Timer interrupt OK" $$L; \
	echo "COBOL files on record files OK"

# ============================================================================
# Embedded SQL for COBOL and RPG (languages/sql)
# ============================================================================
# sqlpre turns EXEC SQL into calls of the SQL run-time (o4sql.h, compiled
# into libcob.a and librpg.a); `make sql` compiles it with occ into
# SQLPRE.PGM. CRTSQLCBL and CRTSQLRPG run sqlpre, then cobc or rpgc, then occ.
SQL_DIR = languages/sql
SQL_FILES = $(BUILD)/sql/out/files.txt

$(SQL_FILES): $(BUILD)/occ-host $(SQL_DIR)/sqlpre.c $(SQL_DIR)/build_sql.py
	python3 $(SQL_DIR)/build_sql.py $(BUILD)/occ-host $(BUILD)

.PHONY: sql
sql: $(SQL_FILES)

# CRTSQLCBL and CRTSQLRPG compile the examples inside Open400i and CALL runs
# them: SQL tables made, changed and read through host variables, SELECT
# INTO, a cursor, SQLCODE and SQLSTATE, and a transaction rolled back. The
# precompiler refuses WHENEVER (tests/whenever.rpgle).
.PHONY: check-sql-programs
check-sql-programs: $(TARGET) $(BUILD)/occ.elf $(COBOL_FILES) $(RPG_FILES) $(SQL_FILES)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-sqlpgm-test.img --program OCC=$(BUILD)/occ.elf \
		$$(sed 's/^/--file /' $(COBOL_FILES)) $$(sed 's/^/--file /' $(RPG_FILES)) \
		$$(sed 's/^/--file /' $(SQL_FILES)) \
		--file custsql.cob=$(SQL_DIR)/examples/custsql.cob --file ordsql.rpgle=$(SQL_DIR)/examples/ordsql.rpgle \
		--file whenever.rpgle=$(SQL_DIR)/tests/whenever.rpgle
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-sqlpgm.log --timeout 1200 --separator '|' \
		--choices '1|learnme|learnme|CRTLIB SQLDEMO|CRTSQLCBL PGM(CUSTSQL) SRCSTMF(custsql.cob)|CALL CUSTSQL|CRTSQLRPG PGM(ORDSQL) SRCSTMF(ordsql.rpgle)|CALL ORDSQL|CRTSQLRPG PGM(BADSQL) SRCSTMF(whenever.rpgle)|0' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-sqlpgm-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-sqlpgm.log; \
	grep -aF "Step 3 of 3: occ compiles CUSTSQL.c into CUSTSQL.PGM." $$L; \
	grep -aF "sqlpre: CUSTSQL-sql.cob written" $$L; \
	grep -aF "CREATE TABLE: +000000000 00000" $$L; \
	grep -aF "INSERT: +000000000 rows 000000001" $$L; \
	grep -aF "Same key: -000000017 23505" $$L; \
	grep -aE "^Customer 2: Grace +-50 \+000000000" $$L; \
	grep -aF "Customer 9: +000000100 02000" $$L; \
	grep -aF "UPDATE: +000000000 rows 000000003" $$L; \
	test "$$(grep -a "^Row: " $$L | tr -d '\r' | tr -s ' ' | tr '\n' '|')" = "Row: 0001 Ada -125|Row: 0002 Grace -25|Row: 0003 Linus 75|Row: 0004 O'Hara 150|"; \
	grep -aF "End of rows: +000000100 02000" $$L; \
	grep -aF "Count: 0004" $$L; \
	grep -aF "Error: -000000002 42704 No column NOPE in that table." $$L; \
	grep -aF "DROP TABLE: +000000000" $$L; \
	grep -aF "rpgc: ORDSQL-sql.rpgle compiled into ORDSQL.c" $$L; \
	grep -aF "DSPLY  CREATE TABLE: 0" $$L; \
	grep -aF "DSPLY  Order 4: BOB 400" $$L; \
	test "$$(grep -a "DSPLY  ADA order" $$L | cut -c18 | tr -d '\n')" = 531; \
	grep -aF "DSPLY  ADA total: 900, then SQLSTATE 02000" $$L; \
	grep -aF "DSPLY  Deleted 2, rolled back, rows: 5" $$L; \
	grep -aF "DSPLY  Nothing to delete: 100" $$L; \
	grep -aF "whenever.rpgle:4: error: WHENEVER is not supported" $$L; \
	grep -aF "SQL precompile failed in sqlpre" $$L; \
	test "$$(grep -ac "exit status: 0x00000000" $$L)" -eq 8; \
	grep -aF "Timer interrupt OK" $$L; \
	echo "Embedded SQL in COBOL and RPG OK"

# ============================================================================
# RPG (Open400i's own RPG compiler, languages/rpg)
# ============================================================================
# rpgc turns free-form RPG into C; occ compiles that C with rpg/librpg.a.
# `make rpg` compiles rpgc and the run-time library with occ; files.txt lists
# the stream files an Open400i disk needs for CRTBNDRPG.
RPG_DIR = languages/rpg
RPG_OUT = $(BUILD)/rpg/out
RPG_FILES = $(RPG_OUT)/files.txt
RPG_SOURCES = $(RPG_DIR)/rpgc.c $(RPG_DIR)/rpgrt.c $(RPG_DIR)/rpgrt.h $(RPG_DIR)/build_rpg.py \
	$(RPG_DIR)/rpghost.h languages/sql/o4sql.h

$(RPG_FILES): $(BUILD)/occ-host $(RPG_SOURCES)
	python3 $(RPG_DIR)/build_rpg.py $(BUILD)/occ-host $(BUILD)

.PHONY: rpg
rpg: $(RPG_FILES)

$(BUILD)/rpgc-host: $(RPG_DIR)/rpgc.c $(RPG_DIR)/rpghost.h
	@mkdir -p $(BUILD)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -o $@ $<

# Host check: every example compiled by rpgc and gcc, run, and compared with
# its .expected output; the sources in tests/ must be refused (or stop at
# run time) with the right message.
.PHONY: check-rpg-model
check-rpg-model: $(BUILD)/rpgc-host
	python3 $(RPG_DIR)/check_model.py $(BUILD)/rpgc-host $(BUILD)/rpg-model $(HOST_CC)

# CRTBNDRPG compiles the examples inside Open400i (rpgc, then occ) and CALL
# runs them: decimal arithmetic, procedures, arrays, a data structure,
# MONITOR, built-ins, program parameters and a keyed record file.
.PHONY: check-rpg
check-rpg: $(TARGET) $(BUILD)/occ.elf $(RPG_FILES)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-rpg-test.img --program OCC=$(BUILD)/occ.elf \
		$$(sed 's/^/--file /' $(RPG_FILES)) \
		--file hello.rpgle=$(RPG_DIR)/examples/hello.rpgle --file invoice.rpgle=$(RPG_DIR)/examples/invoice.rpgle \
		--file stock.rpgle=$(RPG_DIR)/examples/stock.rpgle --file greet.rpgle=$(RPG_DIR)/examples/greet.rpgle \
		--file orders.rpgle=$(RPG_DIR)/examples/orders.rpgle \
		--file features.rpgle=$(RPG_DIR)/examples/features.rpgle \
		--file ask.rpgle=$(RPG_DIR)/examples/ask.rpgle \
		--file layout.rpgle=$(RPG_DIR)/examples/layout.rpgle \
		--file report.rpgle=$(RPG_DIR)/examples/report.rpgle \
		--file dates.rpgle=$(RPG_DIR)/examples/dates.rpgle \
		--file addtax.rpgle=$(RPG_DIR)/examples/addtax.rpgle \
		--file taxlog.rpgle=$(RPG_DIR)/examples/taxlog.rpgle \
		--file calltax.rpgle=$(RPG_DIR)/examples/calltax.rpgle \
		--file dump.rpgle=$(RPG_DIR)/examples/dump.rpgle \
		--file bad.rpgle=$(RPG_DIR)/tests/type_mismatch.rpgle
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-rpg.log --timeout 1500 --separator '|' \
		--choices '1|learnme|learnme|CRTLIB DEMO|CRTPF DEMO/STOCK FIELDS(ITEM:A6 QTY:S4 PRICE:S7 NOTE:A10) KEYFLD(ITEM)|CRTBNDRPG PGM(HELLO) SRCSTMF(hello.rpgle)|CALL HELLO|CRTBNDRPG PGM(INVOICE) SRCSTMF(invoice.rpgle)|CALL INVOICE|CRTBNDRPG PGM(STOCK) SRCSTMF(stock.rpgle)|CALL STOCK|DSPPFM DEMO/STOCK|CRTLIB SHOP|CRTPF SHOP/ORDERS FIELDS(ID:S4 CUST:A6 AMOUNT:S7) KEYFLD(CUST ID)|CRTLF SHOP/BYAMT PFILE(SHOP/ORDERS) KEYFLD(AMOUNT *DESCEND ID)|CRTPF SHOP/NOTES FIELDS(NOTE:A20)|CRTBNDRPG PGM(ORDERS) SRCSTMF(orders.rpgle)|CALL ORDERS|CRTBNDRPG PGM(GREET) SRCSTMF(greet.rpgle)|CALL GREET PARM(Ada 3)|CRTBNDRPG PGM(FEATURES) SRCSTMF(features.rpgle)|CALL FEATURES|CRTBNDRPG PGM(ASK) SRCSTMF(ask.rpgle)|CALL ASK|Ada|3|yes|yes|no|CRTBNDRPG PGM(LAYOUT) SRCSTMF(layout.rpgle)|CALL LAYOUT|CRTBNDRPG PGM(REPORT) SRCSTMF(report.rpgle)|CALL REPORT|CRTBNDRPG PGM(DATES) SRCSTMF(dates.rpgle)|CALL DATES|CRTBNDRPG PGM(ADDTAX) SRCSTMF(addtax.rpgle)|CRTBNDRPG PGM(TAXLOG) SRCSTMF(taxlog.rpgle)|CRTBNDRPG PGM(CALLTAX) SRCSTMF(calltax.rpgle)|CALL CALLTAX|CRTBNDRPG PGM(DUMP) SRCSTMF(dump.rpgle)|CALL DUMP|CRTBNDRPG PGM(BAD) SRCSTMF(bad.rpgle)|0' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-rpg-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-rpg.log; \
	grep -aF "Compiling hello.rpgle into program HELLO, step 1 of 2" $$L; \
	grep -aF "Step 2 of 2: occ compiles HELLO.c into HELLO.PGM." $$L; \
	grep -aF "DSPLY  Hello from RPG on Open400i" $$L; \
	grep -aF "DSPLY  Total: 18.75" $$L; \
	grep -aF "DSPLY  Invoice for Ada Lovelace (42), London" $$L; \
	grep -aF "DSPLY  Grand total: 448.95" $$L; \
	grep -aF "DSPLY  Average line: 94.3175" $$L; \
	grep -aF "DSPLY  Caught: division by zero (RPG0102)" $$L; \
	grep -aF "DSPLY  Caught: index 5 is outside the array" $$L; \
	grep -aF "DSPLY  10! = 3628800" $$L; \
	grep -aF "DSPLY  Duplicate key refused: RPG1021" $$L; \
	grep -aF "DSPLY  Deleted WASHER" $$L; \
	grep -aF "DSPLY  ANVIL  2 x 89.99 heavy" $$L; \
	grep -aF "DSPLY  3 items worth 206.98" $$L; \
	grep -aF "DSPLY  First item from BOM on: NUT" $$L; \
	grep -aE "BOLT.*0100.*sold 20" $$L; \
	test "$$(grep -a "^DSPLY  ADA order" $$L | tr -d '\r' | tr '\n' '|')" = "DSPLY  ADA order 1: 1500|DSPLY  ADA order 3: 990|DSPLY  ADA order 5: 40|"; \
	grep -aF "DSPLY  ADA has orders" $$L; \
	grep -aF "Dump of program DUMP (DUMP at line 16):" $$L; \
	grep -aE "^  BALANCE +100\.25.?$$" $$L; \
	grep -aE "^  COUNTS\(2\) +7.?$$" $$L; \
	grep -aF "Dump of program ADDTAX (error at line 26):" $$L; \
	grep -aF "DSPLY  No ADAM; next: BOB 2" $$L; \
	grep -aF "DSPLY  Last ADA order: 5" $$L; \
	grep -aF "DSPLY  BOB order 2 now 300" $$L; \
	grep -aF "DSPLY  First CY order: 4" $$L; \
	test "$$(grep -a "^DSPLY  By amount" $$L | tr -d '\r' | cut -c19- | tr '\n' '|')" = "1500 ADA 1|990 ADA 3|990 CY 4|300 BOB 2|40 ADA 5|"; \
	test "$$(grep -ac "^DSPLY  Amount 990: order" $$L)" -eq 2; \
	grep -aF "DSPLY  Through BYAMT: RPG1021" $$L; \
	grep -aF "DSPLY  Order 5 deleted" $$L; \
	grep -aF "DSPLY  Note 2: second note" $$L; \
	grep -aF "DSPLY  No note 9" $$L; \
	grep -aF "DSPLY  After 2: third note" $$L; \
	grep -aF "DSPLY  Last note: third note" $$L; \
	grep -aF "DSPLY  Hello, Ada! (3 of 3)" $$L; \
	grep -aF "DSPLY  swapped: -abcabc" $$L; \
	grep -aF "DSPLY  round div: -4 rem -1 div 3" $$L; \
	grep -aF "DSPLY  power: 3.375 abs 4.20" $$L; \
	grep -aF "DSPLY  not a number: RPG0105" $$L; \
	grep -aF "DSPLY  converted: 36.25" $$L; \
	grep -aF "DSPLY  Hello Ada, 3 tickets cost 37.50" $$L; \
	grep -aF "DSPLY  Final count: 5" $$L; \
	grep -aF "DSPLY  Changed month: 2026-01-07" $$L; \
	grep -aF "DSPLY  Zoned bytes: 0004r" $$L; \
	grep -aF "DSPLY  [ 1,234.56CR]" $$L; \
	grep -aF "DSPLY  [2026/12/07]" $$L; \
	grep -aF "DSPLY  [*****12.30]" $$L; \
	grep -aF "DSPLY  [  1,234.56 DOLLARS]" $$L; \
	grep -aF "DSPLY  One month after 2026-01-31: 2026-02-28" $$L; \
	grep -aF "DSPLY  Invoice 42 is due 06.01.2027" $$L; \
	grep -aF "DSPLY  2026-12-07 is a Mon" $$L; \
	grep -aF "DSPLY  The clock is past 2026-01-01" $$L; \
	grep -aF "DSPLY  Next day: 2028-02-29" $$L; \
	grep -aF "DSPLY  Not a date: RPG0112" $$L; \
	grep -aF "DSPLY  TAXLOG: zone A at 20.00%" $$L; \
	grep -aF "DSPLY  Zone A: 120.00 at 20.00%" $$L; \
	grep -aF "DSPLY  Zone B: 274.30 at 9.50%" $$L; \
	grep -aF "DSPLY  ADDTAX failed: RPG0202, total still 274.30" $$L; \
	grep -aF "DSPLY  Not called: RPG0211" $$L; \
	grep -aF "TOTAL is a number; use %DEC() or %INT()" $$L; \
	grep -aF "RPG compile failed in rpgc" $$L; \
	test "$$(grep -ac "exit status: 0x00000000" $$L)" -eq 40; \
	grep -aF "Timer interrupt OK" $$L; \
	echo "RPG compiled and ran inside Open400i"

# QR codes: QRCODE and SUPPORT on the serial console (half blocks) and
# QRCODE on a 5250 screen (reverse-image blanks); tools/qr_check.py
# decodes every code drawn (it needs python3-opencv).
.PHONY: check-qr
check-qr: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-qr-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-qr.log --timeout 150 \
		--choices '1,learnme,learnme,QRCODE Hello from Open400i,SUPPORT,QRCODE,SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-qr-test.img) -kernel $(TARGET)
	@grep -aF "QR code, version 2 (25 x 25 modules):" $(BUILD)/qemu-qr.log
	@grep -aF "QRCODE text: shows the text (up to 134 bytes) as a QR code." $(BUILD)/qemu-qr.log
	@python3 tools/qr_check.py --console $(BUILD)/qemu-qr.log "Hello from Open400i" "$(DONATE_URL)"
	@mkdir -p $(BUILD)/pictures
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-qr5250-test.img --program sample=$(USER_SAMPLE)
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-qr5250.log --serial-log $(BUILD)/qemu-qr5250-serial.log \
		--port $$PORT --timeout 150 --choices '1|learnme|learnme|QRCODE Open400i 5250|<ENTER>|9|<ENTER>|90' \
		--picture 'QR code=$(BUILD)/pictures/5250-qrcode.png' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-qr5250-test.img) -kernel $(TARGET)
	@python3 tools/qr_check.py --image $(BUILD)/pictures/5250-qrcode.png "Open400i 5250"
	@grep -aE "^ +Open400i 5250$$" $(BUILD)/qemu-qr5250.log
	@grep -aF "this one is drawn on the system console." $(BUILD)/qemu-qr5250.log
	@python3 tools/qr_check.py --console $(BUILD)/qemu-qr5250-serial.log "$(DONATE_URL)"
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-qrwide-test.img --program sample=$(USER_SAMPLE)
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-qrwide.log --serial-log $(BUILD)/qemu-qrwide-serial.log \
		--port $$PORT --timeout 150 --terminal-type IBM-3477-FC --choices '1|learnme|learnme|9|<ENTER>|90' \
		--picture 'Donate to Open400i=$(BUILD)/pictures/5250-donate-qr.png' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-qrwide-test.img) -kernel $(TARGET)
	@python3 tools/qr_check.py --image $(BUILD)/pictures/5250-donate-qr.png "$(DONATE_URL)"

# Pictures of the sign-on display and the main menu as a 5250 color
# display shows them, in build/pictures (needs Python's Pillow).
.PHONY: pictures-5250
pictures-5250: $(TARGET) $(USER_SAMPLE)
	@mkdir -p $(BUILD)/pictures
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-pictures.img --program sample=$(USER_SAMPLE)
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-pictures.log --serial-log $(BUILD)/qemu-pictures-serial.log \
		--port $$PORT --timeout 150 --choices '1|learnme|learnme|90' \
		--picture 'Sign On=$(BUILD)/pictures/5250-sign-on.png' \
		--picture 'Open400i Main Menu=$(BUILD)/pictures/5250-main-menu.png' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pictures.img) -kernel $(TARGET)
	@ls $(BUILD)/pictures

# Main menu option 10, Programs and Languages, over 5250: Work with Stream
# Files (option 5 displays a text file and refuses a binary one), HELP
# LANGUAGES, a compile prompt, HELP for one command (and for an unknown
# word). Then WRKFILE and
# Work with Database Files (Database and SQL, option 7): options 8 and 6;
# WRKDTAQ and Work with Data Queues (Libraries and objects, option 8);
# F4 prompting on the menu command line (CRTDTAQ, an unknown name, F12);
# F1 help on a menu, for a command name, for an option, on a list; F9
# retrieves earlier commands, newest first, and starts over after the oldest.
# Spooled output (2026-12-08): OUTPUT(*PRINT) on DSPPFM, HELP and (from a
# menu's command line) WRKLIB writes spooled files; a command that cannot be
# spooled is refused; WRKSPLF, DSPSPLF, CPYSPLF, DLTSPLF; Work with Spooled
# Files (Jobs and job logs, option 7) displays one and deletes one; CALL with
# OUTPUT(*PRINT) spools only the program's own output.
.PHONY: check-spool
check-spool: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-spool-test.img --program sample=$(USER_SAMPLE)
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-5250spool.log --serial-log $(BUILD)/qemu-5250spool-serial.log --port $$PORT \
		--timeout 200 --choices '1|learnme|learnme|<F3>|CRTLIB SHOP|CRTPF SHOP/CUST FIELDS(ID:A5 NAME:A12) KEYFLD(ID)|ADDRCD SHOP/CUST VALUES(C0001 Ada)|DSPPFM SHOP/CUST OUTPUT(*PRINT)|HELP CRTPF output(*print)|CRTLIB X OUTPUT(*PRINT)|WRKSPLF|DSPSPLF 1|CPYSPLF 2 TOSTMF(help.txt)|DSPSTMF help.txt|DLTSPLF 9|DSPSPLF|PRTSPLF 1|STRPRTWTR|MENU|WRKLIB OUTPUT(*PRINT)|<ENTER>|2|7|5<TAB><TAB>4|<ENTER>|<ENTER>|<F12>|<F12>|CALL SAMPLE OUTPUT(*PRINT)|<ENTER>|DSPSPLF 3|<ENTER>|90' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-spool-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-5250spool.log; S=$(BUILD)/qemu-5250spool-serial.log; \
	grep -aF "Spooled file 1 written: 3 line(s) of DSPPFM SHOP/CUST." $$S; \
	grep -aF "Spooled file 2 written: 7 line(s) of HELP CRTPF." $$S; \
	grep -aF "OUTPUT(*PRINT) goes with DSP... and WRK... commands, HELP, SQL and CALL." $$S; \
	grep -aE "^  1       3      [0-9]+ +DSPPFM SHOP/CUST.?$$" $$S; \
	grep -aE "^  2       7      [0-9]+ +HELP CRTPF.?$$" $$S; \
	grep -aF "Spooled file 1:" $$S; \
	grep -aE "^  1     C0001Ada" $$S; \
	grep -aF "Spooled file 2 copied to help.txt." $$S; \
	grep -aE "^Output of: HELP CRTPF.?$$" $$S; \
	grep -aF "No such spooled file; WRKSPLF lists yours." $$S; \
	grep -aF "Usage: DSPSPLF number (WRKSPLF lists them)" $$S; \
	test "$$(grep -acF "No printer: start QEMU with one (make run does; see HELP PRTSPLF)." $$S)" -ge 2; \
	grep -aF "Printer: none." $$S; \
	grep -aE "^Spooled file 3 written: [0-9]+ line\(s\) of WRKLIB\.$$" $$L; \
	grep -aE "^ +7\. Work with spooled output$$" $$L; \
	grep -aE "^ WRKSPLF +Work with Spooled Files +System: OPEN400I$$" $$L; \
	grep -aF "> DSPSPLF 1" $$L; \
	grep -aF "> DLTSPLF 3" $$L; \
	grep -aF "1 spooled file(s) deleted." $$L; \
	grep -aF "Spooled file 3 written: 2 line(s) of CALL SAMPLE." $$L; \
	grep -aE "^Output of: CALL SAMPLE$$" $$L; \
	grep -aA2 "^Output of: CALL SAMPLE$$" $$L | grep -aE "^Hello from an Open400i program$$"; \
	grep -aF "Boot halted by selection" $$S; \
	echo "Spooled output OK"

# Printing (2026-12-09), with QEMU's second virtual terminal writing to
# build/qemu-print.txt: PRTSPLF, the writer (STRPRTWTR prints a new spooled
# file by itself, ENDPRTWTR stops that) and option 6 on Work with Spooled
# Files. Each printed file starts with a heading and ends with a form feed.
.PHONY: check-print
check-print: PRINTER_FILE = $(BUILD)/qemu-print.txt
check-print: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-print-test.img --program sample=$(USER_SAMPLE)
	@rm -f $(BUILD)/qemu-print.txt
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-5250print.log --serial-log $(BUILD)/qemu-5250print-serial.log --port $$PORT \
		--timeout 200 --choices '1|learnme|learnme|<F3>|CRTLIB SHOP|CRTPF SHOP/CUST FIELDS(ID:A5 NAME:A12) KEYFLD(ID)|ADDRCD SHOP/CUST VALUES(C0001 Ada)|DSPPFM SHOP/CUST OUTPUT(*PRINT)|PRTSPLF 1|PRTSPLF 7|STRPRTWTR|WRKSPLF|HELP PRTSPLF OUTPUT(*PRINT)|ENDPRTWTR|HELP CRTLIB OUTPUT(*PRINT)|MENU|2|7|<TAB><TAB>6|<ENTER>|<F12>|<F12>|90' -- \
		$(QEMU) $(QEMU_ARGS) $(PRINTER_ARGS) \
		-nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-print-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-5250print.log; S=$(BUILD)/qemu-5250print-serial.log; P=$(BUILD)/qemu-print.txt; \
	grep -aF "Spooled file 1 printed." $$S; \
	grep -aF "No such spooled file; WRKSPLF lists yours." $$S; \
	grep -aF "Printer writer started: new spooled files print by themselves." $$S; \
	grep -aF "Printer: writer started." $$S; \
	grep -aF "Spooled file 2 printed." $$S; \
	grep -aF "Printer writer ended; PRTSPLF n still prints one." $$S; \
	grep -aE "^ WRKSPLF +Work with Spooled Files +System: OPEN400I$$" $$L; \
	grep -aF "4=Delete   5=Display   6=Print" $$L; \
	grep -aF "> PRTSPLF 3" $$L; \
	grep -aF "Spooled file 3 printed." $$L; \
	test "$$(grep -acE "^.?Open400i spooled file [123]$$" $$P)" -eq 3; \
	grep -aE "^Output of: DSPPFM SHOP/CUST$$" $$P; \
	grep -aE "^  1     C0001Ada" $$P; \
	grep -aE "^Output of: HELP PRTSPLF$$" $$P; \
	grep -aE "^Output of: HELP CRTLIB$$" $$P; \
	test "$$(tr -cd '\f' < $$P | wc -c)" -eq 3; \
	grep -aF "Boot halted by selection" $$S; \
	echo "Printing OK"

# A program's own screen (2026-12-09): apps/mi/screen_form.c shows the
# display file DEMO/ORDSCR through MI call 32 on a 5250 session: an empty
# quantity gets a message, Enter with both values shows "Order taken",
# F3 ends the program, which reports what it took.
.PHONY: check-program-screen
check-program-screen: $(TARGET) $(SCREEN_FORM)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-pgmscr-test.img --program form=$(SCREEN_FORM)
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-5250pgmscr.log --serial-log $(BUILD)/qemu-5250pgmscr-serial.log --port $$PORT \
		--timeout 200 --choices '1|learnme|learnme|<F3>|CRTLIB DEMO|CRTOBJ DEMO/ORDSCR TEXT 1 30 '\''Order Entry'\'' HI;TEXT 3 2 Item:|ADDLINE DEMO/ORDSCR IN ITEM 3 10 A8 UL;TEXT 4 2 Qty:|ADDLINE DEMO/ORDSCR IN QTY 4 10 S4 UL|ADDLINE DEMO/ORDSCR OUT MSG 6 2 A32|ADDLINE DEMO/ORDSCR TEXT 23 2 '\''F3=Exit  Enter=Order'\''|CALL FORM|BOLT<TAB>|BOLT<TAB>12|<F3>|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pgmscr-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-5250pgmscr.log; S=$(BUILD)/qemu-5250pgmscr-serial.log; \
	grep -aE "^ +Order Entry$$" $$L; \
	grep -aF "fields [(3, 10, 8, 36), (4, 10, 4, 36)]" $$L; \
	grep -aF "Type an item and a quantity." $$L; \
	grep -aF "Item and quantity are needed." $$L; \
	grep -aF "Order taken: BOLT" $$L; \
	grep -aF "Orders taken: 1, last item BOLT, quantity 12" $$S; \
	grep -aF "Job 1 exit status: 0x00000000" $$S; \
	grep -aF "Boot halted by selection" $$S; \
	echo "Program screen OK"

# RPG EXFMT (2026-12-09): DCL-F ... WORKSTN makes the display file's fields
# variables, CRTBNDRPG compiles languages/rpg/examples/ordscr.rpgle inside
# Open400i and CALL shows the order-entry screen over 5250 (MI call 32).
.PHONY: check-rpg-screen
check-rpg-screen: $(TARGET) $(BUILD)/occ.elf $(RPG_FILES)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-rpgscr-test.img --program OCC=$(BUILD)/occ.elf \
		$$(sed 's/^/--file /' $(RPG_FILES)) --file ordscr.rpgle=$(RPG_DIR)/examples/ordscr.rpgle
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-5250rpgscr.log --serial-log $(BUILD)/qemu-5250rpgscr-serial.log --port $$PORT \
		--timeout 600 --choices '1|learnme|learnme|<F3>|CRTLIB DEMO|CRTOBJ DEMO/ORDSCR TEXT 1 30 '\''Order Entry'\'' HI;TEXT 3 2 Item:|ADDLINE DEMO/ORDSCR IN ITEM 3 10 A8 UL;TEXT 4 2 Qty:|ADDLINE DEMO/ORDSCR IN QTY 4 10 S4 UL|ADDLINE DEMO/ORDSCR OUT MSG 6 2 A32|ADDLINE DEMO/ORDSCR TEXT 23 2 '\''F3=Exit  Enter=Order'\''|CRTBNDRPG PGM(ORDSCR) SRCSTMF(ordscr.rpgle)|CALL ORDSCR|BOLT<TAB>|BOLT<TAB>12|NUT<TAB>5|<F3>|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-rpgscr-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-5250rpgscr.log; S=$(BUILD)/qemu-5250rpgscr-serial.log; \
	grep -aE "^ +Order Entry$$" $$L; \
	grep -aF "fields [(3, 10, 8, 36), (4, 10, 4, 36)]" $$L; \
	grep -aF "Type an item and a quantity." $$L; \
	grep -aF "Item and quantity are needed." $$L; \
	grep -aF "Order taken: BOLT" $$L; \
	grep -aF "Order taken: NUT" $$L; \
	grep -aF "DSPLY  Orders: 2, items: 17" $$S; \
	grep -aF "Boot halted by selection" $$S; \
	echo "RPG screen OK"

# COBOL screens (2026-12-09): CALL "O4SCREEN" (languages/cobol/
# open400i_screen.c, MI call 32) shows DEMO/ORDSCR from
# languages/cobol/examples/ordscr.cob, compiled with CRTBNDCBL, over 5250.
.PHONY: check-cobol-screen
check-cobol-screen: $(TARGET) $(BUILD)/occ.elf $(COBOL_FILES)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-cobscr-test.img --program OCC=$(BUILD)/occ.elf \
		$$(sed 's/^/--file /' $(COBOL_FILES)) --file ordscr.cob=$(COBOL_EXAMPLES)/ordscr.cob
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-5250cobscr.log --serial-log $(BUILD)/qemu-5250cobscr-serial.log --port $$PORT \
		--timeout 900 --choices '1|learnme|learnme|<F3>|CRTLIB DEMO|CRTOBJ DEMO/ORDSCR TEXT 1 30 '\''Order Entry'\'' HI;TEXT 3 2 Item:|ADDLINE DEMO/ORDSCR IN ITEM 3 10 A8 UL;TEXT 4 2 Qty:|ADDLINE DEMO/ORDSCR IN QTY 4 10 S4 UL|ADDLINE DEMO/ORDSCR OUT MSG 6 2 A32|ADDLINE DEMO/ORDSCR TEXT 23 2 '\''F3=Exit  Enter=Order'\''|CRTBNDCBL PGM(ORDSCR) SRCSTMF(ordscr.cob)|CALL ORDSCR|BOLT<TAB>|BOLT<TAB>12|NUT<TAB>5|<F3>|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-cobscr-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-5250cobscr.log; S=$(BUILD)/qemu-5250cobscr-serial.log; \
	grep -aE "^ +Order Entry$$" $$L; \
	grep -aF "fields [(3, 10, 8, 36), (4, 10, 4, 36)]" $$L; \
	grep -aF "Type an item and a quantity." $$L; \
	grep -aF "Item and quantity are needed." $$L; \
	grep -aF "Order taken: BOLT" $$L; \
	grep -aF "Order taken: NUT" $$L; \
	grep -aF "Orders: 002, items: 17" $$S; \
	grep -aF "Boot halted by selection" $$S; \
	echo "COBOL screen OK"

# Lists to pick from (2026-12-10): SFL ... SELECT opt key in a display file
# gives each list row an option field; languages/rpg/examples/pick.rpgle
# shows DEMO/PARTS with EXFMT over 5250 and shows the part picked with 5.
.PHONY: check-pick-list
check-pick-list: $(TARGET) $(BUILD)/occ.elf $(RPG_FILES)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-pick-test.img --program OCC=$(BUILD)/occ.elf \
		$$(sed 's/^/--file /' $(RPG_FILES)) --file pick.rpgle=$(RPG_DIR)/examples/pick.rpgle
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-5250pick.log --serial-log $(BUILD)/qemu-5250pick-serial.log --port $$PORT \
		--timeout 600 --choices '1|learnme|learnme|<F3>|CRTLIB DEMO|CRTPF DEMO/PARTS FIELDS(PART:A6 QTY:S4) KEYFLD(PART)|CRTOBJ DEMO/PICKSCR TEXT 1 2 '\''Parts'\'' HI;TEXT 2 2 '\''5=Show   F3=Exit'\''|ADDLINE DEMO/PICKSCR SFL 4 6 DEMO/PARTS SELECT OPT PARTKEY|ADDLINE DEMO/PICKSCR OUT MSG 12 2 A32|CRTBNDRPG PGM(PICK) SRCSTMF(pick.rpgle)|CALL PICK|<TAB>5|9|<F3>|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pick-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-5250pick.log; S=$(BUILD)/qemu-5250pick-serial.log; \
	grep -aF "fields [(4, 2, 1, 36), (5, 2, 1, 36), (6, 2, 1, 36)" $$L; \
	grep -aE "^ +NUT +0300" $$L; \
	grep -aF "Type 5 next to a part." $$L; \
	grep -aF "NUT: 300 in stock" $$L; \
	grep -aF "Option 9 is not valid here." $$L; \
	grep -aF "DSPLY  Last message: Option 9 is not valid here." $$S; \
	grep -aF "Boot halted by selection" $$S; \
	echo "Pick list OK"

# The same list with SELECT on the serial console (ANSI, MODE(*BLOCK)): Tab
# moves to the second row's option field, 5 and Enter pick record 2; without
# MODE(*BLOCK) the console refuses the list.
.PHONY: check-pick-console
check-pick-console: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-pickcon-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-pickcon.log --separator '|' \
		--timeout 150 --choices '1|learnme|learnme|CRTLIB DEMO|CRTPF DEMO/IT FIELDS(N:S2 NAME:A10) KEYFLD(N)|ADDRCD DEMO/IT VALUES(1 alpha)|ADDRCD DEMO/IT VALUES(2 beta)|ADDRCD DEMO/IT VALUES(3 gamma)|CRTOBJ DEMO/PF TEXT 1 2 Pick;SFL 3 4 DEMO/IT SELECT O K|CRTOBJ DEMO/PS DCL VAR(&O) LEN(1);DCL VAR(&K) LEN(10)|ADDLINE DEMO/PS SNDRCVF DSPF(DEMO/PF) MODE(*BLOCK);SNDMSG pick=&O/&K|ADDLINE DEMO/PS SNDRCVF DSPF(DEMO/PF);SNDMSG line-never|SBMJOB SCRIPT DEMO/PS|RUNJOB *ALL|<TAB>|5|SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-pickcon-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-pickcon.log; \
	grep -aF "$$(printf '\033[4;2H\033[4m_\033[0m\033[4;4H02beta')" $$L; \
	grep -aE "^pick=5/02.?$$" $$L; \
	grep -aF "A list with SELECT needs MODE(*BLOCK) on this console." $$L; \
	! grep -aE "^line-never" $$L; \
	grep -aF "Job 1 exit status: 0x00000004" $$L; \
	echo "Pick list on the console OK"

# Compiles in batch (2026-12-10): a script holds CRTBNDRPG and CALL of the
# new program; SBMJOB SCRIPT queues it and RUNJOB runs it as a job, with its
# completion message. A second script compiles a bad source and fails.
.PHONY: check-batch-compile
check-batch-compile: $(TARGET) $(BUILD)/occ.elf $(RPG_FILES)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-batchc-test.img --program OCC=$(BUILD)/occ.elf \
		$$(sed 's/^/--file /' $(RPG_FILES)) --file hello.rpgle=$(RPG_DIR)/examples/hello.rpgle \
		--file bad.rpgle=$(RPG_DIR)/tests/type_mismatch.rpgle
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-batchc.log --timeout 900 --separator '|' \
		--choices '1|learnme|learnme|CRTLIB DEMO|CRTOBJ DEMO/BUILD CRTBNDRPG PGM(HELLO) SRCSTMF(hello.rpgle);CALL HELLO|CRTOBJ DEMO/BAD CRTBNDRPG PGM(BAD) SRCSTMF(bad.rpgle);SNDMSG bad-never|SBMJOB SCRIPT DEMO/BUILD|SBMJOB SCRIPT DEMO/BAD|RUNJOB *ALL|DSPMSG|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-batchc-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-batchc.log; \
	grep -aF "Compiling hello.rpgle into program HELLO, step 1 of 2" $$L; \
	grep -aF "Step 2 of 2: occ compiles HELLO.c into HELLO.PGM." $$L; \
	grep -aF "Compile step finished." $$L; \
	grep -aF "DSPLY  Hello from RPG on Open400i" $$L; \
	grep -aF "RPG compile failed in rpgc: see its messages above." $$L; \
	! grep -aE "^bad-never" $$L; \
	grep -aF "Job 1 (DEMO/BUILD) completed, exit status 0x00000000." $$L; \
	grep -aE "Job 2 \(DEMO/BAD\) completed, exit status 0x0000000[1-9]" $$L; \
	echo "Batch compile OK"

# COBOL debugging (2026-12-10): CRTBNDCBL ... DEBUG(*YES) compiles with
# cobc's run-time checks; dbgtest.cob reads past its table and stops with
# the source line and the item.
.PHONY: check-cobol-debug
check-cobol-debug: $(TARGET) $(BUILD)/occ.elf $(COBOL_FILES)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-cobdbg-test.img --program OCC=$(BUILD)/occ.elf \
		$$(sed 's/^/--file /' $(COBOL_FILES)) --file dbgtest.cob=$(COBOL_EXAMPLES)/dbgtest.cob
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-cobdbg.log --timeout 900 --separator '|' \
		--choices '1|learnme|learnme|CRTBNDCBL PGM(DBGTEST) SRCSTMF(dbgtest.cob) DEBUG(*YES)|CALL DBGTEST|CRTBNDCBL PGM(X) SRCSTMF(dbgtest.cob) DEBUG(maybe)|0' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-cobdbg-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-cobdbg.log; \
	grep -aF "libcob: dbgtest.cob:17: error: subscript of 'WS-PRICE' out of bounds: 4" $$L; \
	grep -aF 'Last statement of "DBGTEST" was ADD at line 17 of dbgtest.cob' $$L; \
	grep -aF "Job 3 exit status: 0x00000001" $$L; \
	grep -aF "DEBUG takes *YES or *NO." $$L; \
	echo "COBOL debug OK"

.PHONY: check-decimal-fields
check-decimal-fields: $(TARGET) $(BUILD)/occ.elf $(RPG_FILES)
	@# Decimal places in record fields (2026-12-10): CRTPF FIELDS(PRICE:S7.2),
	@# ADDRCD/CHGRCD VALUES(12.5), DSPFFD and RTVRCD FIELD() with the point;
	@# SQL DECIMAL(p,s): INSERT, UPDATE arithmetic, WHERE, SELECT, SUM/AVG.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-decfld-test.img --program OCC=$(BUILD)/occ.elf \
		$$(sed 's/^/--file /' $(RPG_FILES)) --file prices.rpgle=$(RPG_DIR)/examples/prices.rpgle
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-decfld.log --separator '|' \
		--timeout 400 --choices '1|learnme|learnme|CRTLIB DEMO|CRTPF DEMO/PR FIELDS(ID:S4 PRICE:S7.2 RATE:S3.3) KEYFLD(ID)|CRTPF DEMO/BAD FIELDS(ID:S4 X:S2.3)|CRTPF DEMO/BAD FIELDS(ID:A4 X:A5.1)|DSPFFD DEMO/PR|ADDRCD DEMO/PR VALUES(1 12.5 .25)|ADDRCD DEMO/PR VALUES(2 -3 0.007)|ADDRCD DEMO/PR VALUES(3 1.234 0)|ADDRCD DEMO/PR VALUES(4 123456.7 0)|DSPPFM DEMO/PR|CRTOBJ DEMO/RD DCL VAR(&P) LEN(12)|ADDLINE DEMO/RD RTVRCD FILE(DEMO/PR) KEY(0001) FIELD(PRICE) VAR(&P);SNDMSG p1=&P|ADDLINE DEMO/RD RTVRCD FILE(DEMO/PR) KEY(0002) FIELD(PRICE) VAR(&P);SNDMSG p2=&P|ADDLINE DEMO/RD RTVRCD FILE(DEMO/PR) KEY(0002) FIELD(RATE) VAR(&P);SNDMSG r2=&P|SBMJOB SCRIPT DEMO/RD|RUNJOB|SQL CREATE TABLE DEMO/ITEMS (ID INT PRIMARY KEY, PRICE DECIMAL(7,2), W NUMERIC(3,3))|SQL INSERT INTO DEMO/ITEMS VALUES (1, 12.5, 0.25)|SQL INSERT INTO DEMO/ITEMS VALUES (2, -0.07, 0)|SQL INSERT INTO DEMO/ITEMS VALUES (3, 1.234, 0)|SQL UPDATE DEMO/ITEMS SET PRICE = PRICE * 1.1 WHERE ID = 1|SQL UPDATE DEMO/ITEMS SET W = W + 0.5 WHERE PRICE < 0|SQL SELECT * FROM DEMO/ITEMS WHERE PRICE > 1.5 OR W >= 0.5|SQL SELECT * FROM DEMO/ITEMS WHERE W > .5|SQL SELECT * FROM DEMO/ITEMS WHERE PRICE <> 13.75|SQL SELECT SUM(PRICE), AVG(PRICE), MIN(W) FROM DEMO/ITEMS|SQL CREATE TABLE DEMO/BADT (A DECIMAL(3,4))|CRTPF DEMO/PRICES FIELDS(ITEM:A4 PRICE:S7.2 RATE:S3.3) KEYFLD(ITEM)|CRTBNDRPG PGM(PRICES) SRCSTMF(prices.rpgle)|CALL PRICES|SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-decfld-test.img) -kernel $(TARGET)
	@grep -aE "^  PRICE +S +7 +5 +2 decimal place" $(BUILD)/qemu-decfld.log
	@test "$$(grep -acF 'Usage: CRTPF library/file FIELDS(name:An|Sn|Sn.p|L|T|Z ...)' $(BUILD)/qemu-decfld.log)" -eq 2
	@grep -aE "^  [0-9]+ +00010001250250" $(BUILD)/qemu-decfld.log
	@grep -aE "^  [0-9]+ +0002-000300007" $(BUILD)/qemu-decfld.log
	@grep -aF "Value for PRICE has more decimal places than the field." $(BUILD)/qemu-decfld.log
	@grep -aF "Value for PRICE does not fit in 7" $(BUILD)/qemu-decfld.log
	@! grep -aE "^  [0-9]+ +000[34]" $(BUILD)/qemu-decfld.log
	@grep -aE "^p1=12\.50.?$$" $(BUILD)/qemu-decfld.log
	@grep -aE "^p2=-3\.00.?$$" $(BUILD)/qemu-decfld.log
	@grep -aE "^r2=0\.007.?$$" $(BUILD)/qemu-decfld.log
	@grep -aF "Value has more decimal places than column PRICE." $(BUILD)/qemu-decfld.log
	@grep -aF "SQL statement has a character it does not use." $(BUILD)/qemu-decfld.log
	@grep -aE "^ID +PRICE +W *.?$$" $(BUILD)/qemu-decfld.log
	@test "$$(grep -acE '^ +1 +13\.75 +0\.250 *.?$$' $(BUILD)/qemu-decfld.log)" -eq 1
	@test "$$(grep -acE '^ +2 +-0\.07 +0\.500 *.?$$' $(BUILD)/qemu-decfld.log)" -eq 2
	@grep -aF "2 rows selected." $(BUILD)/qemu-decfld.log
	@grep -aE "^13\.68 +6\.8400 +0\.250 *.?$$" $(BUILD)/qemu-decfld.log
	@grep -aF "DECIMAL scale is at most its precision." $(BUILD)/qemu-decfld.log
	@grep -aE "^DSPLY  BOLT 13\.75 rate 0\.075.?$$" $(BUILD)/qemu-decfld.log
	@grep -aE "^DSPLY  Total with rate: 14\.82.?$$" $(BUILD)/qemu-decfld.log
	@echo "Decimal fields OK"

.PHONY: check-record-locks
check-record-locks: $(TARGET) $(USER_SAMPLE)
	@# Record locks (2026-12-10): RTVRCD ... LOCK(*YES) holds a record for a
	@# job; another job's CHGRCD waits for it, RTVRCD LOCK WAIT(1) and SQL
	@# UPDATE/DELETE are refused (OPN0016); RLSRCD and the job's end free it.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-rcdlck-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-rcdlck.log --separator '|' \
		--timeout 200 --choices '1|learnme|learnme|CRTLIB DEMO|CRTPF DEMO/ACCT FIELDS(ID:S4 BAL:S7) KEYFLD(ID)|ADDRCD DEMO/ACCT VALUES(1 100)|ADDRCD DEMO/ACCT VALUES(2 200)|ADDRCD DEMO/ACCT VALUES(3 300)|CRTOBJ DEMO/LCKA DCL VAR(&B) TYPE(*DEC) LEN(7);RTVRCD FILE(DEMO/ACCT) KEY(0001) FIELD(BAL) VAR(&B) LOCK(*YES);SNDMSG a-locked=&B|ADDLINE DEMO/LCKA DLYJOB DLY(3);CHGVAR VAR(&B) VALUE(&B + 10);CHGRCD DEMO/ACCT 1 VALUES(1 &B);SNDMSG a-changed=&B|CRTOBJ DEMO/LCKB DCL VAR(&B) TYPE(*DEC) LEN(7);DLYJOB DLY(1)|ADDLINE DEMO/LCKB RTVRCD FILE(DEMO/ACCT) KEY(0001) FIELD(BAL) VAR(&B) LOCK(*YES) WAIT(1)|ADDLINE DEMO/LCKB MONMSG MSGID(OPN0016) EXEC(SNDMSG b-wait-failed)|ADDLINE DEMO/LCKB SQL UPDATE DEMO/ACCT SET BAL = BAL + 1|ADDLINE DEMO/LCKB MONMSG MSGID(OPN0016) EXEC(SNDMSG b-sql-refused)|ADDLINE DEMO/LCKB RTVRCD FILE(DEMO/ACCT) KEY(0001) FIELD(BAL) VAR(&B) LOCK(*YES);SNDMSG b-locked=&B|ADDLINE DEMO/LCKB CHGVAR VAR(&B) VALUE(&B * 2);CHGRCD DEMO/ACCT 1 VALUES(1 &B);SNDMSG b-changed=&B|SBMJOB SCRIPT DEMO/LCKA|SBMJOB SCRIPT DEMO/LCKB|RUNJOB *ALL MAXACT(2)|CRTOBJ DEMO/LCKC DCL VAR(&R) LEN(20);RTVRCD FILE(DEMO/ACCT) KEY(0002) VAR(&R) LOCK(*YES);RLSRCD FILE(DEMO/ACCT)|ADDLINE DEMO/LCKC RTVRCD FILE(DEMO/ACCT) KEY(0003) VAR(&R) LOCK(*YES);DLYJOB DLY(3);SNDMSG c-end|CRTOBJ DEMO/LCKD DLYJOB DLY(1);SQL UPDATE DEMO/ACCT SET BAL = 222 WHERE ID = 2|ADDLINE DEMO/LCKD SQL DELETE FROM DEMO/ACCT WHERE ID = 3|ADDLINE DEMO/LCKD MONMSG MSGID(OPN0016) EXEC(SNDMSG d-del-refused)|ADDLINE DEMO/LCKD CLRPFM DEMO/ACCT|ADDLINE DEMO/LCKD MONMSG MSGID(OPN0016) EXEC(SNDMSG d-clr-refused)|SBMJOB SCRIPT DEMO/LCKC|SBMJOB SCRIPT DEMO/LCKD|RUNJOB *ALL MAXACT(2)|SQL DELETE FROM DEMO/ACCT WHERE ID = 3|DSPPFM DEMO/ACCT|DSPMSGD|SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-rcdlck-test.img) -kernel $(TARGET)
	@L=$(BUILD)/qemu-rcdlck.log; set -e; \
	python3 -c 'import sys; t=open(sys.argv[1],errors="replace").read(); i=lambda w: t.index("\n"+w); ok=i("a-locked=100")<i("b-wait-failed")<i("b-sql-refused")<i("a-changed=110")<i("b-locked=110")<i("b-changed=220"); print("order ok" if ok else "order wrong"); sys.exit(0 if ok else 1)' $$L; \
	grep -aF "Record 1 of DEMO/ACCT is locked by job 1." $$L; \
	grep -aF "A row is locked by another job (RTVRCD ... LOCK(*YES))." $$L; \
	grep -aE "^d-del-refused.?$$" $$L; \
	grep -aE "^d-clr-refused.?$$" $$L; \
	grep -aE "^  [0-9]+ +00010000220" $$L; \
	grep -aE "^  [0-9]+ +00020000222" $$L; \
	grep -aF "1 row deleted." $$L; \
	! grep -aE "^  [0-9]+ +0003" $$L; \
	grep -aF "  OPN0016  20   record locked by another job" $$L; \
	test "$$(grep -acE '^Job [1-4] exit status: 0x00000000' $$L)" -eq 4; \
	echo "Record locks OK"

.PHONY: check-larger-file
check-larger-file: $(TARGET) $(USER_SAMPLE)
	@# Objects up to 128 KiB (2026-12-10): a record file of 900 125-byte
	@# records (about 113 KB) filled by one SQL transaction in a job, kept in
	@# 7 hidden parts, read back after a restart, saved and restored.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-larger-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-larger-1.log --separator '|' \
		--timeout 400 --choices '1|learnme|learnme|CRTLIB BIGG|CRTPF BIGG/ROWS FIELDS(K:S5 TXT:A120) KEYFLD(K)|CRTOBJ BIGG/PART DCL VAR(&K) TYPE(*DEC) LEN(5);DCL VAR(&S) TYPE(*DEC) LEN(5);DCL VAR(&E) TYPE(*DEC) LEN(5)|ADDLINE BIGG/PART CHGVAR VAR(&S) VALUE(&P1 * 75);CHGVAR VAR(&E) VALUE(&S + 75);CHGVAR VAR(&S) VALUE(&S + 1);DOFOR VAR(&K) FROM(&S) TO(&E)|ADDLINE BIGG/PART SQL INSERT INTO BIGG/ROWS VALUES (&K, '\''row &K of the larger file'\'');ENDDO|CRTOBJ BIGG/FILL DCL VAR(&B) TYPE(*DEC) LEN(5);SQL BEGIN;DOFOR VAR(&B) FROM(0) TO(11)|ADDLINE BIGG/FILL CALL SCRIPT BIGG/PART PARM(&B);ENDDO;SQL COMMIT;SNDMSG filled|SBMJOB SCRIPT BIGG/FILL|RUNJOB|SQL SELECT COUNT(*), MAX(K) FROM BIGG/ROWS|WRKOBJ|SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-larger-test.img) -kernel $(TARGET)
	@grep -aE "^filled.?$$" $(BUILD)/qemu-larger-1.log
	@grep -aF "Job 1 exit status: 0x00000000" $(BUILD)/qemu-larger-1.log
	@grep -aE "^900 +900 *.?$$" $(BUILD)/qemu-larger-1.log
	@grep -aE "^  BIGG/ROWS +STUDENT +113[0-9]{3}.?$$" $(BUILD)/qemu-larger-1.log
	@! grep -aF "ROWS#" $(BUILD)/qemu-larger-1.log
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-larger-2.log --separator '|' \
		--timeout 400 --choices '1|learnme|CRTOBJ BIGG/LOOK DCL VAR(&T) LEN(32)|ADDLINE BIGG/LOOK RTVRCD FILE(BIGG/ROWS) KEY(00850) FIELD(TXT) VAR(&T);SNDMSG got=&T|SBMJOB SCRIPT BIGG/LOOK|RUNJOB|DSPPFM BIGG/ROWS|CRTLIB BKUP|SAVLIB LIB(BIGG) SAVF(BKUP/BIGGSAV)|RSTLIB SAVF(BKUP/BIGGSAV) RSTLIB(COPY)|SQL SELECT COUNT(*) FROM COPY/ROWS WHERE TXT LIKE '\''%larger%'\''|SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-larger-test.img) -kernel $(TARGET)
	@grep -aE "^got=row 850 of the larger file.?$$" $(BUILD)/qemu-larger-2.log
	@grep -aE "^File BIGG/ROWS: RCDLEN\(125\) KEYLEN\(5\), 900 records, 0 deleted, room for 139 more\..?$$" $(BUILD)/qemu-larger-2.log
	@grep -aE "^  900   00900row 900 of the larger file" $(BUILD)/qemu-larger-2.log
	@grep -aE "object\(s\) saved, [0-9]+ bytes in [78] parts\..?$$" $(BUILD)/qemu-larger-2.log
	@grep -aE "^900 *.?$$" $(BUILD)/qemu-larger-2.log
	@echo "Larger file OK"

.PHONY: check-sql-service
check-sql-service: $(TARGET) $(USER_SAMPLE)
	@# SQL service (2026-12-10): TCP port 4400 takes 3 clients at once, each
	@# signed on with its own SQL session and transaction, answered while the
	@# console waits at its command line; a 4th connection is turned away.
	@# While a command runs (2026-12-11, an 8 s DLYJOB under RUNJOB) client G
	@# signs on and its statement waits with a notice, then runs.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-sqlsvc-test.img --program sample=$(USER_SAMPLE)
	@rm -f $(BUILD)/qemu-sqlbusy.out
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/qemu_console_check.py --log $(BUILD)/qemu-sqlsvc.log --separator '|' --timeout 200 \
		--host-step "5:python3 tools/sql_service_check.py --port $$PORT 'A>STUDENT|A>learnme|B>STUDENT|B>learnme|A>BEGIN|A>INSERT INTO DEMO/T VALUES (1, 10)|B>SELECT * FROM DEMO/T|A>COMMIT|B>SELECT * FROM DEMO/T|B>BEGIN|B>INSERT INTO DEMO/T VALUES (2, 20)|B!close|=1|C>STUDENT|C>wrong|C!close|=3.5|D>STUDENT|D>learnme|E?open|F?open|A>SELEC oops|A>SELECT COUNT(*) FROM DEMO/T|A>QUIT'" \
		--host-step "8:sh -c 'python3 tools/sql_service_check.py --port $$PORT --timeout 30 \"=2|G>STUDENT|G>learnme|G>INSERT INTO DEMO/T VALUES (7, 70)|G>SELECT COUNT(*) FROM DEMO/T|G>QUIT\" > $(BUILD)/qemu-sqlbusy.out 2>&1; echo busy client exit \$$? >> $(BUILD)/qemu-sqlbusy.out' > /dev/null 2>&1 < /dev/null &" \
		--host-step "9:for i in \$$(seq 80); do grep -q 'busy client exit' $(BUILD)/qemu-sqlbusy.out 2>/dev/null && break; sleep 0.5; done; cat $(BUILD)/qemu-sqlbusy.out" \
		--choices '1|learnme|learnme|CRTLIB DEMO|SQL CREATE TABLE DEMO/T (ID INT PRIMARY KEY, QTY INT)|SQL SELECT * FROM DEMO/T|CRTOBJ DEMO/DL SNDMSG busy-start;DLYJOB DLY(8);SNDMSG busy-end|SBMJOB SCRIPT DEMO/DL|RUNJOB|NETSTAT|DSPSYSSTS|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:4400 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-sqlsvc-test.img) -kernel $(TARGET)
	@L=$(BUILD)/qemu-sqlsvc.log; set -e; \
	grep -aF "host step exit status: 0" $$L; \
	grep -aF "A< Signed on as STUDENT. One SQL statement per line; QUIT ends." $$L; \
	grep -aF "B< Another job has an SQL transaction open; try again later." $$L; \
	grep -aF "B< FAILED OPN0022." $$L; \
	python3 -c 'import sys; t=open(sys.argv[1],errors="replace").read(); i=t.index("A< Transaction committed"); import re; ok=re.search(r"B< +1 +10\n", t[i:]) is not None; print("commit seen by B" if ok else "B did not see the commit"); sys.exit(0 if ok else 1)' $$L; \
	grep -aF "C< Sign-on failed." $$L; \
	grep -aF "D< Signed on as STUDENT." $$L; \
	grep -aF "E: accepted" $$L; \
	grep -aF "F: refused" $$L; \
	grep -aF "A< SQL statement" $$L; \
	grep -aE "^A< 1 *.?$$" $$L; \
	grep -aF "A< Bye." $$L; \
	test "$$(grep -acE '^ +2 +20' $$L)" -eq 0; \
	grep -aE "SQL service \(TCP port 4400\)" $$L; \
	grep -aE "^  SQL service: [0-3] of 3 connections open, [0-3] signed on, 1 statement\(s\) waited for a command" $$L; \
	grep -aF "G< Signed on as STUDENT." $$L; \
	grep -aF "busy client exit 0" $$L; \
	python3 -c 'import sys; t=open(sys.argv[1],errors="replace").read(); w=t.index("G< Waiting: the system is running a command"); ok=t.index("G< OK.", w) > w and "G< 2" in t[w:]; print("waited, then ran" if ok else "busy statement not run"); sys.exit(0 if ok else 1)' $$L; \
	grep -aE "^  Idle sleeps: [1-9][0-9]*, device interrupts: [1-9][0-9]* \(from 1 device\(s\)\)" $$L; \
	echo "SQL service OK"

.PHONY: check-message-file
check-message-file: $(TARGET) $(USER_SAMPLE)
	@# Message files (2026-12-11): CRTMSGF, ADDMSGD, RMVMSGD, DSPMSGD MSGF(),
	@# and in scripts SNDUSRMSG MSGID() MSGF() MSGDTA() and RTVMSG.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-msgf-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-msgf.log --separator '|' \
		--timeout 200 --choices '1|learnme|learnme|CRTLIB DEMO|CRTMSGF DEMO/MSGS|CRTMSGF DEMO/MSGS|ADDMSGD MSGID(usr0001) MSGF(DEMO/MSGS) MSG('\''Order &1 for &2 is late'\'') SEV(30)|ADDMSGD MSGID(USR0002) MSGF(DEMO/MSGS) MSG('\''Ship it?'\'')|ADDMSGD MSGID(USR0001) MSGF(DEMO/MSGS) MSG(again)|ADDMSGD MSGID(USR0002) MSGF(DEMO/MSGS) MSG('\''Ship order &1?'\'') SEV(40) CHG(*YES)|ADDMSGD MSGID(US1) MSGF(DEMO/MSGS) MSG(x)|DSPMSGD MSGF(DEMO/MSGS)|DSPMSGD MSGF(DEMO/MSGS) MSGID(USR0002)|DSPMSGD MSGF(DEMO/NONE)|CRTOBJ DEMO/MS DCL VAR(&R) LEN(1);DCL VAR(&T) LEN(32);DCL VAR(&S) TYPE(*DEC) LEN(2)|ADDLINE DEMO/MS SNDUSRMSG MSGID(USR0001) MSGF(DEMO/MSGS) MSGDTA(42 ACME)|ADDLINE DEMO/MS SNDUSRMSG MSGID(USR0002) MSGF(DEMO/MSGS) MSGDTA(42) VALUES(Y N) MSGRPY(&R)|ADDLINE DEMO/MS RTVMSG MSGID(USR0001) MSGF(DEMO/MSGS) MSGDTA(7 BOB) MSG(&T) SEV(&S)|ADDLINE DEMO/MS SNDUSRMSG MSG('\''t=&T/&S r=&R'\'')|ADDLINE DEMO/MS SNDUSRMSG MSGID(USR0009) MSGF(DEMO/MSGS);MONMSG MSGID(OPN0061)|ADDLINE DEMO/MS SNDUSRMSG MSG(done)|SBMJOB SCRIPT DEMO/MS|RUNJOB|y|RMVMSGD MSGID(USR0002) MSGF(DEMO/MSGS)|RMVMSGD MSGID(USR0002) MSGF(DEMO/MSGS)|DSPMSGD MSGF(DEMO/MSGS)|DSPMSGD|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-msgf-test.img) -kernel $(TARGET)
	@L=$(BUILD)/qemu-msgf.log; set -e; \
	grep -aF "Timer interrupt OK" $$L; \
	test "$$(grep -acE '^Message file created..?$$' $$L)" -eq 1; \
	grep -aF "An object with that name already exists." $$L; \
	test "$$(grep -acE '^Message description added..?$$' $$L)" -eq 2; \
	grep -aF "The message is already in the file (CHG(*YES) replaces it)." $$L; \
	grep -aE "^Message description replaced..?$$" $$L; \
	grep -aF "MSGID() takes three letters and four digits, as USR0001." $$L; \
	grep -aE -A3 "^Message file DEMO/MSGS:" $$L | tr -d '\r' | head -4 | tr '\n' '|' | \
		grep -qE "^Message file DEMO/MSGS:\|  ID       SEV  TEXT\|  USR0001  30   Order &1 for &2 is late\|  USR0002  40   Ship order &1\?\|"; \
	grep -aF "Message file not found." $$L; \
	grep -aE "^Message USR0001 \(severity 30\) from job [0-9]+: Order 42 for ACME is late.?$$" $$L; \
	grep -aE "^Inquiry USR0002 \(severity 40\) from job [0-9]+: Ship order 42\?.?$$" $$L; \
	grep -aE "^Message from job [0-9]+: t=Order 7 for BOB is late/30 r=Y.?$$" $$L; \
	grep -aF "Message USR0009 is not in DEMO/MSGS." $$L; \
	grep -aE "^Message from job [0-9]+: done.?$$" $$L; \
	grep -aE "^Message description removed..?$$" $$L; \
	grep -aF "No such message in the file." $$L; \
	test "$$(grep -acF '  USR0002  40' $$L)" -eq 2; \
	grep -aF "  OPN0016  20   record locked by another job" $$L; \
	echo "Message files OK"

.PHONY: check-save-libraries
check-save-libraries: $(TARGET) $(USER_SAMPLE)
	@# Several libraries in one save file (2026-12-11): SAVLIB LIB(a b),
	@# DSPSAVF, RSTLIB of all, of one with LIB() and into another with RSTLIB().
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-savlibs-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-savlibs.log --separator '|' \
		--timeout 200 --choices '1|learnme|learnme|CRTLIB A1|CRTLIB B1|CRTOBJ A1/NOTE alpha|CRTOBJ B1/NOTE beta|CRTPF B1/F RCDLEN(8)|ADDRCD B1/F rec1|CRTLIB BK|SAVLIB LIB(a1 B1) SAVF(BK/TWO)|DSPSAVF SAVF(BK/TWO)|DLTOBJ A1/NOTE|DLTOBJ B1/NOTE|RSTLIB SAVF(BK/TWO)|DSPOBJ A1/NOTE|DSPOBJ B1/NOTE|RSTLIB SAVF(BK/TWO) LIB(B1) RSTLIB(C1)|DSPOBJ C1/NOTE|DSPPFM C1/F|RSTLIB SAVF(BK/TWO) RSTLIB(C2)|RSTLIB SAVF(BK/TWO) LIB(Z9)|SAVLIB LIB(A1 A1) SAVF(BK/X)|SAVLIB LIB(A1 NONE) SAVF(BK/X)|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-savlibs-test.img) -kernel $(TARGET)
	@L=$(BUILD)/qemu-savlibs.log; set -e; \
	grep -aF "Timer interrupt OK" $$L; \
	grep -aE "^3 object\(s\) from 2 libraries saved, [0-9]+ bytes\..?$$" $$L; \
	grep -aF "Save file BK/TWO: libraries A1 B1, 3 object(s)" $$L; \
	grep -aE "^  A1/NOTE +5 bytes.?$$" $$L; \
	grep -aE "^  B1/NOTE +4 bytes.?$$" $$L; \
	grep -aE "^  B1/F +[0-9]+ bytes.?$$" $$L; \
	grep -aE "^3 object\(s\) restored..?$$" $$L; \
	grep -aE "^alpha.?$$" $$L; \
	test "$$(grep -acE '^beta.?$$' $$L)" -eq 2; \
	grep -aE "^Library created: C1..?$$" $$L; \
	grep -aE "^2 object\(s\) restored..?$$" $$L; \
	grep -aE "^  1 +rec1" $$L; \
	grep -aF "RSTLIB(lib) restores one library; name it with LIB()." $$L; \
	grep -aF "Library not in the save file: Z9." $$L; \
	grep -aF "Usage: SAVLIB LIB(lib ...) SAVF(lib/name)" $$L; \
	grep -aF "Library not found, or not yours: NONE." $$L; \
	echo "Save files with several libraries OK"

# Host fuzz tests (2026-12-11) of the code that reads what comes from the
# network: the IPv4/TCP stack, 5250 sessions and SQL statements. Each runs
# a fixed number of seeded steps (FUZZ_STEPS scales them; a seed may be
# given as the test's second argument). Built with the address and
# undefined-behaviour sanitizers when the host compiler has them.
FUZZ_FLAGS = $(shell printf 'int main(void){return 0;}' | $(HOST_CC) -x c -fsanitize=address,undefined -o /dev/null - >/dev/null 2>&1 && echo -fsanitize=address,undefined -fno-sanitize-recover=all)
FUZZ_STEPS ?= 1

$(BUILD)/net-fuzz-test: tests/net_fuzz.c kernel/net.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror $(FUZZ_FLAGS) -Iinclude \
		-o $@ tests/net_fuzz.c

$(BUILD)/tn5250-fuzz-test: tests/tn5250_fuzz.c kernel/tn5250.c include/open400i.h | $(BUILD)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror $(FUZZ_FLAGS) -Iinclude \
		-o $@ tests/tn5250_fuzz.c kernel/tn5250.c

$(BUILD)/sql-fuzz-test: tests/sql_fuzz.c kernel/sql.c kernel/record_file.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -Werror $(FUZZ_FLAGS) -Iinclude \
		-o $@ tests/sql_fuzz.c kernel/sql.c kernel/record_file.c

.PHONY: check-net-fuzz check-tn5250-fuzz check-sql-fuzz check-fuzz
check-net-fuzz: $(BUILD)/net-fuzz-test
	$(BUILD)/net-fuzz-test $$(( 300000 * $(FUZZ_STEPS) ))

check-tn5250-fuzz: $(BUILD)/tn5250-fuzz-test
	$(BUILD)/tn5250-fuzz-test $$(( 100000 * $(FUZZ_STEPS) ))

check-sql-fuzz: $(BUILD)/sql-fuzz-test
	$(BUILD)/sql-fuzz-test $$(( 30000 * $(FUZZ_STEPS) ))

check-fuzz: check-net-fuzz check-tn5250-fuzz check-sql-fuzz

.PHONY: check-system-messages
check-system-messages: $(TARGET) $(USER_SAMPLE)
	@# System message texts and break messages (2026-12-13): DSPMSGD and
	@# RTVMSG on MSGF(*SYSTEM), which cannot be changed; SNDBRKMSG from the
	@# console and from a script job shows at the next prompt, and one sent
	@# to a signed-off profile shows right after its next sign-on.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-sysmsg-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-sysmsg.log --separator '|' \
		--timeout 200 --choices '1|learnme|learnme|DSPMSGD MSGF(*SYSTEM) MSGID(OPN0017)|DSPMSGD MSGF(*system)|ADDMSGD MSGID(OPN0099) MSGF(*SYSTEM) MSG(x)|CRTLIB DEMO|CRTOBJ DEMO/RM DCL VAR(&T) LEN(32);DCL VAR(&S) TYPE(*DEC) LEN(2)|ADDLINE DEMO/RM RTVMSG MSGID(OPN0017) MSGDTA(DEMO/A) MSG(&T) SEV(&S);SNDMSG sys=&T/&S|ADDLINE DEMO/RM SNDBRKMSG TOUSR(STUDENT) job says hello|SBMJOB SCRIPT DEMO/RM|RUNJOB|SNDBRKMSG TOUSR(STUDENT) console break|SNDBRKMSG TOUSR(GUEST) for guest later|SNDBRKMSG TOUSR(NOBODY) x|SNDBRKMSG oops|DSPMSG|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-sysmsg-test.img) -kernel $(TARGET)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-sysmsg2.log --separator '|' \
		--timeout 200 --choices '2|guest1|guest1|DSPMSG|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-sysmsg-test.img) -kernel $(TARGET)
	@L=$(BUILD)/qemu-sysmsg.log; set -e; \
	grep -aF "Timer interrupt OK" $$L; \
	grep -aE "^  OPN0017  20   &1 already exists..?$$" $$L; \
	grep -aE "^  OPN0090  30   A value is too long for &1..?$$" $$L; \
	grep -aF "The system message file cannot be changed." $$L; \
	grep -aE "sys=DEMO/A already exists./20.?$$" $$L; \
	grep -aE "^\*\*\* Break message from STUDENT: job says hello \*\*\*.?$$" $$L; \
	grep -aE "^\*\*\* Break message from STUDENT: console break \*\*\*.?$$" $$L; \
	test "$$(grep -acE '^\*\*\* Break message from STUDENT: console break' $$L)" -eq 1; \
	test "$$(grep -acE '^Break message sent..?$$' $$L)" -eq 3; \
	grep -aF "Profile not found." $$L; \
	grep -aF "Usage: SNDBRKMSG TOUSR(profile|*ALL) text" $$L; \
	grep -aE "^       Break from STUDENT: console break.?$$" $$L; \
	grep -aE "^\*\*\* Break message from STUDENT: for guest later \*\*\*.?$$" $(BUILD)/qemu-sysmsg2.log; \
	echo "System messages OK"

.PHONY: check-transactions
check-transactions: $(TARGET) $(USER_SAMPLE)
	@# Object-store transactions (2026-12-14): CRTLF writes the physical file
	@# and then the logical file as one transaction. A probe run on a copy of
	@# the disk finds where the second write's header goes; QEMU's blkdebug
	@# then fails that write. Neither change may remain: DSPDBR shows no
	@# logical file, now and after a reboot, and CRTLF works again.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-tx-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-tx-1.log \
		--timeout 120 --choices '1,learnme,learnme,CRTLIB DEMO,CRTPF DEMO/CUST FIELDS(ID:S4 NAME:A10) KEYFLD(ID),DSPSYSSTS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-tx-test.img) -kernel $(TARGET)
	@cp $(BUILD)/qemu-tx-test.img $(BUILD)/qemu-tx-probe.img
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-tx-probe.log \
		--timeout 120 --choices '1,learnme,CRTLF DEMO/BYNAME PFILE(DEMO/CUST) KEYFLD(NAME),SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-tx-probe.img) -kernel $(TARGET)
	@grep -aF "Logical file created over" $(BUILD)/qemu-tx-probe.log
	@lba=$$(python3 tools/object_backup.py records $(BUILD)/qemu-tx-probe.img | python3 tests/pick_tx_record.py) && \
		printf '[inject-error]\nevent = "write_aio"\nerrno = "5"\nsector = "%s"\nonce = "on"\n' $$lba > $(BUILD)/qemu-tx.cfg
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-tx-2.log \
		--timeout 120 --choices '1,learnme,CRTLF DEMO/BYNAME PFILE(DEMO/CUST) KEYFLD(NAME),DSPDBR DEMO/CUST,DSPSYSSTS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		-drive file=blkdebug:$(BUILD)/qemu-tx.cfg:$(BUILD)/qemu-tx-test.img,if=scsi,format=raw \
		-kernel $(TARGET)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-tx-3.log \
		--timeout 120 --choices '1,learnme,DSPDBR DEMO/CUST,CRTLF DEMO/BYNAME PFILE(DEMO/CUST) KEYFLD(NAME),DSPDBR DEMO/CUST,DSPSYSSTS,SIGNOFF' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-tx-test.img) -kernel $(TARGET)
	@set -e; B=$(BUILD); \
	grep -aF "Timer interrupt OK" $$B/qemu-tx-1.log; \
	grep -aE "^  Object transactions: [1-9][0-9]*.?$$" $$B/qemu-tx-1.log; \
	grep -aF "Storage error: this command's changes were not kept." $$B/qemu-tx-2.log; \
	grep -aE "^Files built over DEMO/CUST: 0.?$$" $$B/qemu-tx-2.log; \
	grep -aE "^  Storage recoveries: 1.?$$" $$B/qemu-tx-2.log; \
	! grep -aF "Logical file created over" $$B/qemu-tx-2.log; \
	! grep -aF "Incomplete object tail ignored" $$B/qemu-tx-3.log; \
	test "$$(grep -acE '^Files built over DEMO/CUST: 0.?$$' $$B/qemu-tx-3.log)" -eq 1; \
	grep -aF "Logical file created over" $$B/qemu-tx-3.log; \
	grep -aE "^Files built over DEMO/CUST: 1.?$$" $$B/qemu-tx-3.log; \
	grep -aE "^  Storage recoveries: 0.?$$" $$B/qemu-tx-3.log; \
	echo "Transactions OK"

.PHONY: check-end-severity
check-end-severity: $(TARGET) $(USER_SAMPLE)
	@# CHGJOB ENDSEV (2026-12-14): an unmonitored command failure of that
	@# severity or more ends the job (status 5); lower ones and monitored
	@# ones go on; the next job starts with ENDSEV(*NONE) again.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-endsev-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-endsev.log --separator '|' \
		--timeout 200 --choices '1|learnme|learnme|CRTLIB DEMO|CRTOBJ DEMO/SA CHGJOB ENDSEV(40);DSPOBJ DEMO/NONE;SNDMSG after-30|ADDLINE DEMO/SA CHGJOB ENDSEV(30);DSPOBJ DEMO/NONE;MONMSG MSGID(OPN0002);SNDMSG monitored-ok|ADDLINE DEMO/SA DSPOBJ DEMO/NONE;SNDMSG must-not-run|CRTOBJ DEMO/SB DSPOBJ DEMO/NONE;SNDMSG second-job-goes-on|CRTOBJ DEMO/SC CHGJOB ENDSEV(100)|SBMJOB SCRIPT DEMO/SA|SBMJOB SCRIPT DEMO/SB|SBMJOB SCRIPT DEMO/SC|RUNJOB *ALL|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-endsev-test.img) -kernel $(TARGET)
	@L=$(BUILD)/qemu-endsev.log; set -e; \
	grep -aF "Timer interrupt OK" $$L; \
	grep -aE "^after-30.?$$" $$L; \
	grep -aE "^monitored-ok.?$$" $$L; \
	grep -aE "^Message OPN0002 \(severity 30\) reached ENDSEV\(30\); job ended..?$$" $$L; \
	! grep -aE "^must-not-run.?$$" $$L; \
	grep -aE "^Job [0-9]+ exit status: 0x00000005.?$$" $$L; \
	grep -aE "^second-job-goes-on.?$$" $$L; \
	grep -aF "Usage: CHGJOB [INQMSGRPY(*RQD|*DFT|*SYSRPYL)] [ENDSEV(0-99|*NONE)]" $$L; \
	echo "End severity OK"

.PHONY: check-separate-sessions
check-separate-sessions: $(TARGET) $(USER_SAMPLE)
	@# Separate sessions (2026-12-14): two telnet clients on TCP port 2424
	@# sign on as different profiles, each with its own command line, while
	@# the main console keeps its own. tools/multi_session_check.py drives
	@# the serial console (S) and the two connections (A, B) in one run. A
	@# break message reaches the session of its profile only; a program call
	@# in a session is refused; SIGNOFF ends a session only; a dropped
	@# connection frees its slot.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-sessions-test.img --program sample=$(USER_SAMPLE)
	@set -e; PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	L=$(BUILD)/qemu-sessions; \
	python3 tools/multi_session_check.py --log-prefix $$L --port $$PORT --timeout 240 \
		--steps 'S>1|S>learnme|S>learnme|S>NETSTAT|A+|A?separate session 1|A>STUDENT|A>learnme|A>CRTLIB SESSA|A?Library created.|B+|B?separate session 2|B>GUEST|B>guestpw1|B>guestpw1|B>DSPJOB|A>WRKLIB|A?SESSA|S>SNDBRKMSG TOUSR(GUEST) hello guest|S>NETSTAT|S?2 of 2 in use|B>DSPTIME|B?hello guest|A>DSPTIME|A!hello guest|A>CALL sample|A?main console only|A>SIGNOFF|A?Session ended.|B-|S>NETSTAT|S?0 of 2 in use|A+|A?separate session 1|A>STUDENT|A>learnme|A>SIGNOFF|A?Session ended.|S>WRKLIB|S?SESSA|S>SIGNOFF|S?Boot halted by selection' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:2424 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-sessions-test.img) -kernel $(TARGET) > $$L-driver.log 2>&1 \
		|| { cat $$L-driver.log; tail -c 1500 $$L-S.log; echo; tail -c 1500 $$L-A.log; echo; tail -c 1500 $$L-B.log; exit 1; }; \
	grep -aF "Profile selected: STUDENT" $$L-A.log; \
	grep -aF "Profile selected: GUEST" $$L-B.log; \
	grep -aF "  Separate sessions (port 2424): 2 of 2 in use, 2 started" $$L-S.log; \
	grep -aF "  Separate sessions (port 2424): 0 of 2 in use, 2 started" $$L-S.log; \
	test "$$(grep -acF 'Session ended.' $$L-A.log)" -eq 2; \
	! grep -aF "Boot halted" $$L-A.log || exit 1; \
	! grep -aF "CRTLIB SESSA" $$L-S.log || exit 1; \
	grep -aF "Break message sent" $$L-S.log; ! grep -aF "Break message from STUDENT" $$L-S.log || exit 1; \
	grep -aF "*** Break message from STUDENT: hello guest ***" $$L-B.log; \
	grep -aF "run on the main console only" $$L-A.log; \
	grep -aF "Open400i> SIGNOFF" $$L-S.log; \
	grep -aF "Timer interrupt OK" $$L-S.log

.PHONY: check-inquiry-sessions
check-inquiry-sessions: $(TARGET) $(USER_SAMPLE)
	@# Inquiry replies from another session (2026-12-14): a job's SNDUSRMSG
	@# inquiry is answered with RPYINQ from a separate session, and a
	@# session's job is answered from the console. GUEST sees neither
	@# (only the job's profile or a security administrator may answer).
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-inqsess-test.img --program sample=$(USER_SAMPLE)
	@set -e; PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	L=$(BUILD)/qemu-inqsess; \
	python3 tools/multi_session_check.py --log-prefix $$L --port $$PORT --timeout 240 \
		--steps 'S>1|S>learnme|S>learnme|S>CRTLIB DEMO|S>CRTOBJ DEMO/Q DCL VAR(&R) LEN(4);SNDUSRMSG MSG(Go on?) VALUES(GO STOP) DFT(STOP) MSGRPY(&R);SNDMSG got &R|S>SBMJOB SCRIPT DEMO/Q|S>RUNJOB|S?Another session can answer: RPYINQ 1 reply|A+|A>STUDENT|A>learnme|A>WRKINQ|A?1) job|A>RPYINQ 1 maybe|A?Reply not valid|A>RPYINQ 9 go|A?No such inquiry|A>RPYINQ 1 go|A?Reply sent to job|S?GO  (reply from STUDENT in another session)|S?got GO|B+|B>GUEST|B>guestpw1|B>guestpw1|B>WRKINQ|B?No inquiries are waiting for you.|A>SBMJOB SCRIPT DEMO/Q|A>RUNJOB|A?RPYINQ 2 reply|S>WRKINQ|S?in session 1|B>WRKINQ|B?No inquiries are waiting for you.|B>RPYINQ 2 GO|B?No such inquiry|S>RPYINQ 2 stop|S?Reply sent to job|A?STOP  (reply from STUDENT in another session)|A?got STOP|A>WRKINQ|A?No inquiries are waiting for you.|A>SIGNOFF|A?Session ended.|B>SIGNOFF|B?Session ended.|S>SIGNOFF|S?Boot halted by selection' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:2424 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-inqsess-test.img) -kernel $(TARGET) > $$L-driver.log 2>&1 \
		|| { cat $$L-driver.log; tail -c 1500 $$L-S.log; echo; tail -c 1500 $$L-A.log; echo; tail -c 1500 $$L-B.log; exit 1; }; \
	grep -aF "Inquiries waiting for a reply:" $$L-A.log; \
	grep -aE "^  1\) job [0-9]+ of STUDENT, at the console: Go on\?" $$L-A.log; \
	grep -aE "^  2\) job [0-9]+ of STUDENT, in session 1: Go on\?" $$L-S.log; \
	grep -aF "     Replies: GO STOP  Default: STOP" $$L-S.log; \
	test "$$(grep -acF 'No inquiries are waiting for you.' $$L-B.log)" -eq 2; \
	test "$$(grep -acF 'Reply sent to job' $$L-A.log)" -eq 1; \
	! grep -aF "Reply sent" $$L-B.log || exit 1; \
	grep -aF "Timer interrupt OK" $$L-S.log

.PHONY: check-side-by-side
check-side-by-side: $(TARGET) $(SIDE_PROGRAM) $(SPIN_PROGRAM) $(LONGRUN_PROGRAM)
	@# Jobs side by side (2026-12-14): under RUNJOB *ALL MAXACT(3) the
	@# programs of three script jobs run at the same time in 20 ms time
	@# slices, each in its own address space. Two sidejob programs use the
	@# same addresses: each checks that its 2 MiB of memory, r14-r31 and
	@# all floating-point registers are still its own after the other ran.
	@# A spin program in the third job still stops at its time limit, and
	@# longrun (3 s in slices) checks the registers of the slice path.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-side-test.img \
		--program sidejob=$(SIDE_PROGRAM) --program spin=$(SPIN_PROGRAM) \
		--program longrun=$(LONGRUN_PROGRAM)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-side.log \
		--timeout 200 --choices '3|adminpw1|adminpw1|CHGTIMLMT 10|CRTLIB DEMO|CRTOBJ DEMO/SA CALL sidejob PARM(A);SNDMSG a-done|CRTOBJ DEMO/SB CALL sidejob PARM(B);CALL longrun;SNDMSG b-done|CRTOBJ DEMO/SP CALL spin;MONMSG EXEC(SNDMSG spin-stopped)|SBMJOB SCRIPT DEMO/SA|SBMJOB SCRIPT DEMO/SB|SBMJOB SCRIPT DEMO/SP TIMLMT(1)|RUNJOB *ALL MAXACT(3)|CALL sidejob PARM(C)|SIGNOFF' \
		--separator '|' -- $(QEMU) $(QEMU_ARGS) \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-side-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-side.log; \
	python3 -c 'import sys; t=open(sys.argv[1],errors="replace").read(); i=lambda w: t.index(w); ok=i("Side job A started")<i("Side job A: memory")and i("Side job B started")<i("Side job A: memory") and i("Side job A started")<i("Side job B: memory"); print("side by side" if ok else "one after the other"); sys.exit(0 if ok else 1)' $$L; \
	grep -aE "^Side job A: memory kept, registers kept, paused [1-9][0-9]* times?.?$$" $$L; \
	grep -aE "^Side job B: memory kept, registers kept, paused [1-9][0-9]* times?.?$$" $$L; \
	grep -aF "Program stopped: time limit (1 s) exceeded." $$L; \
	grep -aE "^spin-stopped.?$$" $$L; \
	grep -aF "Long run finished: registers preserved" $$L; \
	grep -aE "^a-done.?$$" $$L; \
	grep -aE "^b-done.?$$" $$L; \
	grep -aE "^RUNJOB \*ALL MAXACT finished: 3 job\(s\), at most 3 active at once, [0-9]+ turn\(s\) given way, [1-9][0-9]* program time slice\(s\)\..?$$" $$L; \
	grep -aE "^Side job C: memory kept, registers kept, paused 0 times.?$$" $$L; \
	grep -aF "Timer interrupt OK" $$L

.PHONY: check-5250-programs
check-5250-programs: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-5250pgm-test.img --program sample=$(USER_SAMPLE) \
		--file BIN.PGM=$(USER_SAMPLE) --file hello.c=languages/c/examples/hello.c \
		--file try.txt=languages/try-languages.txt
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-5250pgm.log --serial-log $(BUILD)/qemu-5250pgm-serial.log --port $$PORT \
		--timeout 200 --choices '1|learnme|learnme|10|1|5<TAB>5|<ENTER>|<ENTER>|<F12>|9|<ENTER>|3|<F3>|HELP FOO|HELP CRTLF|HELP wrkfile|CRTLIB SHOP|CRTPF SHOP/CUST FIELDS(ID:A5 NAME:A12 BAL:S7) KEYFLD(ID)|ADDRCD SHOP/CUST VALUES(C0001 Ada 125)|ADDRCD SHOP/CUST VALUES(C0002 Linus 5)|CRTLF SHOP/CUSTNAME PFILE(SHOP/CUST) KEYFLD(NAME *DESCEND)|CRTPF SHOP/LOG RCDLEN(20)|CRTOBJ SHOP/NOTE hello|WRKFILE SHOP|WRKFILE NOPE|MENU|4|7|8<TAB>6|<ENTER>|<ENTER>|<F12>|<F12>|<F3>|CRTDTAQ SHOP/ORDQ MAXLEN(20)|CRTDTAQ SHOP/KEYQ MAXLEN(30) KEYLEN(4)|SNDDTAQ SHOP/ORDQ first|SNDDTAQ SHOP/ORDQ second|WRKDTAQ SHOP|MENU|1|8|5<TAB>6|<ENTER>|<ENTER>|<F12>|<F12>|crtdtaq<F4>|SHOP/PQ<TAB>16|<ENTER>|NOPE<F4>|SNDMSG<F4>|<F12>|crtlf<F1>|<ENTER>|<F1>|<ENTER>|4<F1>|<ENTER>|1|1|<F1>|<ENTER>|<F12>|<F12>|<F9>|DSPTIME|<ENTER>|HELP CRTLIB|<ENTER>|<F9>|<F9>|<ENTER>|<ENTER>|90' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-5250pgm-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-5250pgm.log; \
	grep -aE "^ +10\. Programs and languages$$" $$L; \
	grep -aE "^ PROGRAMS +Programs and Languages +System: OPEN400I$$" $$L; \
	grep -aE "^ WRKSTMF +Work with Stream Files +System: OPEN400I$$" $$L; \
	grep -aE "^      hello\.c +587 bytes  \*SYSTEM$$" $$L; \
	grep -aF "That stream file is not text (a program, library or other binary" $$L; \
	grep -aF "> DSPSTMF hello.c" $$L; \
	grep -aF "then CALL HELLO PARM(your-name). */" $$L; \
	grep -aF "  CRTSQLRPG PGM(name) SRCSTMF(file.rpgle)    RPG with exec sql" $$L; \
	grep -aE "^ ===> CRTBNDC PGM\(\) SRCSTMF\(\)$$" $$L; \
	grep -aF "No help for that. HELP lists all commands; HELP name shows one" $$L; \
	grep -aF "CRTLF library/lf PFILE(library/file) KEYFLD(a ...) [UNIQUE(*YES)] makes a" $$L; \
	grep -aF "  logical file: another key over a file's records. DSPDBR file lists them." $$L; \
	grep -aF "WRKFILE [library] lists physical and logical files with records and keys." $$L; \
	test "$$(grep -acE '^  SHOP/CUST +PF +2 +ID$$' $$L)" -eq 1; \
	grep -aE "^  SHOP/CUSTNAME +LF +2 +NAME \*DESCEND, over SHOP/CUST$$" $$L; \
	grep -aE "^  SHOP/LOG +PF +0 +\(arrival order\)$$" $$L; \
	! grep -aF "SHOP/NOTE " $$L; \
	grep -aF "  (none: CRTPF or SQL CREATE TABLE makes one)" $$L; \
	grep -aE "^ WRKFILE +Work with Database Files +System: OPEN400I$$" $$L; \
	grep -aE "^      SHOP/CUSTNAME +LF +2 +NAME \*DESCEND, over SHOP/CUST$$" $$L; \
	grep -aF "> DSPDBR SHOP/CUST" $$L; \
	grep -aF "> DSPFFD SHOP/CUSTNAME" $$L; \
	grep -aE "^  SHOP/KEYQ +0 +30 +4$$" $$L; \
	grep -aE "^  SHOP/ORDQ +2 +20 +-$$" $$L; \
	grep -aE "^ WRKDTAQ +Work with Data Queues +System: OPEN400I$$" $$L; \
	grep -aF "> DSPDTAQ SHOP/ORDQ" $$L; \
	grep -aE "^  2   second$$" $$L; \
	grep -aF "> CLRDTAQ SHOP/KEYQ" $$L; \
	grep -aF "F4=Prompt   F9=Retrieve   F12=Cancel   Enter=Run" $$L; \
	grep -aE "^ CRTDTAQ +Create Data Queue +System: OPEN400I$$" $$L; \
	grep -aE "^   Entry length$$" $$L; \
	grep -aF "> CRTDTAQ SHOP/PQ MAXLEN(16)" $$L; \
	grep -aF "Type a command name, then F4:" $$L; \
	grep -aE "^ SNDMSG +Send a Message +System: OPEN400I$$" $$L; \
	grep -aF "F1=Help   F3=Exit   F4=Prompt   F9=Retrieve   F12=Cancel   Enter=Run" $$L; \
	grep -aE "^Help: Open400i Main Menu$$" $$L; \
	grep -aE "^  10\. Programs and languages +menu PROGRAMS$$" $$L; \
	grep -aF "> HELP crtlf" $$L; \
	grep -aE "^Help: Database and SQL$$" $$L; \
	grep -aE "^   7\. Work with database files +list, as WRKFILE$$" $$L; \
	grep -aF "F1=Help   F3=Exit   F5=Refresh   F7/F8=Page   F12=Cancel" $$L; \
	grep -aE "^Help: Work with Libraries$$" $$L; \
	grep -aE "^  4  runs DLTLIB name$$" $$L; \
	grep -aE "^ ===> CRTDTAQ SHOP/PQ MAXLEN\(16\)$$" $$L; \
	grep -aE "^ ===> DSPTIME$$" $$L; \
	grep -aE '^ ===> HELP CRTLIB$$' $$L; \
	test "$$(grep -acF '> DSPTIME' $$L)" -ge 2; \
	grep -aF "Boot halted by selection" $(BUILD)/qemu-5250pgm-serial.log; \
	echo "Programs and Languages menu OK"

# Work with Stream Files, option 7 and 9, over 5250: option 7 picks the
# compile command from the extension (and CRTSQLRPG when the source holds
# EXEC SQL), option 9 calls NAME.PGM, and option 7 on a text file only says
# what it compiles.
.PHONY: check-5250-compile
check-5250-compile: $(TARGET) $(USER_SAMPLE) $(BUILD)/occ.elf $(RPG_FILES) $(SQL_FILES)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-5250cmp-test.img --program sample=$(USER_SAMPLE) \
		--program OCC=$(BUILD)/occ.elf $$(sed 's/^/--file /' $(RPG_FILES)) $$(sed 's/^/--file /' $(SQL_FILES)) \
		--file hello.c=languages/c/examples/hello.c --file hello.rpgle=$(RPG_DIR)/examples/hello.rpgle \
		--file ordsql.rpgle=$(SQL_DIR)/examples/ordsql.rpgle --file try.txt=languages/try-languages.txt
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_check.py --log $(BUILD)/qemu-5250cmp.log --serial-log $(BUILD)/qemu-5250cmp-serial.log --port $$PORT \
		--timeout 900 --choices '1|learnme|learnme|10|1|<TAB><TAB><TAB><TAB><TAB>7<TAB>7<TAB>7|<ENTER>|<ENTER>|<ENTER>|<TAB><TAB><TAB><TAB><TAB><TAB><TAB><TAB>7|<TAB><TAB><TAB><TAB><TAB><TAB><TAB><TAB><TAB>9|<ENTER>|<F3>|<F3>|CRTLIB SQLDEMO|CALL ORDSQL|SIGNOFF' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-5250cmp-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-5250cmp.log; \
	grep -aF "4=Delete   5=Display   7=Compile   9=Call (NAME.PGM)" $$L; \
	grep -aF "> CRTBNDC PGM(HELLO) SRCSTMF(hello.c)" $(BUILD)/qemu-5250cmp-serial.log; \
	grep -aF "> CRTBNDRPG PGM(HELLO) SRCSTMF(hello.rpgle)" $(BUILD)/qemu-5250cmp-serial.log; \
	grep -aF "> CRTSQLRPG PGM(ORDSQL) SRCSTMF(ordsql.rpgle)" $(BUILD)/qemu-5250cmp-serial.log; \
	grep -aF "Step 3 of 3: occ compiles ORDSQL.c into ORDSQL.PGM." $(BUILD)/qemu-5250cmp-serial.log; \
	grep -aF "Option 7 compiles .c, .cob, .cbl and .rpgle files." $$L; \
	grep -aF "> CALL HELLO" $$L; \
	grep -aF "DSPLY  Hello from RPG on Open400i" $$L; \
	grep -aF "DSPLY  ADA total: 900, then SQLSTATE 02000" $$L; \
	test "$$(grep -ac "exit status: 0x00000000" $(BUILD)/qemu-5250cmp-serial.log)" -eq 8; \
	grep -aF "Boot halted by selection" $(BUILD)/qemu-5250cmp-serial.log; \
	echo "Compile and call from Work with Stream Files OK"

.PHONY: check-5250-emulator
check-5250-emulator: $(TARGET) $(USER_SAMPLE)
	@# The same service with a real 5250 emulator, the tn5250 program, run
	@# in a pseudo-terminal: sign on, DSPTIME, SIGNOFF. Skipped (and passes)
	@# when tn5250 is not installed.
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-5250-emulator-test.img --program sample=$(USER_SAMPLE)
	@PORT=$$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'); \
	python3 tools/tn5250_emulator_check.py --log $(BUILD)/qemu-5250-emulator.log \
		--serial-log $(BUILD)/qemu-5250-emulator-serial.log --port $$PORT --timeout 150 \
		--steps 'Sign On=>1\r|Set password=>learnme\r|Confirm=>learnme\r|Main Menu=>6\r|Display the date and time=>2\r|Press Enter=>\r|System Status and Network=>SIGNOFF\r' -- \
		$(QEMU) $(QEMU_ARGS) -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:$$PORT-:5250 \
		$(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-5250-emulator-test.img) -kernel $(TARGET)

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
	@grep -aE "^Program ended: it wrote to storage it may not change, at 0x13EF[0-9A-F]{4}\..?$$" $(BUILD)/qemu-fault.log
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

$(BUILD)/logical-file-model-test: tests/logical_file_model.c kernel/record_file.c include/open400i.h include/open400i_abi.h | $(BUILD)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
		-o $@ tests/logical_file_model.c kernel/record_file.c

.PHONY: check-logical-file-model
check-logical-file-model: $(BUILD)/logical-file-model-test
	$(BUILD)/logical-file-model-test

# Keyed physical files and logical files (CRTLF, DSPDBR, SQL CREATE INDEX).
.PHONY: check-logical-files
check-logical-files: $(TARGET) $(USER_SAMPLE)
	@python3 tools/seed_qemu_disk.py $(BUILD)/qemu-lf-test.img --program sample=$(USER_SAMPLE)
	@python3 tools/qemu_console_check.py --log $(BUILD)/qemu-lf.log --timeout 300 --separator '|' \
		--choices "1|learnme|learnme|CRTLIB SHOP|CRTPF SHOP/ORDERS FIELDS(ID:S4 CUST:A6 AMOUNT:S7 DUE:L) KEYFLD(ID)|ADDRCD SHOP/ORDERS VALUES(3 ADA 1500 2026-12-09)|ADDRCD SHOP/ORDERS VALUES(1 BOB 250 2026-12-08)|ADDRCD SHOP/ORDERS VALUES(2 ADA 990 2026-12-10)|ADDRCD SHOP/ORDERS VALUES(4 CY -20 2026-12-08)|CRTLF SHOP/BYCUST PFILE(SHOP/ORDERS) KEYFLD(CUST AMOUNT *DESCEND)|DSPPFM SHOP/BYCUST|CRTLF SHOP/BYAMT PFILE(SHOP/ORDERS) KEYFLD(AMOUNT)|DSPPFM SHOP/BYAMT|CRTLF SHOP/BYDUE PFILE(SHOP/ORDERS) KEYFLD(DUE) UNIQUE(*YES)|CRTLF SHOP/BAD PFILE(SHOP/ORDERS) KEYFLD(NOPE)|DSPDBR SHOP/ORDERS|DSPFFD SHOP/BYCUST|ADDRCD SHOP/BYCUST VALUES(5 DAN 75 2026-12-11)|DSPPFM SHOP/ORDERS|ADDRCD SHOP/ORDERS VALUES(5 X 1 2026-12-12)|DLTRCD SHOP/ORDERS 4|CRTLF SHOP/BYDUE PFILE(SHOP/ORDERS) KEYFLD(DUE) UNIQUE(*YES)|ADDRCD SHOP/ORDERS VALUES(6 EVE 10 2026-12-08)|DLTOBJ SHOP/ORDERS|SQL CREATE INDEX SHOP/BYCUST2 ON SHOP/ORDERS (CUST, ID DESC)|DSPPFM SHOP/BYCUST2|SQL SELECT ID, CUST FROM SHOP/BYCUST2 WHERE CUST = 'ADA'|SQL DROP TABLE SHOP/BYCUST2|SQL DROP INDEX SHOP/BYCUST2|CLRPFM SHOP/BYAMT|CRTPF SHOP/LOG FIELDS(DAY:L MSG:A20) KEYFLD(DAY *DESCEND) UNIQUE(*NO)|ADDRCD SHOP/LOG VALUES(2026-12-01 first)|ADDRCD SHOP/LOG VALUES(2026-12-05 second)|ADDRCD SHOP/LOG VALUES(2026-12-01 third)|DSPPFM SHOP/LOG|DSPFFD SHOP/LOG|DLTOBJ SHOP/BYCUST|DLTOBJ SHOP/BYAMT|DLTOBJ SHOP/BYDUE|DSPDBR SHOP/ORDERS|DLTOBJ SHOP/ORDERS|SIGNOFF" -- \
		$(QEMU) $(QEMU_ARGS) $(call QEMU_STORAGE_ARGS,$(BUILD)/qemu-lf-test.img) -kernel $(TARGET)
	@set -e; L=$(BUILD)/qemu-lf.log; \
	grep -aF "Logical file created over SHOP/ORDERS." $$L; \
	grep -aF "File SHOP/BYCUST (logical, over SHOP/ORDERS): RCDLEN(27) KEYLEN(13), 4 records, 0 deleted" $$L; \
	test "$$(grep -aA6 "^File SHOP/BYCUST (logical" $$L | grep -aoE "^  [0-9]" | tr -d ' \n')" = 1324; \
	test "$$(grep -aA6 "^File SHOP/BYAMT (logical" $$L | grep -aoE "^  [0-9]" | tr -d ' \n')" = 4231; \
	grep -aF "repeats another record" $$L; \
	grep -aF "KEYFLD names a field the file does not have." $$L; \
	grep -aF "  SHOP/BYCUST  key: CUST AMOUNT *DESCEND" $$L; \
	grep -aF "  SHOP/BYAMT  key: AMOUNT" $$L; \
	grep -aF "  Logical file over SHOP/ORDERS" $$L; \
	grep -aE "^  AMOUNT +S +7 +11 +2 descending.?$$" $$L; \
	grep -aF "Keys may repeat; equal keys are in arrival order." $$L; \
	grep -aF "Record 5 added." $$L; \
	grep -aE "^  5     0005DAN   00000752026-12-11[|].?$$" $$L; \
	grep -aF "Duplicate key; record 5 has it." $$L; \
	grep -aF "Duplicate key; record 2 has it." $$L; \
	grep -aF "Logical files are built over this file; delete them first (DSPDBR lists them)." $$L; \
	test "$$(grep -aA6 "^File SHOP/BYCUST2 (logical" $$L | grep -aoE "^  [0-9]" | tr -d ' \n')" = 1325; \
	grep -aF "2 rows selected." $$L; \
	grep -aF "That is an index; use DROP INDEX." $$L; \
	grep -aF "CLRPFM clears a physical file; this is a logical file." $$L; \
	test "$$(grep -aA5 "^File SHOP/LOG:" $$L | grep -aoE "^  [0-9]" | tr -d ' \n')" = 213; \
	grep -aE "^  DAY +L +10 +1 +1 descending.?$$" $$L; \
	grep -aF "Files built over SHOP/ORDERS: 0" $$L; \
	test "$$(grep -acF "Object deleted." $$L)" -eq 5; \
	grep -aF "Timer interrupt OK" $$L
	@echo "Keyed and logical files OK"

$(BUILD)/decimal-model-test: tests/decimal_model.c kernel/decimal.c include/open400i.h | $(BUILD)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
		-o $@ tests/decimal_model.c kernel/decimal.c

.PHONY: check-decimal-model
check-decimal-model: $(BUILD)/decimal-model-test
	$(BUILD)/decimal-model-test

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

# ============================================================================
# RELEASE (docs/release.md)
# ============================================================================
# make release builds the kernel and the programs, seeds a fresh data disk
# and packs them with the documents into build/open400i-$(VERSION).tar.gz,
# with SHA256SUMS. The archive is byte-for-byte reproducible: sorted names,
# fixed times and owners, gzip without a name or time, and builds that do
# not record the source directory (-ffile-prefix-map).
RELEASE_NAME = open400i-$(VERSION)
DONATE_URL = $(shell sed -n 's/^#define OPEN400I_DONATE_URL "\(.*\)"/\1/p' include/open400i.h)
RELEASE_DIR = $(BUILD)/release/$(RELEASE_NAME)
RELEASE_DOCS = README.md docs/developer-guide.md docs/plan.md docs/release.md docs/qemu-settings.md docs/architecture/overview.md \
               docs/differences-from-ibm-i.md docs/security-review.md \
               docs/mi-abi-v1.md docs/script-language.md docs/storage-formats.md

.PHONY: release
release: $(TARGET) $(USER_PROGRAM_FILES)
	@grep -qF '"$(VERSION)"' include/open400i.h || { echo "VERSION and OPEN400I_VERSION differ"; exit 1; }
	@rm -rf $(BUILD)/release
	@mkdir -p $(RELEASE_DIR)/docs
	@cp $(TARGET) $(RELEASE_DIR)/open400i.elf
	@python3 tools/seed_qemu_disk.py $(RELEASE_DIR)/open400i-disk.img $(USER_PROGRAM_ARGS) >/dev/null
	@cp README.md LICENSE THIRD_PARTY_NOTICES.md $(RELEASE_DIR)/
	@cp $(filter docs/%,$(RELEASE_DOCS)) $(RELEASE_DIR)/docs/
	@printf '%s\n' '#!/bin/sh' \
		'# Starts Open400i $(VERSION) on QEMU pseries; stop QEMU with Ctrl-A, then X.' \
		'cd "$$(dirname "$$0")"' \
		'exec qemu-system-ppc64 -M pseries -cpu power8 -m 512M -nographic \' \
		'  -nic user,model=spapr-vlan,hostfwd=tcp:127.0.0.1:2323-:23,hostfwd=tcp:127.0.0.1:5250-:5250,hostfwd=tcp:127.0.0.1:4400-:4400,hostfwd=tcp:127.0.0.1:2424-:2424 \' \
		'  -chardev file,id=printer,path=printer.txt,append=on -device spapr-vty,chardev=printer,reg=0x71000020 \' \
		'  -drive file=open400i-disk.img,if=scsi,format=raw -kernel open400i.elf "$$@"' \
		> $(RELEASE_DIR)/run.sh
	@chmod 755 $(RELEASE_DIR)/run.sh
	@chmod 644 $(RELEASE_DIR)/open400i.elf $(RELEASE_DIR)/open400i-disk.img $(RELEASE_DIR)/README.md \
		$(RELEASE_DIR)/LICENSE $(RELEASE_DIR)/THIRD_PARTY_NOTICES.md $(RELEASE_DIR)/docs/*
	@cd $(RELEASE_DIR) && find . -type f ! -name SHA256SUMS | LC_ALL=C sort | sed 's|^\./||' | xargs sha256sum > SHA256SUMS
	@touch -d @0 $$(find $(BUILD)/release)
	@tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner --mode=go-w \
		-C $(BUILD)/release -cf - $(RELEASE_NAME) | gzip -9 -n > $(BUILD)/$(RELEASE_NAME).tar.gz
	@sha256sum $(BUILD)/$(RELEASE_NAME).tar.gz | sed 's| .*build/| |'

# Builds the release twice, from two copies of the source in directories
# with different names, and compares the archives byte for byte.
.PHONY: check-reproducible
check-reproducible:
	@sh tools/reproducible_check.sh
