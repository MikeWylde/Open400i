/*
 * First static ELF loader and MI syscall dispatcher.
 *
 * This is a bring-up path, not a process manager. The fixed hash-MMU mappings
 * enforce the first kernel/user split, but there is no address-space lifecycle,
 * paging policy, or support for concurrent programs yet.
 */
#include "open400i.h"
#include "open400i_abi.h"
#include <stddef.h>

#define ELF_PT_LOAD 1U
#define ELF_PF_EXEC 1U
#define ELF_PF_WRITE 2U
#define ELF_PF_READ 4U
#define ELF_PF_MASK (ELF_PF_EXEC | ELF_PF_WRITE | ELF_PF_READ)
#define ELF_MACHINE_PPC64 21U
#define ELF_TYPE_EXEC 2U
#define USER_MAX_LOAD_BYTES (2U * 1024U * 1024U)
#define USER_VA_START 0x10000000ULL
#define USER_VA_END 0x20000000ULL
#define USER_MAX_WRITE_BYTES 4096U
#define USER_JOB_OUTPUT_BYTES 2048U
#define USER_MAX_OBJECT_LIST_BYTES OPEN400I_OBJECT_LIST_MAX_BYTES
#define USER_MAX_REGIONS 8U
#define USER_MAX_PROGRAM_HEADERS 16U
#define USER_STACK_PAGE_BYTES 4096U
#define MSR_PROBLEM_INSTRUCTION_DATA 0x4030ULL
#define MSR_PROBLEM_STATE 0x4000ULL
/* Seconds a user program may run; CHGTIMLMT changes it (SYSTEM/SETTINGS). */
uint32_t open400i_user_time_limit_seconds = OPEN400I_TIME_LIMIT_DEFAULT;
uint32_t open400i_job_time_limit_seconds;
extern uint64_t open400i_timebase_hz;

struct __attribute__((packed)) elf64_header {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
};

struct __attribute__((packed)) elf64_program_header {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
};

struct user_syscall_frame {
    uint64_t gpr[32];
    uint64_t srr0;
    uint64_t srr1;
    uint64_t kernel_resume_sp;
    uint64_t dar;
    uint64_t dsisr;
    uint64_t timeout_chunks; /* offset 296: full DEC periods still to run */
};
_Static_assert(__builtin_offsetof(struct user_syscall_frame, timeout_chunks) == 296,
               "timeout_chunks offset used by open400i_timeout_vector_handler");

struct user_region {
    uint64_t start;
    uint64_t end;
    uint32_t flags;
};

_Static_assert(sizeof(struct elf64_header) == 64, "ELF64 header layout");
_Static_assert(sizeof(struct elf64_program_header) == 56,
               "ELF64 program-header layout");

extern char __stack_top[];
extern void open400i_syscall_vector_handler(void);
extern void open400i_program_vector_handler(void);
extern void open400i_timeout_vector_handler(void);
extern const uint32_t open400i_timeout_trampoline[];
extern const uint32_t open400i_timeout_trampoline_end[];
extern void open400i_data_vector_handler(void);
extern void open400i_instruction_vector_handler(void);
extern void open400i_alignment_vector_handler(void);
extern void open400i_machine_check_vector_handler(void);
extern void open400i_fp_unavailable_vector_handler(void);
extern void open400i_data_segment_vector_handler(void);
extern void open400i_instruction_segment_vector_handler(void);
extern void open400i_facility_vector_handler(void);
extern void open400i_trace_vector_handler(void);
extern void open400i_vector_unavailable_vector_handler(void);
extern void open400i_vsx_unavailable_vector_handler(void);
extern void open400i_user_resume(void);
extern int open400i_user_enter(uintptr_t entry, uintptr_t user_stack,
                               uintptr_t initial_r3, uintptr_t syscall_frame_address);

volatile int open400i_user_exit_status = -1;
volatile int open400i_user_exit_valid;
volatile int open400i_user_cleanup_ok = 1;
volatile uintptr_t open400i_user_kernel_resume_sp;
volatile uint64_t open400i_user_fault_pc;
volatile uint64_t open400i_user_fault_msr;
volatile uint64_t open400i_user_fault_dar;
volatile uint64_t open400i_user_fault_dsisr;
volatile uint64_t open400i_user_fault_vector;
static struct user_syscall_frame syscall_frame;
static int problem_state_syscall_reported;
/* Kernel-selected training profile for the active sequential job. */
static uint32_t current_job_user_id = OPEN400I_DEFAULT_USER_ID;

/*
 * Parameters for the next program run (CALL program PARM(...)); every run
 * consumes them, so a later run without PARM sees none.
 */
static char user_parameters[OPEN400I_PARAMETER_MAX][OPEN400I_PARAMETER_MAX_BYTES];
static uint32_t user_parameter_lengths[OPEN400I_PARAMETER_MAX];
static uint32_t user_parameter_count;
/* The last run's SET_RESULT text; -1 when it set none. */
static char user_result[OPEN400I_PARAMETER_MAX_BYTES];
static int user_result_length = -1;

int user_program_result(const char **text)
{
    *text = user_result;
    return user_result_length;
}

static uint8_t user_job_output[USER_JOB_OUTPUT_BYTES];
static uint32_t user_job_output_length;
static int user_job_output_truncated;

int user_program_set_identity(uint32_t user_id, uint32_t group_id)
{
    if (user_id == 0 || user_id > UINT16_MAX || group_id == 0 ||
        group_id > UINT16_MAX) return -1;
    current_job_user_id = user_id;
    object_store_set_job_group(group_id);
    return 0;
}
static struct user_region user_regions[USER_MAX_REGIONS];
static uint32_t user_region_count;
static uint64_t user_stack_start;
/*
 * Physical address of the page mapped at user_stack_start. Syscalls run
 * with translation off, so a user pointer into the stack must be turned into
 * this page's address before the kernel reads or writes it; ELF segments are
 * loaded at their virtual addresses, so other user pointers need no change.
 * Before 2026-12-06 stack buffers were not translated: writes from them
 * printed whatever lay at the same physical address, and OBJECT_GET or
 * OBJECT_LIST into a stack buffer wrote over that memory.
 */
static uint64_t user_stack_physical;

/* Kernel-usable address for a user range already checked to lie in one region. */
static uint64_t user_to_kernel(uint64_t address)
{
    if (user_stack_start != 0 && address >= user_stack_start &&
        address - user_stack_start < USER_STACK_PAGE_BYTES)
        return user_stack_physical + (address - user_stack_start);
    return address;
}
static int exception_vectors_installed;

void console_write_bytes(const char *bytes, uint64_t length);

static int in_guest_ram(uint64_t address, uint64_t length)
{
    uint64_t base = open400i_memory_base;
    uint64_t size = open400i_memory_size;
    if (length > size || address < base || address > base + size - length)
        return 0;
    return 1;
}

/* Syscalls may dereference only ranges that the loader mapped for this job. */
static int user_range_accessible(uint64_t address, uint64_t length,
                                 int write_access)
{
    if (length == 0) return 1;
    if (address > UINT64_MAX - length) return 0;
    uint64_t end = address + length;
    for (uint32_t i = 0; i < user_region_count; ++i) {
        const struct user_region *region = &user_regions[i];
        if (address >= region->start && end <= region->end &&
            (region->flags & ELF_PF_READ) != 0 &&
            (!write_access || (region->flags & ELF_PF_WRITE) != 0))
            return 1;
    }
    return 0;
}

static int user_entry_executable(uint64_t address)
{
    for (uint32_t i = 0; i < user_region_count; ++i) {
        const struct user_region *region = &user_regions[i];
        if (address >= region->start && address < region->end &&
            (region->flags & ELF_PF_EXEC) != 0)
            return 1;
    }
    return 0;
}

static int copy_user_object_name(uint64_t address, uint64_t length,
                                 char destination[OPEN400I_OBJECT_NAME_BYTES])
{
    if (length == 0 || length >= OPEN400I_OBJECT_NAME_BYTES ||
        !user_range_accessible(address, length, 0) ||
        !in_guest_ram(user_to_kernel(address), length)) return 0;
    const volatile char *source = (const volatile char *)user_to_kernel(address);
    for (uint64_t i = 0; i < length; ++i) destination[i] = source[i];
    destination[length] = '\0';
    return 1;
}

static int install_vector(uintptr_t vector_store, uintptr_t handler)
{
    if (handler > 0xFFFFFFFFULL) return 0;

    /* Absolute trampoline avoids dependence on the exception-prefix alias. */
    uint32_t upper = (uint32_t)(handler >> 16);
    uint32_t lower = (uint32_t)handler;
    register uintptr_t vector __asm__("r9") = vector_store;
    uint32_t instruction0 = 0x3D800000U | upper; /* lis r12,upper */
    uint32_t instruction1 = 0x618C0000U | (lower & 0xFFFFU);
    __asm__ volatile("stw %0,0(%4)\n\t"
                     "stw %1,4(%4)\n\t"
                     "stw %2,8(%4)\n\t"
                     "stw %3,12(%4)"
                     :: "r"(instruction0), "r"(instruction1),
                        "r"(0x7D8903A6U), "r"(0x4E800420U), "b"(vector)
                     : "memory");
    __asm__ volatile("sync\n\t"
                     "dcbst 0,%0\n\t"
                     "sync\n\t"
                     "icbi 0,%0\n\t"
                     "isync"
                     :: "r"(vector) : "memory");
    return 1;
}

/*
 * The decrementer gets its own trampoline (see syscall.S): the handler may
 * resume the program, so the user's r12 and CTR must survive the jump.
 */
static int install_timeout_vector(uintptr_t vector_store)
{
    uintptr_t handler = (uintptr_t)open400i_timeout_vector_handler;
    if (handler > 0xFFFFFFFFULL) return 0;
    /* Two separate symbols, so compare addresses rather than subtract pointers. */
    uint32_t count = (uint32_t)(((uintptr_t)open400i_timeout_trampoline_end -
                                 (uintptr_t)open400i_timeout_trampoline) / 4U);
    if (count == 0 || count > 64U) return 0;
    volatile uint32_t *vector = (volatile uint32_t *)vector_store;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t word = open400i_timeout_trampoline[i];
        if (i == 5) word = (word & 0xFFFF0000U) | (uint32_t)((handler >> 16) & 0xFFFFU);
        if (i == 6) word = (word & 0xFFFF0000U) | (uint32_t)(handler & 0xFFFFU);
        vector[i] = word;
    }
    for (uint32_t i = 0; i < count; i += 8U) {
        uintptr_t line = vector_store + (uintptr_t)i * 4U;
        __asm__ volatile("dcbst 0,%0\n\tsync\n\ticbi 0,%0" :: "r"(line) : "memory");
    }
    __asm__ volatile("sync\n\tisync" ::: "memory");
    return 1;
}

static int install_vector_pair(uintptr_t offset, uintptr_t handler)
{
    return install_vector(offset, handler) && install_vector(0x400000U + offset, handler);
}

static int install_exception_vectors(void)
{
    if (exception_vectors_installed) return 1;
    /* ELFv2 function pointers referenced through r2 are already relocated. */
    int installed = install_vector(0xC00, (uintptr_t)open400i_syscall_vector_handler) &&
           install_vector(0x300, (uintptr_t)open400i_data_vector_handler) &&
           install_vector(0x400, (uintptr_t)open400i_instruction_vector_handler) &&
           install_vector(0x600, (uintptr_t)open400i_alignment_vector_handler) &&
           install_vector(0x700, (uintptr_t)open400i_program_vector_handler) &&
           install_timeout_vector(0x900) &&
           /* Problem-state exceptions use the pSeries 0x400000 prefix. */
           install_vector(0x400C00, (uintptr_t)open400i_syscall_vector_handler) &&
           install_vector(0x400300, (uintptr_t)open400i_data_vector_handler) &&
           install_vector(0x400400, (uintptr_t)open400i_instruction_vector_handler) &&
           install_vector(0x400600, (uintptr_t)open400i_alignment_vector_handler) &&
           install_vector(0x400700, (uintptr_t)open400i_program_vector_handler) &&
           install_timeout_vector(0x400900);
    /* The rest of the vectors a program or the kernel can reach (2026-12-06),
     * at both the real-mode and the 0x400000 (translated) locations. */
    /* Explicit calls, not a table: a table of function addresses would not
     * be relocated (see the relocation note in the handoff). */
    installed = installed &&
        install_vector_pair(0x200U, (uintptr_t)open400i_machine_check_vector_handler) &&
        install_vector_pair(0x380U, (uintptr_t)open400i_data_segment_vector_handler) &&
        install_vector_pair(0x480U, (uintptr_t)open400i_instruction_segment_vector_handler) &&
        install_vector_pair(0x800U, (uintptr_t)open400i_fp_unavailable_vector_handler) &&
        install_vector_pair(0xD00U, (uintptr_t)open400i_trace_vector_handler) &&
        install_vector_pair(0xF20U, (uintptr_t)open400i_vector_unavailable_vector_handler) &&
        install_vector_pair(0xF40U, (uintptr_t)open400i_vsx_unavailable_vector_handler) &&
        install_vector_pair(0xF60U, (uintptr_t)open400i_facility_vector_handler);
    if (installed) exception_vectors_installed = 1;
    return installed;
}

/*
 * Kernel exception context (2026-12-06): the vectors are installed at boot,
 * and between programs SPRG0/2/3 point at the frame, a static exception
 * stack and the kernel TOC, so a fault in the kernel itself reaches
 * open400i_program_exception_dispatch instead of the firmware's handlers.
 * A program run installs its own stack and puts this back when it ends.
 */
static uint8_t kernel_exception_stack[8192] __attribute__((aligned(16)));

int open400i_exception_context_install(void)
{
    if (!install_exception_vectors()) return 0;
    register uintptr_t kernel_toc __asm__("r2");
    uintptr_t frame_address = (uintptr_t)&syscall_frame;
    uintptr_t stack_top = (uintptr_t)kernel_exception_stack + sizeof(kernel_exception_stack);
    __asm__ volatile("mtspr 272,%0\n\t"
                     "mtspr 274,%1\n\t"
                     "mtspr 275,%2"
                     :: "r"(frame_address), "r"(stack_top), "r"(kernel_toc) : "memory");
    return 1;
}

static int load_program_elf(const uint8_t *image, uint64_t image_size,
                            uintptr_t *entry)
{
    if (image == 0 || image_size < sizeof(struct elf64_header) ||
        image_size > USER_MAX_LOAD_BYTES)
        return 1;

    const struct elf64_header *header =
        (const struct elf64_header *)image;
    if (header->ident[0] != 0x7F || header->ident[1] != 'E' ||
        header->ident[2] != 'L' || header->ident[3] != 'F' ||
        header->ident[4] != 2 || header->ident[5] != 2 ||
        header->ident[6] != 1 || header->version != 1 ||
        header->type != ELF_TYPE_EXEC || header->machine != ELF_MACHINE_PPC64 ||
        header->ehsize != sizeof(struct elf64_header) ||
        header->phentsize != sizeof(struct elf64_program_header) ||
        header->phnum == 0 || header->phnum > USER_MAX_PROGRAM_HEADERS)
        return 2;

    uint64_t table_bytes = (uint64_t)header->phnum * header->phentsize;
    if (header->phoff > image_size || table_bytes > image_size - header->phoff)
        return 3;

    const struct elf64_program_header *programs =
        (const struct elf64_program_header *)(image + header->phoff);
    user_region_count = 0;
    uint32_t loaded = 0;
    uint64_t total_memory = 0;
    for (uint32_t i = 0; i < header->phnum; ++i) {
        const struct elf64_program_header *program = &programs[i];
        if (program->type != ELF_PT_LOAD) continue;
        if (program->memsz == 0) continue;
        if (program->filesz > program->memsz ||
            program->offset > image_size ||
            program->filesz > image_size - program->offset ||
            program->vaddr < USER_VA_START ||
            program->vaddr >= USER_VA_END ||
            program->memsz > USER_VA_END - program->vaddr ||
            program->memsz > UINT64_MAX - program->vaddr ||
            !in_guest_ram(program->vaddr, program->memsz) ||
            program->memsz > USER_MAX_LOAD_BYTES ||
            program->memsz > USER_MAX_LOAD_BYTES - total_memory ||
            (program->flags & ~ELF_PF_MASK) != 0 ||
            (program->flags & ELF_PF_READ) == 0 ||
            ((program->flags & ELF_PF_WRITE) != 0 &&
             (program->flags & ELF_PF_READ) == 0) ||
            (program->align > 1 &&
             ((program->align & (program->align - 1U)) != 0 ||
              (program->vaddr & (program->align - 1U)) !=
              (program->offset & (program->align - 1U)))))
            return 4;
        if (user_region_count >= USER_MAX_REGIONS - 1U) return 7;

        /* Reject overlap with the running kernel and its bootstrap stack. */
        uintptr_t kernel_start = (uintptr_t)__stack_top + open400i_relocation_delta - 16U * 1024U;
        uintptr_t kernel_end = (uintptr_t)__stack_top + open400i_relocation_delta;
        uintptr_t segment_end = program->vaddr + program->memsz;
        if (program->vaddr < kernel_end && segment_end > kernel_start)
            return 5;
        for (uint32_t j = 0; j < user_region_count; ++j) {
            if (program->vaddr < user_regions[j].end &&
                segment_end > user_regions[j].start)
                return 8;
            /*
             * Access rights are set per 4 KiB page, so two segments may not
             * share one: before 2026-12-06 a data segment that started in the
             * text segment's last page was silently read-only.
             */
            uintptr_t page_start = program->vaddr & ~(uintptr_t)4095U;
            uintptr_t page_end = (segment_end + 4095U) & ~(uintptr_t)4095U;
            uintptr_t other_start = user_regions[j].start & ~(uintptr_t)4095U;
            uintptr_t other_end = (user_regions[j].end + 4095U) & ~(uintptr_t)4095U;
            if (page_start < other_end && page_end > other_start)
                return 9;
        }

        volatile uint8_t *destination = (volatile uint8_t *)program->vaddr;
        for (uint64_t j = 0; j < program->filesz; ++j)
            destination[j] = image[program->offset + j];
        for (uint64_t j = program->filesz; j < program->memsz; ++j)
            destination[j] = 0;
        if ((program->flags & ELF_PF_EXEC) != 0) {
            /* POWER requires explicit I-cache invalidation after loading code. */
            for (uintptr_t line = (uintptr_t)program->vaddr & ~127ULL;
                 line < segment_end; line += 128U) {
                __asm__ volatile("dcbst 0,%0\n\t"
                                 "sync\n\t"
                                 "icbi 0,%0"
                                 :: "r"(line) : "memory");
            }
            __asm__ volatile("sync\n\tisync" ::: "memory");
        }
        user_regions[user_region_count++] = (struct user_region) {
            .start = program->vaddr,
            .end = segment_end,
            .flags = program->flags
        };
        total_memory += program->memsz;
        ++loaded;
    }
    if (loaded == 0 || (header->entry & 3U) != 0 ||
        !in_guest_ram(header->entry, 4) || !user_entry_executable(header->entry))
        return 6;
    *entry = header->entry;
    return 0;
}

/* Called by the low-memory system-call vector after it has saved user state. */
int open400i_syscall_dispatch(struct user_syscall_frame *frame)
{
    /* SRR1 preserves the pre-exception MSR; PR must be set for user entry. */
    if (!problem_state_syscall_reported && (frame->srr1 & 0x4000U) != 0) {
        console_write_bytes("Problem-state syscall OK\n", 25);
        problem_state_syscall_reported = 1;
    }
    long number = (long)frame->gpr[0];
    if (number == OPEN400I_SYS_GETUID) {
        frame->gpr[3] = current_job_user_id;
        return 0;
    }
    if (number == OPEN400I_SYS_ABI_VERSION) {
        frame->gpr[3] = OPEN400I_MI_ABI_VERSION;
        return 0;
    }
    if (number == OPEN400I_SYS_WRITE) {
        uint64_t address = frame->gpr[3];
        uint64_t length = frame->gpr[4];
        if (length > USER_MAX_WRITE_BYTES ||
            !user_range_accessible(address, length, 0) ||
            !in_guest_ram(user_to_kernel(address), length)) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        address = user_to_kernel(address);
        uint32_t remaining = USER_JOB_OUTPUT_BYTES - user_job_output_length;
        uint32_t captured = length < remaining ? (uint32_t)length : remaining;
        for (uint32_t i = 0; i < captured; ++i)
            user_job_output[user_job_output_length + i] =
                ((const uint8_t *)address)[i];
        user_job_output_length += captured;
        if (captured < length) user_job_output_truncated = 1;
        console_write_bytes((const char *)address, length);
        frame->gpr[3] = length;
        return 0;
    }
    if (number == OPEN400I_SYS_OBJECT_PUT) {
        uint64_t name_address = frame->gpr[3];
        uint64_t name_length = frame->gpr[4];
        uint64_t data_address = frame->gpr[5];
        uint64_t data_length = frame->gpr[6];
        char name[OPEN400I_OBJECT_NAME_BYTES] = {0};
        if (data_length > OPEN400I_OBJECT_MAX_BYTES ||
            !copy_user_object_name(name_address, name_length, name) ||
            (data_length != 0 &&
             (!user_range_accessible(data_address, data_length, 0) ||
              !in_guest_ram(user_to_kernel(data_address), data_length)))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        data_address = user_to_kernel(data_address);
        frame->gpr[3] = (uint64_t)(int64_t)object_store_put_as(
            current_job_user_id,
            name, (uint32_t)name_length, (const void *)data_address,
            (uint32_t)data_length);
        return 0;
    }
    if (number == OPEN400I_SYS_OBJECT_GET) {
        uint64_t name_address = frame->gpr[3];
        uint64_t name_length = frame->gpr[4];
        uint64_t data_address = frame->gpr[5];
        uint64_t capacity = frame->gpr[6];
        char name[OPEN400I_OBJECT_NAME_BYTES] = {0};
        if (capacity > OPEN400I_OBJECT_MAX_BYTES ||
            !copy_user_object_name(name_address, name_length, name) ||
            (capacity != 0 &&
             (!user_range_accessible(data_address, capacity, 1) ||
              !in_guest_ram(user_to_kernel(data_address), capacity)))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        data_address = user_to_kernel(data_address);
        int result = object_store_get_as(current_job_user_id, name,
                                      (uint32_t)name_length,
                                      (void *)data_address, (uint32_t)capacity);
        frame->gpr[3] = (uint64_t)(int64_t)result;
        return 0;
    }
    if (number == OPEN400I_SYS_OBJECT_DELETE) {
        char name[OPEN400I_OBJECT_NAME_BYTES] = {0};
        if (!copy_user_object_name(frame->gpr[3], frame->gpr[4], name)) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        frame->gpr[3] = (uint64_t)(int64_t)object_store_delete_as(
            current_job_user_id, name, (uint32_t)frame->gpr[4]);
        return 0;
    }
    if (number == OPEN400I_SYS_OBJECT_LIST) {
        uint64_t buffer = frame->gpr[3];
        uint64_t capacity = frame->gpr[4];
        if (capacity > USER_MAX_OBJECT_LIST_BYTES ||
            (capacity != 0 &&
             (!user_range_accessible(buffer, capacity, 1) ||
              !in_guest_ram(user_to_kernel(buffer), capacity)))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        buffer = user_to_kernel(buffer);
        frame->gpr[3] = (uint64_t)(int64_t)object_store_list_as(
            current_job_user_id, (void *)buffer, (uint32_t)capacity);
        return 0;
    }
    if (number == OPEN400I_SYS_OBJECT_PUBLIC_READ ||
        number == OPEN400I_SYS_OBJECT_GROUP_READ) {
        char name[OPEN400I_OBJECT_NAME_BYTES] = {0};
        uint64_t enabled = frame->gpr[5];
        if (enabled > 1U) {
            frame->gpr[3] = (uint64_t)-22; /* EINVAL */
            return 0;
        }
        if (!copy_user_object_name(frame->gpr[3], frame->gpr[4], name)) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        int result = number == OPEN400I_SYS_OBJECT_PUBLIC_READ
            ? object_store_set_public_read_as(current_job_user_id, name,
                (uint32_t)frame->gpr[4], (int)enabled)
            : object_store_set_group_read_as(current_job_user_id, name,
                (uint32_t)frame->gpr[4], (int)enabled);
        frame->gpr[3] = (uint64_t)(int64_t)result;
        return 0;
    }
    if (number == OPEN400I_SYS_DTAQ_SEND || number == OPEN400I_SYS_DTAQ_RECEIVE) {
        uint64_t name_address = frame->gpr[3];
        uint64_t name_length = frame->gpr[4];
        uint64_t data_address = frame->gpr[5];
        uint64_t length = frame->gpr[6];
        int receive = number == OPEN400I_SYS_DTAQ_RECEIVE;
        char name[OPEN400I_OBJECT_NAME_BYTES] = {0};
        if (!copy_user_object_name(name_address, name_length, name)) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        /* A longer receive buffer is fine; only the most an entry can use is checked. */
        if (receive && length > OPEN400I_DATA_QUEUE_MAX_ENTRY)
            length = OPEN400I_DATA_QUEUE_MAX_ENTRY;
        if (!receive && length > OPEN400I_DATA_QUEUE_MAX_ENTRY) {
            frame->gpr[3] = (uint64_t)-90; /* EMSGSIZE */
            return 0;
        }
        if (length != 0 &&
            (!user_range_accessible(data_address, length, receive) ||
             !in_guest_ram(user_to_kernel(data_address), length))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        data_address = user_to_kernel(data_address);
        /* A keyed receive: r7 the key, r8 its length | order << 8. */
        uint64_t key_address = receive ? frame->gpr[7] : 0;
        uint64_t key_length = receive ? (frame->gpr[8] & 0xFFU) : 0;
        uint64_t key_order = receive ? (frame->gpr[8] >> 8) : 0;
        char key[OPEN400I_DATA_QUEUE_MAX_KEY];
        if (key_length > OPEN400I_DATA_QUEUE_MAX_KEY || key_order > 0xFFU) {
            frame->gpr[3] = (uint64_t)-22; /* EINVAL */
            return 0;
        }
        if (key_length != 0) {
            if (!user_range_accessible(key_address, key_length, 0) ||
                !in_guest_ram(user_to_kernel(key_address), key_length)) {
                frame->gpr[3] = (uint64_t)-14; /* EFAULT */
                return 0;
            }
            const char *source = (const char *)user_to_kernel(key_address);
            for (uint64_t i = 0; i < key_length; ++i) key[i] = source[i];
        }
        int result = receive
            ? data_queue_receive_key_as(current_job_user_id, name, (uint32_t)name_length,
                                        key, (uint32_t)key_length, (uint32_t)key_order,
                                        (char *)data_address, (uint32_t)length)
            : data_queue_send_as(current_job_user_id, name, (uint32_t)name_length,
                                 (const char *)data_address, (uint32_t)length);
        frame->gpr[3] = (uint64_t)(int64_t)result;
        return 0;
    }
    if (number >= OPEN400I_SYS_RECORD_READ && number <= OPEN400I_SYS_RECORD_DELETE) {
        char name[OPEN400I_OBJECT_NAME_BYTES] = {0};
        if (!copy_user_object_name(frame->gpr[3], frame->gpr[4], name)) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        uint32_t name_length = (uint32_t)frame->gpr[4];
        /* (input address, input length, output address, output capacity) */
        uint64_t in = 0, in_length = 0, out = 0, capacity = 0;
        if (number == OPEN400I_SYS_RECORD_READ) {
            out = frame->gpr[6];
            capacity = frame->gpr[7];
        } else if (number == OPEN400I_SYS_RECORD_UPDATE) {
            in = frame->gpr[6];
            in_length = frame->gpr[7];
        } else if (number == OPEN400I_SYS_RECORD_DELETE) {
            /* rrn only */
        } else if (number == OPEN400I_SYS_RECORD_READ_KEY ||
                   number == OPEN400I_SYS_RECORD_READ_NEXT) {
            in = frame->gpr[5];
            in_length = frame->gpr[6];
            out = frame->gpr[7];
            capacity = frame->gpr[8];
        } else {
            in = frame->gpr[5];
            in_length = frame->gpr[6];
        }
        if (in_length > OPEN400I_RECORD_MAX_LENGTH) {
            frame->gpr[3] = (uint64_t)(number == OPEN400I_SYS_RECORD_ADD ||
                                       number == OPEN400I_SYS_RECORD_UPDATE ? -90 : -22);
            return 0;
        }
        if (capacity > OPEN400I_RECORD_MAX_LENGTH) capacity = OPEN400I_RECORD_MAX_LENGTH;
        if ((in_length != 0 && (!user_range_accessible(in, in_length, 0) ||
                                !in_guest_ram(user_to_kernel(in), in_length))) ||
            (capacity != 0 && (!user_range_accessible(out, capacity, 1) ||
                               !in_guest_ram(user_to_kernel(out), capacity)))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        const char *input = (const char *)user_to_kernel(in);
        char *output = (char *)user_to_kernel(out);
        int result;
        uint64_t rrn = frame->gpr[5];
        if ((number == OPEN400I_SYS_RECORD_READ || number == OPEN400I_SYS_RECORD_UPDATE ||
             number == OPEN400I_SYS_RECORD_DELETE) && rrn > UINT32_MAX)
            result = -61;
        else if (number == OPEN400I_SYS_RECORD_READ)
            result = record_file_read_as(current_job_user_id, name, name_length,
                                         (uint32_t)rrn, output, (uint32_t)capacity);
        else if (number == OPEN400I_SYS_RECORD_UPDATE)
            result = record_file_update_as(current_job_user_id, name, name_length,
                                           (uint32_t)rrn, input, (uint32_t)in_length);
        else if (number == OPEN400I_SYS_RECORD_DELETE)
            result = record_file_delete_as(current_job_user_id, name, name_length,
                                           (uint32_t)rrn);
        else if (number == OPEN400I_SYS_RECORD_READ_NEXT)
            result = record_file_read_next_as(current_job_user_id, name, name_length,
                                              input, (uint32_t)in_length, output,
                                              (uint32_t)capacity);
        else if (number == OPEN400I_SYS_RECORD_READ_KEY)
            result = record_file_read_key_as(current_job_user_id, name, name_length,
                                             input, (uint32_t)in_length, output,
                                             (uint32_t)capacity);
        else
            result = record_file_add_as(current_job_user_id, name, name_length,
                                        input, (uint32_t)in_length);
        frame->gpr[3] = (uint64_t)(int64_t)result;
        return 0;
    }
    if (number == OPEN400I_SYS_RECORD_DESCRIBE) {
        char name[OPEN400I_OBJECT_NAME_BYTES] = {0};
        uint64_t out = frame->gpr[5];
        uint64_t capacity = frame->gpr[6];
        if (capacity > OPEN400I_RECORD_DESCRIBE_MAX_BYTES)
            capacity = OPEN400I_RECORD_DESCRIBE_MAX_BYTES;
        if (!copy_user_object_name(frame->gpr[3], frame->gpr[4], name) ||
            (capacity != 0 && (!user_range_accessible(out, capacity, 1) ||
                               !in_guest_ram(user_to_kernel(out), capacity)))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        frame->gpr[3] = (uint64_t)(int64_t)record_file_describe_as(
            current_job_user_id, name, (uint32_t)frame->gpr[4],
            (uint8_t *)user_to_kernel(out), (uint32_t)capacity);
        return 0;
    }
    if (number == OPEN400I_SYS_SET_RESULT) {
        uint64_t text = frame->gpr[3];
        uint64_t length = frame->gpr[4];
        if (length > OPEN400I_PARAMETER_MAX_BYTES) {
            frame->gpr[3] = (uint64_t)-90; /* EMSGSIZE */
            return 0;
        }
        if (length != 0 && (!user_range_accessible(text, length, 0) ||
                            !in_guest_ram(user_to_kernel(text), length))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        const char *source = (const char *)user_to_kernel(text);
        for (uint64_t i = 0; i < length; ++i) user_result[i] = source[i];
        user_result_length = (int)length;
        frame->gpr[3] = 0;
        return 0;
    }
    if (number == OPEN400I_SYS_PARAMETER) {
        uint64_t index = frame->gpr[3];
        uint64_t buffer = frame->gpr[4];
        uint64_t capacity = frame->gpr[5];
        if (index >= user_parameter_count) {
            frame->gpr[3] = (uint64_t)-61; /* ENODATA */
            return 0;
        }
        uint32_t length = user_parameter_lengths[index];
        if (capacity < length) {
            frame->gpr[3] = (uint64_t)-75; /* EOVERFLOW */
            return 0;
        }
        if (length != 0 && (!user_range_accessible(buffer, length, 1) ||
                            !in_guest_ram(user_to_kernel(buffer), length))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        char *out = (char *)user_to_kernel(buffer);
        for (uint32_t i = 0; i < length; ++i) out[i] = user_parameters[index][i];
        frame->gpr[3] = length;
        return 0;
    }
    if (number == OPEN400I_SYS_EXIT) {
        open400i_user_exit_status = (int)frame->gpr[3];
        open400i_user_exit_valid = 1;
        frame->gpr[3] = (uint64_t)(int64_t)open400i_user_exit_status;
        frame->gpr[1] = open400i_user_kernel_resume_sp;
        frame->srr0 = (uintptr_t)open400i_user_resume;
        __asm__ volatile("mfmsr %0" : "=r"(frame->srr1));
        frame->srr1 &= ~MSR_PROBLEM_INSTRUCTION_DATA;
        return 1;
    }

    frame->gpr[3] = (uint64_t)-38; /* ENOSYS */
    return 0;
}

/* Recover to the kernel after a user-side program exception and keep the
 * saved state for diagnosis instead of falling into SLOF's monitor. */
static void kernel_exception_stop(const struct user_syscall_frame *frame);

int open400i_program_exception_dispatch(struct user_syscall_frame *frame)
{
    /* A fault in supervisor state is a kernel bug: never resume from it. */
    if ((frame->srr1 & MSR_PROBLEM_STATE) == 0U) kernel_exception_stop(frame);
    open400i_user_fault_pc = frame->srr0;
    open400i_user_fault_msr = frame->srr1;
    open400i_user_fault_dar = frame->dar;
    open400i_user_fault_dsisr = frame->dsisr;
    open400i_user_fault_vector = frame->gpr[0];
    open400i_user_exit_status = -1;
    open400i_user_exit_valid = 0;
    problem_state_syscall_reported = 0;
    frame->gpr[3] = (uint64_t)-1;
    frame->gpr[1] = open400i_user_kernel_resume_sp;
    frame->srr0 = (uintptr_t)open400i_user_resume;
    __asm__ volatile("mfmsr %0" : "=r"(frame->srr1));
    frame->srr1 &= ~MSR_PROBLEM_INSTRUCTION_DATA;
    return 1;
}

static void fault_write_text(const char *text)
{
    uint32_t length = 0;
    while (text[length] != '\0') ++length;
    console_write_bytes(text, length);
}

static void fault_write_hex64(uint64_t value)
{
    static const char hex[] = "0123456789ABCDEF";
    for (int shift = 60; shift >= 0; shift -= 4)
        console_write_bytes(&hex[(value >> shift) & 0xFU], 1);
}

/*
 * The kernel itself took an exception (SRR1 says supervisor state). Its
 * state can no longer be trusted, so this reports what happened and stops
 * the system rather than resuming: no further disk writes, so the object
 * log keeps its last committed record.
 */
static void kernel_exception_stop(const struct user_syscall_frame *frame)
{
    static const char hex[] = "0123456789ABCDEF";
    console_write_bytes("Kernel exception VEC=", 21);
    console_write_bytes(&hex[frame->gpr[0] & 0xFU], 1);
    console_write_bytes(" PC=0x", 6);
    fault_write_hex64(frame->srr0);
    console_write_bytes(" SRR1=0x", 8);
    fault_write_hex64(frame->srr1);
    console_write_bytes(" DAR=0x", 7);
    fault_write_hex64(frame->dar);
    console_write_bytes(" DSISR=0x", 9);
    fault_write_hex64(frame->dsisr);
    console_write_bytes(" LR=0x", 6);
    fault_write_hex64(frame->gpr[27]);
    console_write_bytes("\r\n", 2);
    fault_write_text("System stopped: the kernel itself failed. Restart the system.\n");
    for (;;) __asm__ volatile("or 27,27,27" ::: "memory");
}

static void report_user_fault(void)
{
    static const char digits[] = "0123456789ABCDEF";
    console_write_bytes("User fault VEC=", 15);
    console_write_bytes(&digits[open400i_user_fault_vector & 0xFU], 1);
    console_write_bytes(" PC=0x", 6);
    for (int shift = 60; shift >= 0; shift -= 4) {
        char digit = digits[(open400i_user_fault_pc >> shift) & 0xFU];
        console_write_bytes(&digit, 1);
    }
    console_write_bytes(" SRR1=0x", 8);
    for (int shift = 60; shift >= 0; shift -= 4) {
        char digit = digits[(open400i_user_fault_msr >> shift) & 0xFU];
        console_write_bytes(&digit, 1);
    }
    console_write_bytes(" DAR=0x", 7);
    for (int shift = 60; shift >= 0; shift -= 4) {
        char digit = digits[(open400i_user_fault_dar >> shift) & 0xFU];
        console_write_bytes(&digit, 1);
    }
    console_write_bytes(" DSISR=0x", 9);
    for (int shift = 60; shift >= 0; shift -= 4) {
        char digit = digits[(open400i_user_fault_dsisr >> shift) & 0xFU];
        console_write_bytes(&digit, 1);
    }
    console_write_bytes("\r\n", 2);
    /*
     * The same in words (2026-12-06). DAR and DSISR only mean something
     * for vectors 3 and 6; SRR1 bits 43-45 say why a program interrupt
     * (vector 7) happened.
     */
    uint64_t vector = open400i_user_fault_vector & 0xFU;
    uint64_t address = open400i_user_fault_dar;
    int show_address = 1;
    if (vector == 3U) {
        fault_write_text((open400i_user_fault_dsisr & 0x02000000U) != 0U
            ? "Program ended: it wrote to storage it may not change, at 0x"
            : "Program ended: it read storage it may not use, at 0x");
    } else if (vector == 4U) {
        fault_write_text("Program ended: it jumped to an address it may not run, 0x");
        address = open400i_user_fault_pc;
    } else if (vector == 6U) {
        fault_write_text("Program ended: unaligned storage access, at 0x");
    } else if (vector == 7U && (open400i_user_fault_msr & 0x40000U) != 0U) {
        fault_write_text("Program ended: privileged instruction.");
        show_address = 0;
    } else if (vector == 7U && (open400i_user_fault_msr & 0x20000U) != 0U) {
        fault_write_text("Program ended: trap instruction.");
        show_address = 0;
    } else if (vector == 7U) {
        fault_write_text("Program ended: illegal instruction.");
        show_address = 0;
    } else if (vector == 10U) {
        fault_write_text("Program ended: it used an address outside its storage, 0x");
    } else if (vector == 11U) {
        fault_write_text("Program ended: it jumped to an address outside its storage, 0x");
        address = open400i_user_fault_pc;
    } else if (vector == 8U) {
        fault_write_text("Program ended: floating-point instructions are not available.");
        show_address = 0;
    } else if (vector == 14U) {
        fault_write_text("Program ended: vector instructions are not available.");
        show_address = 0;
    } else if (vector == 15U) {
        fault_write_text("Program ended: VSX instructions are not available.");
        show_address = 0;
    } else if (vector == 12U) {
        fault_write_text("Program ended: that processor facility is not available.");
        show_address = 0;
    } else if (vector == 2U) {
        fault_write_text("Program ended: machine check (hardware error).");
        show_address = 0;
    } else {
        fault_write_text("Program ended: unexpected exception.");
        show_address = 0;
    }
    if (show_address) {
        int started = 0;
        for (int shift = 60; shift >= 0; shift -= 4) {
            uint64_t nibble = (address >> shift) & 0xFU;
            if (nibble == 0U && !started && shift != 0) continue;
            started = 1;
            console_write_bytes(&digits[nibble], 1);
        }
        fault_write_text(".");
    }
    fault_write_text("\n");
}

void user_program_clear_parameters(void)
{
    user_parameter_count = 0;
}

/* Returns 0, or -1 when there are already OPEN400I_PARAMETER_MAX or it is too long. */
int user_program_add_parameter(const char *text, uint32_t length)
{
    if (user_parameter_count >= OPEN400I_PARAMETER_MAX ||
        length > OPEN400I_PARAMETER_MAX_BYTES) return -1;
    for (uint32_t i = 0; i < length; ++i)
        user_parameters[user_parameter_count][i] = text[i];
    user_parameter_lengths[user_parameter_count++] = length;
    return 0;
}

static int user_program_run_once(const uint8_t *program_image, uint64_t program_size);

int user_program_run(const uint8_t *program_image, uint64_t program_size)
{
    user_result_length = -1;
    int status = user_program_run_once(program_image, program_size);
    user_parameter_count = 0;
    return status;
}

static int user_program_run_once(const uint8_t *program_image, uint64_t program_size)
{
    void *user_stack_page = 0;
    void *exception_stack_page = 0;
    int status = 0;
    user_region_count = 0;
    user_job_output_length = 0;
    user_job_output_truncated = 0;
    for (uint32_t i = 0; i < USER_JOB_OUTPUT_BYTES; ++i)
        user_job_output[i] = 0;
    open400i_user_exit_status = -1;
    open400i_user_exit_valid = 0;
    open400i_user_cleanup_ok = 1;
    uintptr_t entry = 0;
    status = load_program_elf(program_image, program_size, &entry);
    if (status != 0) return 0x100 | status;
    if (!install_exception_vectors()) return 0x200;
    console_write_bytes("Launching MI ELF\n", 17);

    user_stack_page = page_alloc();
    exception_stack_page = page_alloc();
    if (user_stack_page == 0 || exception_stack_page == 0) {
        status = 0x300;
        goto cleanup;
    }
    open400i_user_exit_status = -1;
    for (uint32_t i = 0; i < sizeof(syscall_frame) / sizeof(uint64_t); ++i)
        ((volatile uint64_t *)&syscall_frame)[i] = 0;

    uintptr_t frame_address = (uintptr_t)&syscall_frame;
    uintptr_t exception_stack_top = (uintptr_t)exception_stack_page + 4096U;
    register uintptr_t kernel_toc __asm__("r2");

    /* Enable identity translation before asking rfid to enter problem state. */
    if (!mmu_enable_bootstrap()) {
        status = 0x400;
        goto cleanup;
    }
    for (uint32_t i = 0; i < user_region_count; ++i) {
        const struct user_region *region = &user_regions[i];
        if (!mmu_map_user_range(region->start, region->end - region->start,
                                (region->flags & ELF_PF_READ) != 0,
                                (region->flags & ELF_PF_WRITE) != 0,
                                (region->flags & ELF_PF_EXEC) != 0)) {
            status = 0x500;
            goto cleanup;
        }
    }
    user_stack_start = mmu_user_stack_top() - USER_STACK_PAGE_BYTES;
    user_stack_physical = (uintptr_t)user_stack_page;
    if (!mmu_map_user_page((uintptr_t)user_stack_start,
                           (uintptr_t)user_stack_page, 0)) {
        status = 0x501;
        goto cleanup;
    }
    user_regions[user_region_count++] = (struct user_region) {
        .start = user_stack_start,
        .end = user_stack_start + USER_STACK_PAGE_BYTES,
        .flags = ELF_PF_READ | ELF_PF_WRITE
    };
    console_write_bytes("PPC64 bootstrap MMU OK\n", 23);

    /* H_ENTER calls may clobber SPRGs, so install the exception context only
     * after the final mapping operation, immediately before user mode. */
    __asm__ volatile("mtspr 272,%0\n\t" /* SPRG0: syscall frame */
                     "mtspr 274,%1\n\t" /* SPRG2: exception stack */
                     "mtspr 275,%2"      /* SPRG3: kernel TOC */
                     :: "r"(frame_address), "r"(exception_stack_top),
                        "r"(kernel_toc) : "memory");

    problem_state_syscall_reported = 0;
    open400i_user_exit_status = -1;
    /*
     * Time limit: user mode runs with EE set, so the decrementer interrupts
     * a program that is still running after the limit's worth of timebase
     * (system calls included). DEC holds at most 0x7FFFFFFF ticks, so the
     * limit is split: the first DEC value is the remainder and each further
     * full period is one timeout chunk, counted down by the handler. Writing
     * DEC here also clears a decrementer left pending by an earlier program
     * or the boot test.
     */
    uint32_t limit_seconds = open400i_job_time_limit_seconds != 0
        ? open400i_job_time_limit_seconds : open400i_user_time_limit_seconds;
    uint64_t limit_ticks = open400i_timebase_hz * limit_seconds;
    if (limit_ticks == 0) limit_ticks = 1;
    const uint64_t period = 0x7FFFFFFFULL;
    uint64_t chunks = (limit_ticks - 1U) / period;
    uint64_t first = limit_ticks - chunks * period;
    syscall_frame.timeout_chunks = chunks;
    __asm__ volatile("mtspr 22,%0" :: "r"(first) : "memory");
    int result = open400i_user_enter(entry, mmu_user_stack_top() - 64U, 0,
                                     frame_address);
    if (result != 0 && !open400i_user_exit_valid) {
        if (open400i_user_fault_vector == 9) {
            static const char stopped[] = "Program stopped: time limit (";
            static const char tail[] = " s) exceeded.\n";
            char digits[10];
            uint32_t length = 0;
            uint32_t value = limit_seconds;
            do {
                digits[sizeof(digits) - 1U - length] = (char)('0' + value % 10U);
                value /= 10U;
                ++length;
            } while (value != 0 && length < sizeof(digits));
            console_write_bytes(stopped, sizeof(stopped) - 1U);
            console_write_bytes(digits + sizeof(digits) - length, length);
            console_write_bytes(tail, sizeof(tail) - 1U);
            result = 0x900;
        } else {
            report_user_fault();
        }
    }
    status = result;

cleanup:
    if (!mmu_unmap_user_mappings()) {
        status = 0x700;
        open400i_user_cleanup_ok = 0;
    }
    user_region_count = 0;
    user_stack_start = 0;
    if (exception_stack_page != 0 && !page_free(exception_stack_page)) {
        status = 0x702;
        open400i_user_cleanup_ok = 0;
    }
    if (user_stack_page != 0 && !page_free(user_stack_page)) {
        status = 0x703;
        open400i_user_cleanup_ok = 0;
    }
    /* The program's exception stack is gone; back to the kernel's. */
    (void)open400i_exception_context_install();
    return status;
}

uint32_t user_program_output(const uint8_t **output)
{
    if (output != 0) *output = user_job_output;
    return user_job_output_length;
}

int user_program_output_truncated(void)
{
    return user_job_output_truncated;
}
