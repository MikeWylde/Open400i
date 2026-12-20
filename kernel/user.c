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
/* The ELF image itself is read into the staging area (32 MiB since 2026-12-07). */
#define USER_MAX_IMAGE_BYTES ((uint32_t)OPEN400I_PROGRAM_MAX)
/* Memory of all segments together, .bss included (2026-12-06: was 2 MiB). */
#define USER_MAX_LOAD_BYTES (62U * 1024U * 1024U)
#define USER_VA_START 0x10000000ULL
/* Segments end below the stack: [USER_VA_START, stack top - stack size). */
#define USER_VA_END (0x14000000ULL - USER_STACK_BYTES)
#define USER_MAX_WRITE_BYTES 4096U
#define USER_JOB_OUTPUT_BYTES 2048U
#define USER_MAX_OBJECT_LIST_BYTES OPEN400I_OBJECT_LIST_MAX_BYTES
#define USER_MAX_REGIONS 8U
#define USER_MAX_PROGRAM_HEADERS 16U
/*
 * The user stack (2026-12-06: was one 4 KiB page): 1 MiB right below the
 * stack top, mapped at its own physical address like the ELF segments, so
 * system calls need no translation for stack buffers either.
 */
#define USER_STACK_BYTES (1024U * 1024U)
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
    /* Time slices (2026-12-14), see open400i_slice_dispatch. */
    uint64_t slice_ticks;    /* 304: nonzero: the program runs in slices */
    uint64_t limit_left;     /* 312: time-limit ticks still to run */
    uint64_t dec_programmed; /* 320: the decrementer value last set */
    uint64_t save[38];       /* 328: r0-r31, CR, CTR, LR, XER, SRR0, SRR1 */
};
_Static_assert(__builtin_offsetof(struct user_syscall_frame, timeout_chunks) == 296,
               "timeout_chunks offset used by open400i_timeout_vector_handler");
_Static_assert(__builtin_offsetof(struct user_syscall_frame, slice_ticks) == 304 &&
               __builtin_offsetof(struct user_syscall_frame, save) == 328,
               "slice offsets used by open400i_timeout_vector_handler");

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
extern const uint32_t open400i_external_trampoline[];
extern const uint32_t open400i_external_trampoline_end[];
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
/*
 * User contexts (2026-12-14): the state of a running program (its system
 * call frame, regions, heap, parameters, output, the programs it called,
 * its exception stacks) lives in one struct user_context per address space
 * (MMU_SPACES), so programs of jobs that run side by side (RUNJOB *ALL
 * MAXACT) each keep theirs. The names below stand for the current
 * context's fields. user_context_select() changes the context: it also
 * moves the exported open400i_user_* values and the floating-point
 * registers, and selects the context's address space.
 */
#define USER_CALL_DEPTH 4U
#define USER_EXCEPTION_STACK_BYTES 16384U
struct user_context {
    struct user_syscall_frame frame;
    int syscall_reported;
    uint32_t job_user_id;
    uint32_t sql_session;
    char parameters[OPEN400I_PARAMETER_MAX][OPEN400I_PARAMETER_MAX_BYTES];
    uint32_t parameter_lengths[OPEN400I_PARAMETER_MAX];
    uint32_t parameter_count;
    char result[OPEN400I_PARAMETER_MAX_BYTES];
    int result_length;
    uint8_t job_output[USER_JOB_OUTPUT_BYTES];
    uint32_t job_output_length;
    int job_output_truncated;
    struct user_region regions[USER_MAX_REGIONS];
    uint32_t region_count;
    uint64_t stack_start;
    uint64_t heap_start;
    uint64_t heap_end;
    int heap_region;
    uintptr_t sprg0, sprg2, sprg3;
    uint32_t call_depth;
    uint64_t call_save_used;
    uint8_t *call_save;
    uint64_t call_save_bytes;
    uint32_t running;        /* program runs (nested calls counted) */
    /* The exported values, kept here while another context runs. */
    int exit_status;
    int exit_valid;
    int cleanup_ok;
    uintptr_t resume_sp;
    uint64_t fault_pc, fault_msr, fault_dar, fault_dsisr, fault_vector;
    uint64_t fp[33];
    uint8_t exception_stacks[USER_CALL_DEPTH][USER_EXCEPTION_STACK_BYTES]
        __attribute__((aligned(16)));
};
static struct user_context user_contexts[MMU_SPACES];
static struct user_context *user_context_now;
static uint32_t user_context_index;
static uint32_t user_sql_runs;
static void user_context_setup(void);

static inline struct user_context *user_ctx(void)
{
    if (user_context_now == 0) user_context_setup();
    return user_context_now;
}
#define syscall_frame (user_ctx()->frame)
#define problem_state_syscall_reported (user_ctx()->syscall_reported)
/* Kernel-selected training profile for the active job. */
#define current_job_user_id (user_ctx()->job_user_id)
/* SQL statements of a program (and the programs it calls) form one
 * session; an open transaction ends with the program. */
#define user_sql_session (user_ctx()->sql_session)


/*
 * Parameters for the next program run (CALL program PARM(...)); every run
 * consumes them, so a later run without PARM sees none.
 */
#define user_parameters (user_ctx()->parameters)
#define user_parameter_lengths (user_ctx()->parameter_lengths)
#define user_parameter_count (user_ctx()->parameter_count)
/* The last run's SET_RESULT text; -1 when it set none. */
#define user_result (user_ctx()->result)
#define user_result_length (user_ctx()->result_length)

int user_program_result(const char **text)
{
    *text = user_result;
    return user_result_length;
}

#define user_job_output (user_ctx()->job_output)
#define user_job_output_length (user_ctx()->job_output_length)
#define user_job_output_truncated (user_ctx()->job_output_truncated)

int user_program_set_identity(uint32_t user_id, uint32_t group_id)
{
    if (user_id == 0 || user_id > UINT16_MAX || group_id == 0 ||
        group_id > UINT16_MAX) return -1;
    current_job_user_id = user_id;
    object_store_set_job_group(group_id);
    return 0;
}
#define user_regions (user_ctx()->regions)
#define user_region_count (user_ctx()->region_count)
#define user_stack_start (user_ctx()->stack_start)

/*
 * Kernel-usable address for a user range already checked to lie in one
 * region. Syscalls run with translation off; every user region (ELF
 * segments and, since the 1 MiB stack of 2026-12-06, the stack too) is
 * mapped at its own physical address, so the address is used as it is.
 * (Before that the stack was a separately allocated page that needed
 * translating here.)
 */
static uint64_t user_to_kernel(uint64_t address)
{
    /* Since 2026-12-14 the current address space's RAM (space 0: itself). */
    return (uint64_t)mmu_user_to_physical((uintptr_t)address);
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

/*
 * Idle (2026-12-11): instead of spinning while it waits for a key, the
 * kernel gives the processor back with H_CEDE until the decrementer
 * fires. H_CEDE returns with MSR[EE] set, so the tick is taken at once by
 * the ordinary 0x900 handler; SPRG0 points at idle_frame meanwhile, whose
 * huge chunk count makes that handler reload DEC and resume (it touches
 * only the frame's gpr[29..31] slots, which here hold nothing). EE is
 * cleared again right after. The decrementer of a program waiting in a
 * system call keeps counting: what it had left, less the time asleep, is
 * put back.
 */
static struct user_syscall_frame idle_frame;
volatile uint64_t open400i_idle_cedes;

/*
 * Device interrupts (2026-12-11), through the XICS interrupt controller
 * that QEMU pseries offers with a POWER8 processor. At boot the virtual
 * devices' interrupts are routed to this processor (RTAS ibm,set-xive and
 * ibm,int-on) and the devices are told to raise them (H_VIO_SIGNAL); a
 * device that refuses (QEMU's console does) is left to the tick. The
 * processor's priority (CPPR) lets them through only while
 * open400i_idle_wait sleeps, so an arriving LAN frame ends the sleep at
 * once instead of at the next tick; the 0x500 code (syscall.S) accepts and
 * ends each one. Everywhere else the kernel still polls, as before.
 */
static uint64_t external_save[20] __attribute__((aligned(16)));
static int interrupts_ready;

static long user_hcall2(uint64_t opcode, uint64_t a0, uint64_t a1)
{
    register uint64_t r3 __asm__("r3") = opcode;
    register uint64_t r4 __asm__("r4") = a0;
    register uint64_t r5 __asm__("r5") = a1;
    __asm__ volatile("sc 1"
                     : "+r"(r3), "+r"(r4), "+r"(r5)
                     :
                     : "memory", "r0", "r6", "r7", "r8", "r9", "r10", "r11", "r12",
                       "cr0", "ctr", "xer", "lr");
    return (long)r3;
}

/* An RTAS call with up to 3 arguments and one result; the status or -1. */
static int32_t user_rtas(uint32_t token, uint32_t nargs, uint32_t a0, uint32_t a1, uint32_t a2)
{
    static uint32_t args[8] __attribute__((aligned(16)));
    args[0] = token;
    args[1] = nargs;
    args[2] = 1;
    args[3] = a0;
    args[4] = a1;
    args[5] = a2;
    args[3U + nargs] = 0xFFFFFFFFU;
    if (user_hcall2(0xF000, (uint64_t)(uintptr_t)args, 0) != 0) return -1; /* KVMPPC_H_RTAS */
    return (int32_t)args[3U + nargs];
}

static int install_external_vector(uintptr_t vector_store)
{
    uintptr_t save = (uintptr_t)external_save;
    if (save > 0xFFFFFFFFULL) return 0;
    uint32_t count = (uint32_t)(((uintptr_t)open400i_external_trampoline_end -
                                 (uintptr_t)open400i_external_trampoline) / 4U);
    if (count == 0 || count > 64U) return 0; /* 0x500 to 0x5FF */
    volatile uint32_t *vector = (volatile uint32_t *)vector_store;
    int patched = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t word = open400i_external_trampoline[i];
        if (word == 0x3D800000U && patched == 0) { /* lis 12,0 */
            word |= (uint32_t)((save >> 16) & 0xFFFFU);
            patched = 1;
        } else if (word == 0x618C0000U && patched == 1) { /* ori 12,12,0 */
            word |= (uint32_t)(save & 0xFFFFU);
            patched = 2;
        }
        vector[i] = word;
    }
    if (patched != 2) return 0;
    for (uint32_t i = 0; i < count; i += 8U) {
        uintptr_t line = vector_store + (uintptr_t)i * 4U;
        __asm__ volatile("dcbst 0,%0\n\tsync\n\ticbi 0,%0" :: "r"(line) : "memory");
    }
    __asm__ volatile("sync\n\tisync" ::: "memory");
    return 1;
}

int open400i_interrupts_start(uint32_t set_xive_token, uint32_t int_on_token,
                              const uint32_t *irqs, const uint64_t *units, uint32_t count)
{
    if (!exception_vectors_installed || set_xive_token == 0 || int_on_token == 0) return 0;
    if (!install_external_vector(0x500) || !install_external_vector(0x400500)) return 0;
    (void)user_hcall2(0x68, 0, 0); /* H_CPPR 0: nothing gets through yet */
    uint32_t started = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (irqs[i] == 0) continue;
        /* H_VIO_SIGNAL first: a device that cannot signal stays off. */
        if (user_hcall2(0x104, units[i], 1) != 0) continue; /* H_VIO_SIGNAL: on */
        if (user_rtas(set_xive_token, 3, irqs[i], 0, 5) != 0 || /* server 0, priority 5 */
            user_rtas(int_on_token, 1, irqs[i], 0, 0) != 0) {
            (void)user_hcall2(0x104, units[i], 0);
            continue;
        }
        ++started;
    }
    interrupts_ready = started != 0;
    return (int)started;
}

uint64_t open400i_interrupts_taken(void)
{
    return external_save[18];
}

void open400i_idle_wait(uint64_t max_ticks)
{
    if (!exception_vectors_installed || max_ticks == 0) return;
    int64_t left;
    __asm__ volatile("mfspr %0,22" : "=r"(left));
    left = (int32_t)left;
    if (left <= 1) return;
    uint64_t sleep = max_ticks < (uint64_t)left ? max_ticks : (uint64_t)left;
    if (sleep > 0x7FFFFFFFULL) sleep = 0x7FFFFFFFULL;
    uintptr_t saved_frame;
    __asm__ volatile("mfspr %0,272" : "=r"(saved_frame));
    idle_frame.timeout_chunks = 1ULL << 40;
    uint64_t start, end;
    __asm__ volatile("mftb %0" : "=r"(start));
    __asm__ volatile("mtspr 272,%0\n\t"
                     "mtspr 22,%1\n\t"
                     "isync"
                     :: "r"((uintptr_t)&idle_frame), "r"(sleep) : "memory");
    if (interrupts_ready) (void)user_hcall2(0x68, 0xFF, 0); /* H_CPPR: let them in */
    register uint64_t r3 __asm__("r3") = 0xE0; /* H_CEDE */
    __asm__ volatile("sc 1"
                     : "+r"(r3)
                     :
                     : "memory", "r0", "r4", "r5", "r6", "r7", "r8", "r9", "r10",
                       "r11", "r12", "cr0", "ctr", "xer", "lr");
    /* Masked again; then the decrementer as it would have been. */
    __asm__ volatile("mfmsr 0\n\t"
                     "li 9,1\n\t"
                     "sldi 9,9,15\n\t"
                     "andc 0,0,9\n\t"
                     "mtmsrd 0,1\n\t"
                     "isync"
                     ::: "r0", "r9", "memory");
    if (interrupts_ready) (void)user_hcall2(0x68, 0, 0); /* H_CPPR: held again */
    __asm__ volatile("mftb %0" : "=r"(end));
    int64_t remaining = left - (int64_t)(end - start);
    if (remaining < 1) remaining = 1;
    __asm__ volatile("mtspr 22,%0\n\t"
                     "mtspr 272,%1\n\t"
                     "isync"
                     :: "r"((uint64_t)remaining), "r"(saved_frame) : "memory");
    ++open400i_idle_cedes;
}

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
        image_size > USER_MAX_IMAGE_BYTES)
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

        volatile uint8_t *destination =
            (volatile uint8_t *)(uintptr_t)user_to_kernel(program->vaddr);
        for (uint64_t j = 0; j < program->filesz; ++j)
            destination[j] = image[program->offset + j];
        for (uint64_t j = program->filesz; j < program->memsz; ++j)
            destination[j] = 0;
        if ((program->flags & ELF_PF_EXEC) != 0) {
            /* POWER requires explicit I-cache invalidation after loading code. */
            for (uintptr_t line = (uintptr_t)user_to_kernel(program->vaddr) & ~127ULL;
                 line < user_to_kernel(segment_end); line += 128U) {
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

/*
 * Program memory added by OPEN400I_SYS_MEMORY (2026-12-06): one region that
 * starts at the page after the ELF segments and grows up toward the stack,
 * leaving USER_HEAP_GAP unmapped below the stack as a guard.
 */
#define USER_HEAP_GAP 0x10000ULL
#define user_heap_start (user_ctx()->heap_start)
#define user_heap_end (user_ctx()->heap_end)
#define user_heap_region (user_ctx()->heap_region)
/* The SPRG values of the running program, to restore after H_ENTER. */
#define user_sprg0 (user_ctx()->sprg0)
#define user_sprg2 (user_ctx()->sprg2)
#define user_sprg3 (user_ctx()->sprg3)

static int64_t user_memory_grow(uint64_t bytes)
{
    if (user_heap_start == 0) return -12;
    bytes = (bytes + 4095U) & ~(uint64_t)4095U;
    if (bytes == 0) return (int64_t)user_heap_end;
    if (user_heap_end + USER_HEAP_GAP > user_stack_start ||
        bytes > user_stack_start - USER_HEAP_GAP - user_heap_end ||
        !in_guest_ram(user_heap_end, bytes))
        return -12;
    if (user_heap_region < 0 && user_region_count >= USER_MAX_REGIONS) return -12;
    for (uint64_t i = 0; i < bytes; i += 8U)
        *(volatile uint64_t *)(uintptr_t)user_to_kernel(user_heap_end + i) = 0;
    int mapped = mmu_map_user_range((uintptr_t)user_heap_end, bytes, 1, 1, 0);
    /* H_ENTER may clobber SPRGs (see user_program_run_once). */
    __asm__ volatile("mtspr 272,%0\n\t"
                     "mtspr 274,%1\n\t"
                     "mtspr 275,%2"
                     :: "r"(user_sprg0), "r"(user_sprg2), "r"(user_sprg3) : "memory");
    if (!mapped) return -12;
    uint64_t address = user_heap_end;
    user_heap_end += bytes;
    if (user_heap_region < 0) {
        user_heap_region = (int)user_region_count++;
        user_regions[user_heap_region].start = user_heap_start;
        user_regions[user_heap_region].flags = ELF_PF_READ | ELF_PF_WRITE;
    }
    user_regions[user_heap_region].end = user_heap_end;
    return (int64_t)address;
}

/* A stream-file name from user memory; 0 if unreadable or too long. */
static int copy_user_file_name(uint64_t address, uint64_t length,
                               char destination[STREAM_FILE_NAME_BYTES])
{
    if (length == 0 || length >= STREAM_FILE_NAME_BYTES ||
        !user_range_accessible(address, length, 0) ||
        !in_guest_ram(user_to_kernel(address), length)) return 0;
    const volatile char *source = (const volatile char *)user_to_kernel(address);
    for (uint64_t i = 0; i < length; ++i) destination[i] = source[i];
    destination[length] = '\0';
    return 1;
}

static int user_buffer_ok(uint64_t address, uint64_t length, int write_access)
{
    return length == 0 ||
           (user_range_accessible(address, length, write_access) &&
            in_guest_ram(user_to_kernel(address), length));
}

static int64_t stream_and_memory_syscall(long number, struct user_syscall_frame *frame)
{
    char name[STREAM_FILE_NAME_BYTES] = {0};
    uint64_t *a = frame->gpr;
    if (number == OPEN400I_SYS_MEMORY) return user_memory_grow(a[3]);
    if (number == OPEN400I_SYS_FILE_LIST) {
        if (a[4] > STREAM_FILE_MAX_COUNT * STREAM_FILE_LIST_ENTRY_BYTES ||
            !user_buffer_ok(a[3], a[4], 1)) return -14;
        return stream_file_list(current_job_user_id, (void *)user_to_kernel(a[3]),
                                (uint32_t)a[4]);
    }
    if (!copy_user_file_name(a[3], a[4], name)) return -14;
    uint32_t name_length = (uint32_t)a[4];
    if (number == OPEN400I_SYS_FILE_DELETE)
        return stream_file_delete(current_job_user_id, name, name_length);
    if (number == OPEN400I_SYS_FILE_WRITE) {
        if (a[6] > STREAM_FILE_MAX_BYTES) return -27;
        if (!user_buffer_ok(a[5], a[6], 0)) return -14;
        return stream_file_write(current_job_user_id, name, name_length,
                                 (const void *)user_to_kernel(a[5]), (uint32_t)a[6]);
    }
    /* FILE_READ */
    if (a[6] == 0) return stream_file_size(current_job_user_id, name, name_length);
    if (a[6] > STREAM_FILE_MAX_BYTES || a[7] > STREAM_FILE_MAX_BYTES) return -22;
    if (!user_buffer_ok(a[5], a[6], 1)) return -14;
    return stream_file_read(current_job_user_id, name, name_length, (uint32_t)a[7],
                            (void *)user_to_kernel(a[5]), (uint32_t)a[6]);
}

/*
 * Program calls (2026-12-07). CALL_PROGRAM runs another program inside the
 * running program's job and then resumes the caller. Programs are loaded at
 * their own physical addresses, so the caller's memory (its segments, its
 * heap and the used part of its stack) is copied to user_call_save and back,
 * with its system-call frame (its registers), its nonvolatile floating-point
 * registers and the rest of its run state. Each active program has its own
 * exception stack; USER_CALL_DEPTH programs at most are active at once.
 */
/* Context 0 (the console's, and the first job's) has 16 MiB for callers'
 * memory; the other contexts 4 MiB each (2026-12-14). */
#define USER_CALL_SAVE_BYTES (user_ctx()->call_save_bytes)
static uint8_t user_call_save_main[16U * 1024U * 1024U] __attribute__((aligned(4096)));
static uint8_t user_call_save_jobs[MMU_SPACES - 1U][4U * 1024U * 1024U]
    __attribute__((aligned(4096)));
#define user_call_save (user_ctx()->call_save)
#define user_exception_stacks (user_ctx()->exception_stacks)
#define user_call_depth (user_ctx()->call_depth)
#define user_call_save_used (user_ctx()->call_save_used)

static void call_fp_save_all(uint64_t *area);
static void call_fp_restore_all(const uint64_t *area);

static void user_context_setup(void)
{
    for (uint32_t k = 0; k < MMU_SPACES; ++k) {
        struct user_context *c = &user_contexts[k];
        c->job_user_id = OPEN400I_DEFAULT_USER_ID;
        c->result_length = -1;
        c->heap_region = -1;
        c->exit_status = -1;
        c->cleanup_ok = 1;
        c->call_save = k == 0 ? user_call_save_main : user_call_save_jobs[k - 1U];
        c->call_save_bytes = k == 0 ? sizeof(user_call_save_main)
                                    : sizeof(user_call_save_jobs[0]);
    }
    user_context_now = &user_contexts[0];
    user_context_index = 0;
}

uint32_t user_context_current(void)
{
    (void)user_ctx();
    return user_context_index;
}

/*
 * Makes context the current one (2026-12-14). A program that was stopped
 * in its context (by the time slice, or waiting in a system call) gets its
 * SPRGs back, so its interrupts and system calls find its frame and stack.
 */
void user_context_select(uint32_t context)
{
    struct user_context *old = user_ctx();
    if (context >= mmu_space_count()) context = 0;
    struct user_context *next = &user_contexts[context];
    if (next == old) return;
    old->exit_status = open400i_user_exit_status;
    old->exit_valid = open400i_user_exit_valid;
    old->cleanup_ok = open400i_user_cleanup_ok;
    old->resume_sp = open400i_user_kernel_resume_sp;
    old->fault_pc = open400i_user_fault_pc;
    old->fault_msr = open400i_user_fault_msr;
    old->fault_dar = open400i_user_fault_dar;
    old->fault_dsisr = open400i_user_fault_dsisr;
    old->fault_vector = open400i_user_fault_vector;
    call_fp_save_all(old->fp);
    user_context_now = next;
    user_context_index = context;
    open400i_user_exit_status = next->exit_status;
    open400i_user_exit_valid = next->exit_valid;
    open400i_user_cleanup_ok = next->cleanup_ok;
    open400i_user_kernel_resume_sp = next->resume_sp;
    open400i_user_fault_pc = next->fault_pc;
    open400i_user_fault_msr = next->fault_msr;
    open400i_user_fault_dar = next->fault_dar;
    open400i_user_fault_dsisr = next->fault_dsisr;
    open400i_user_fault_vector = next->fault_vector;
    call_fp_restore_all(next->fp);
    (void)mmu_select_space(context);
    if (next->running != 0) {
        __asm__ volatile("mtspr 272,%0\n\t"
                         "mtspr 274,%1\n\t"
                         "mtspr 275,%2"
                         :: "r"(next->sprg0), "r"(next->sprg2), "r"(next->sprg3)
                         : "memory");
    } else {
        (void)open400i_exception_context_install();
    }
}

struct user_call_state {
    struct user_syscall_frame frame;
    struct user_region regions[USER_MAX_REGIONS];
    uint64_t saved_start[USER_MAX_REGIONS]; /* the part of each region saved */
    uint32_t region_count;
    int heap_region;
    uint64_t heap_start, heap_end, stack_start;
    uintptr_t sprg0, sprg2, sprg3, resume_sp;
    uint64_t dec;
    uint64_t fp[19]; /* f14-f31 and the FPSCR */
    char parameters[OPEN400I_PARAMETER_MAX][OPEN400I_PARAMETER_MAX_BYTES];
    uint32_t parameter_lengths[OPEN400I_PARAMETER_MAX];
    uint32_t parameter_count;
    char result[OPEN400I_PARAMETER_MAX_BYTES];
    int result_length;
    uint8_t output[USER_JOB_OUTPUT_BYTES];
    uint32_t output_length;
    int output_truncated;
    int exit_status, exit_valid, syscall_reported;
};

static void call_copy(volatile uint8_t *to, const volatile uint8_t *from, uint64_t length)
{
    uint64_t i = 0;
    if ((((uintptr_t)to | (uintptr_t)from) & 7U) == 0)
        for (; i + 8U <= length; i += 8U)
            *(volatile uint64_t *)(to + i) = *(const volatile uint64_t *)(from + i);
    for (; i < length; ++i) to[i] = from[i];
}

/* The kernel itself never uses floating point; MSR[FP] is set only here. */
static void call_fp_save(uint64_t *area)
{
    uint64_t msr;
    __asm__ volatile("mfmsr %0" : "=r"(msr));
    __asm__ volatile("mtmsrd %0\n\tisync" :: "r"(msr | 0x2000ULL) : "memory");
    __asm__ volatile("stfd 14,0(%0)\n\tstfd 15,8(%0)\n\tstfd 16,16(%0)\n\t"
                     "stfd 17,24(%0)\n\tstfd 18,32(%0)\n\tstfd 19,40(%0)\n\t"
                     "stfd 20,48(%0)\n\tstfd 21,56(%0)\n\tstfd 22,64(%0)\n\t"
                     "stfd 23,72(%0)\n\tstfd 24,80(%0)\n\tstfd 25,88(%0)\n\t"
                     "stfd 26,96(%0)\n\tstfd 27,104(%0)\n\tstfd 28,112(%0)\n\t"
                     "stfd 29,120(%0)\n\tstfd 30,128(%0)\n\tstfd 31,136(%0)\n\t"
                     "mffs 0\n\tstfd 0,144(%0)"
                     :: "b"(area) : "memory");
    __asm__ volatile("mtmsrd %0\n\tisync" :: "r"(msr) : "memory");
}

static void call_fp_restore(const uint64_t *area)
{
    uint64_t msr;
    __asm__ volatile("mfmsr %0" : "=r"(msr));
    __asm__ volatile("mtmsrd %0\n\tisync" :: "r"(msr | 0x2000ULL) : "memory");
    __asm__ volatile("lfd 0,144(%0)\n\tmtfsf 0xFF,0\n\t"
                     "lfd 14,0(%0)\n\tlfd 15,8(%0)\n\tlfd 16,16(%0)\n\t"
                     "lfd 17,24(%0)\n\tlfd 18,32(%0)\n\tlfd 19,40(%0)\n\t"
                     "lfd 20,48(%0)\n\tlfd 21,56(%0)\n\tlfd 22,64(%0)\n\t"
                     "lfd 23,72(%0)\n\tlfd 24,80(%0)\n\tlfd 25,88(%0)\n\t"
                     "lfd 26,96(%0)\n\tlfd 27,104(%0)\n\tlfd 28,112(%0)\n\t"
                     "lfd 29,120(%0)\n\tlfd 30,128(%0)\n\tlfd 31,136(%0)"
                     :: "b"(area) : "memory");
    __asm__ volatile("mtmsrd %0\n\tisync" :: "r"(msr) : "memory");
}

/* All 32 floating-point registers and FPSCR (2026-12-14): a program stopped
 * by its time slice may be using any of them. */
static void call_fp_save_all(uint64_t *area)
{
    uint64_t msr;
    __asm__ volatile("mfmsr %0" : "=r"(msr));
    __asm__ volatile("mtmsrd %0\n\tisync" :: "r"(msr | 0x2000ULL) : "memory");
    __asm__ volatile("stfd 0,0(%0)\n\tstfd 1,8(%0)\n\tstfd 2,16(%0)\n\tstfd 3,24(%0)\n\t"
                     "stfd 4,32(%0)\n\tstfd 5,40(%0)\n\tstfd 6,48(%0)\n\tstfd 7,56(%0)\n\t"
                     "stfd 8,64(%0)\n\tstfd 9,72(%0)\n\tstfd 10,80(%0)\n\tstfd 11,88(%0)\n\t"
                     "stfd 12,96(%0)\n\tstfd 13,104(%0)\n\tstfd 14,112(%0)\n\tstfd 15,120(%0)\n\t"
                     "stfd 16,128(%0)\n\tstfd 17,136(%0)\n\tstfd 18,144(%0)\n\tstfd 19,152(%0)\n\t"
                     "stfd 20,160(%0)\n\tstfd 21,168(%0)\n\tstfd 22,176(%0)\n\tstfd 23,184(%0)\n\t"
                     "stfd 24,192(%0)\n\tstfd 25,200(%0)\n\tstfd 26,208(%0)\n\tstfd 27,216(%0)\n\t"
                     "stfd 28,224(%0)\n\tstfd 29,232(%0)\n\tstfd 30,240(%0)\n\tstfd 31,248(%0)\n\t"
                     "mffs 0\n\tstfd 0,256(%0)\n\tlfd 0,0(%0)"
                     :: "b"(area) : "memory");
    __asm__ volatile("mtmsrd %0\n\tisync" :: "r"(msr) : "memory");
}

static void call_fp_restore_all(const uint64_t *area)
{
    uint64_t msr;
    __asm__ volatile("mfmsr %0" : "=r"(msr));
    __asm__ volatile("mtmsrd %0\n\tisync" :: "r"(msr | 0x2000ULL) : "memory");
    __asm__ volatile("lfd 0,256(%0)\n\tmtfsf 0xFF,0\n\t"
                     "lfd 0,0(%0)\n\tlfd 1,8(%0)\n\tlfd 2,16(%0)\n\tlfd 3,24(%0)\n\t"
                     "lfd 4,32(%0)\n\tlfd 5,40(%0)\n\tlfd 6,48(%0)\n\tlfd 7,56(%0)\n\t"
                     "lfd 8,64(%0)\n\tlfd 9,72(%0)\n\tlfd 10,80(%0)\n\tlfd 11,88(%0)\n\t"
                     "lfd 12,96(%0)\n\tlfd 13,104(%0)\n\tlfd 14,112(%0)\n\tlfd 15,120(%0)\n\t"
                     "lfd 16,128(%0)\n\tlfd 17,136(%0)\n\tlfd 18,144(%0)\n\tlfd 19,152(%0)\n\t"
                     "lfd 20,160(%0)\n\tlfd 21,168(%0)\n\tlfd 22,176(%0)\n\tlfd 23,184(%0)\n\t"
                     "lfd 24,192(%0)\n\tlfd 25,200(%0)\n\tlfd 26,208(%0)\n\tlfd 27,216(%0)\n\t"
                     "lfd 28,224(%0)\n\tlfd 29,232(%0)\n\tlfd 30,240(%0)\n\tlfd 31,248(%0)"
                     :: "b"(area) : "memory");
    __asm__ volatile("mtmsrd %0\n\tisync" :: "r"(msr) : "memory");
}

static int user_program_run_once(const uint8_t *program_image, uint64_t program_size);

/*
 * CALL_PROGRAM(name, name_length, parameters, count): runs NAME.PGM (a
 * program stream file the job's user may read). parameters points to count
 * (at most OPEN400I_PARAMETER_MAX) entries of three doublewords: the
 * address of a buffer, the length of its value and the buffer's capacity
 * (at most OPEN400I_PARAMETER_MAX_BYTES). The called program receives the
 * values as its parameters; the values it leaves there with SET_PARAMETER
 * are copied back into the buffers, with their new lengths in the entries.
 */
static int64_t user_call_program(struct user_syscall_frame *frame)
{
    uint64_t name_address = frame->gpr[3], name_length = frame->gpr[4];
    uint64_t list_address = frame->gpr[5], count = frame->gpr[6];
    if (user_call_depth + 1U >= USER_CALL_DEPTH) return -11; /* EAGAIN: too deep */
    if (count > OPEN400I_PARAMETER_MAX) return -7;           /* E2BIG */
    if (name_length == 0 || name_length > 10U || !user_buffer_ok(name_address, name_length, 0))
        return -14;
    char file[STREAM_FILE_NAME_BYTES];
    const volatile char *name = (const volatile char *)user_to_kernel(name_address);
    uint32_t file_length = 0;
    for (uint64_t i = 0; i < name_length; ++i) {
        char c = name[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return -22;
        file[file_length++] = c;
    }
    file[file_length++] = '.';
    file[file_length++] = 'P';
    file[file_length++] = 'G';
    file[file_length++] = 'M';
    file[file_length] = '\0';
    if (count != 0 && !user_buffer_ok(list_address, count * 24U, 1)) return -14;
    volatile uint64_t *list = (volatile uint64_t *)user_to_kernel(list_address);
    for (uint64_t i = 0; i < count; ++i) {
        uint64_t length = list[3U * i + 1U], capacity = list[3U * i + 2U];
        if (capacity > OPEN400I_PARAMETER_MAX_BYTES || length > capacity) return -22;
        if (!user_buffer_ok(list[3U * i], capacity, 1)) return -14;
    }

    /* What the caller's memory needs in the save area. */
    struct user_call_state *state =
        (struct user_call_state *)(void *)(user_call_save + user_call_save_used);
    uint64_t need = (sizeof(*state) + 15U) & ~(uint64_t)15U;
    uint64_t stack_low = (frame->gpr[1] - 512U) & ~(uint64_t)15U;
    for (uint32_t i = 0; i < user_region_count; ++i) {
        uint64_t start = user_regions[i].start;
        if (start == user_stack_start && stack_low > start && stack_low < user_regions[i].end)
            start = stack_low;
        need += (user_regions[i].end - start + 15U) & ~(uint64_t)15U;
    }
    if (need > USER_CALL_SAVE_BYTES - user_call_save_used) return -12; /* ENOMEM */

    int size = stream_file_size(current_job_user_id, file, file_length);
    if (size < 0) return size;
    if (size == 0 || (uint64_t)size > OPEN400I_PROGRAM_MAX) return -8; /* ENOEXEC */
    /* The caller's own image in the staging area is no longer needed. */
    uint8_t *image = (uint8_t *)OPEN400I_PROGRAM_STAGING;
    if (stream_file_read(current_job_user_id, file, file_length, 0, image,
                         (uint32_t)OPEN400I_PROGRAM_MAX) != size) return -5;

    /* Save the caller. */
    call_copy((volatile uint8_t *)&state->frame, (const volatile uint8_t *)frame, sizeof(*frame));
    uint64_t at = (sizeof(*state) + 15U) & ~(uint64_t)15U;
    for (uint32_t i = 0; i < user_region_count; ++i) {
        uint64_t start = user_regions[i].start;
        if (start == user_stack_start && stack_low > start && stack_low < user_regions[i].end)
            start = stack_low;
        state->regions[i] = user_regions[i];
        state->saved_start[i] = start;
        call_copy((volatile uint8_t *)state + at,
                  (const volatile uint8_t *)(uintptr_t)user_to_kernel(start),
                  user_regions[i].end - start);
        at += (user_regions[i].end - start + 15U) & ~(uint64_t)15U;
    }
    state->region_count = user_region_count;
    state->heap_region = user_heap_region;
    state->heap_start = user_heap_start;
    state->heap_end = user_heap_end;
    state->stack_start = user_stack_start;
    state->sprg0 = user_sprg0;
    state->sprg2 = user_sprg2;
    state->sprg3 = user_sprg3;
    state->resume_sp = open400i_user_kernel_resume_sp;
    __asm__ volatile("mfspr %0,22" : "=r"(state->dec));
    call_fp_save(state->fp);
    for (uint32_t i = 0; i < OPEN400I_PARAMETER_MAX; ++i) {
        state->parameter_lengths[i] = user_parameter_lengths[i];
        for (uint32_t j = 0; j < OPEN400I_PARAMETER_MAX_BYTES; ++j)
            state->parameters[i][j] = user_parameters[i][j];
    }
    state->parameter_count = user_parameter_count;
    for (uint32_t j = 0; j < OPEN400I_PARAMETER_MAX_BYTES; ++j) state->result[j] = user_result[j];
    state->result_length = user_result_length;
    call_copy(state->output, user_job_output, USER_JOB_OUTPUT_BYTES);
    state->output_length = user_job_output_length;
    state->output_truncated = user_job_output_truncated;
    state->exit_status = open400i_user_exit_status;
    state->exit_valid = open400i_user_exit_valid;
    state->syscall_reported = problem_state_syscall_reported;

    /* The called program's parameters. */
    for (uint64_t i = 0; i < count; ++i) {
        const volatile char *value = (const volatile char *)user_to_kernel(list[3U * i]);
        uint32_t length = (uint32_t)list[3U * i + 1U];
        for (uint32_t j = 0; j < length; ++j) user_parameters[i][j] = value[j];
        user_parameter_lengths[i] = length;
    }
    user_parameter_count = (uint32_t)count;
    user_result_length = -1;

    /* The called program maps its own pages at the same addresses. */
    if (!mmu_unmap_user_mappings()) {
        open400i_user_cleanup_ok = 0;
        return -5; /* EIO */
    }
    user_call_save_used += need;
    ++user_call_depth;
    int run_status = user_program_run_once(image, (uint64_t)size);
    --user_call_depth;
    user_call_save_used -= need;
    int callee_valid = open400i_user_exit_valid;
    int callee_status = open400i_user_exit_status;
    int cleanup_ok = open400i_user_cleanup_ok;
    char back[OPEN400I_PARAMETER_MAX][OPEN400I_PARAMETER_MAX_BYTES];
    uint32_t back_lengths[OPEN400I_PARAMETER_MAX];
    for (uint64_t i = 0; i < count; ++i) {
        back_lengths[i] = user_parameter_lengths[i];
        for (uint32_t j = 0; j < back_lengths[i]; ++j) back[i][j] = user_parameters[i][j];
    }
    uint32_t callee_output = user_job_output_length;
    int callee_truncated = user_job_output_truncated;

    /* Restore the caller: memory, mappings, then the rest. */
    at = (sizeof(*state) + 15U) & ~(uint64_t)15U;
    user_region_count = state->region_count;
    for (uint32_t i = 0; i < user_region_count; ++i) {
        user_regions[i] = state->regions[i];
        uint64_t start = state->saved_start[i];
        call_copy((volatile uint8_t *)(uintptr_t)user_to_kernel(start),
                  (const volatile uint8_t *)state + at,
                  user_regions[i].end - start);
        at += (user_regions[i].end - start + 15U) & ~(uint64_t)15U;
        if ((user_regions[i].flags & ELF_PF_EXEC) != 0) {
            for (uintptr_t line = (uintptr_t)user_to_kernel(user_regions[i].start) & ~127ULL;
                 line < user_to_kernel(user_regions[i].end); line += 128U)
                __asm__ volatile("dcbst 0,%0\n\tsync\n\ticbi 0,%0" :: "r"(line) : "memory");
            __asm__ volatile("sync\n\tisync" ::: "memory");
        }
    }
    int mapped = mmu_enable_bootstrap();
    for (uint32_t i = 0; mapped && i < user_region_count; ++i)
        mapped = mmu_map_user_range(user_regions[i].start,
                                    user_regions[i].end - user_regions[i].start,
                                    (user_regions[i].flags & ELF_PF_READ) != 0,
                                    (user_regions[i].flags & ELF_PF_WRITE) != 0,
                                    (user_regions[i].flags & ELF_PF_EXEC) != 0);
    user_heap_region = state->heap_region;
    user_heap_start = state->heap_start;
    user_heap_end = state->heap_end;
    user_stack_start = state->stack_start;
    user_sprg0 = state->sprg0;
    user_sprg2 = state->sprg2;
    user_sprg3 = state->sprg3;
    open400i_user_kernel_resume_sp = state->resume_sp;
    /* H_ENTER may clobber SPRGs (see user_program_run_once). */
    __asm__ volatile("mtspr 272,%0\n\t"
                     "mtspr 274,%1\n\t"
                     "mtspr 275,%2"
                     :: "r"(user_sprg0), "r"(user_sprg2), "r"(user_sprg3) : "memory");
    call_copy((volatile uint8_t *)frame, (const volatile uint8_t *)&state->frame, sizeof(*frame));
    call_fp_restore(state->fp);
    for (uint32_t i = 0; i < OPEN400I_PARAMETER_MAX; ++i) {
        user_parameter_lengths[i] = state->parameter_lengths[i];
        for (uint32_t j = 0; j < OPEN400I_PARAMETER_MAX_BYTES; ++j)
            user_parameters[i][j] = state->parameters[i][j];
    }
    user_parameter_count = state->parameter_count;
    for (uint32_t j = 0; j < OPEN400I_PARAMETER_MAX_BYTES; ++j) user_result[j] = state->result[j];
    user_result_length = state->result_length;
    /* The job's output so far, then what the called program wrote. */
    uint8_t *callee_text = (uint8_t *)image; /* staging is free again */
    call_copy(callee_text, user_job_output, callee_output);
    call_copy(user_job_output, state->output, USER_JOB_OUTPUT_BYTES);
    user_job_output_length = state->output_length;
    user_job_output_truncated = state->output_truncated || callee_truncated;
    for (uint32_t i = 0; i < callee_output; ++i) {
        if (user_job_output_length >= USER_JOB_OUTPUT_BYTES) {
            user_job_output_truncated = 1;
            break;
        }
        user_job_output[user_job_output_length++] = callee_text[i];
    }
    open400i_user_exit_status = state->exit_status;
    open400i_user_exit_valid = state->exit_valid;
    problem_state_syscall_reported = state->syscall_reported;
    __asm__ volatile("mtspr 22,%0" :: "r"(state->dec) : "memory");
    if (!cleanup_ok || !mapped) {
        open400i_user_cleanup_ok = 0;
        return -5; /* EIO */
    }

    /* The values the called program left in its parameters. */
    for (uint64_t i = 0; i < count; ++i) {
        uint32_t length = back_lengths[i];
        if (length > list[3U * i + 2U]) length = (uint32_t)list[3U * i + 2U];
        volatile char *value = (volatile char *)user_to_kernel(list[3U * i]);
        for (uint32_t j = 0; j < length; ++j) value[j] = back[i][j];
        list[3U * i + 1U] = length;
    }
    if (callee_valid && callee_status == 0) return 0;
    if (callee_valid) return 0x10000 | ((uint32_t)callee_status & 0xFFFFU);
    return 0x20000 | ((uint32_t)run_status & 0xFFFFU);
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
        console_from_program = 1; /* CALL ... OUTPUT(*PRINT) spools only this */
        console_write_bytes((const char *)address, length);
        console_from_program = 0;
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
    if (number == OPEN400I_SYS_SQL) {
        static char text[4096];
        uint64_t length = frame->gpr[4];
        uint64_t out = frame->gpr[5];
        uint64_t capacity = frame->gpr[6];
        if (length == 0 || length >= sizeof(text)) {
            frame->gpr[3] = (uint64_t)-90;
            return 0;
        }
        if (capacity > 65536U) capacity = 65536U;
        if (!user_range_accessible(frame->gpr[3], length, 0) ||
            !in_guest_ram(user_to_kernel(frame->gpr[3]), length) || capacity < 64U ||
            !user_range_accessible(out, capacity, 1) ||
            !in_guest_ram(user_to_kernel(out), capacity)) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        const char *from = (const char *)user_to_kernel(frame->gpr[3]);
        for (uint64_t i = 0; i < length; ++i) text[i] = from[i];
        frame->gpr[3] = (uint64_t)(int64_t)sql_program_execute(
            current_job_user_id, user_sql_session, text, (uint32_t)length,
            (uint8_t *)user_to_kernel(out), (uint32_t)capacity);
        return 0;
    }
    if (number == OPEN400I_SYS_RECORD_POSITION) {
        char name[OPEN400I_OBJECT_NAME_BYTES] = {0};
        uint64_t packed = frame->gpr[4];
        uint64_t name_length = packed & 0xFFFFU;
        uint32_t op = (uint32_t)(packed >> 16) & 0xFFU;
        uint32_t parts = (uint32_t)(packed >> 24) & 0xFFU;
        uint64_t key = frame->gpr[5];
        uint64_t key_length = frame->gpr[6] & 0xFFFFFFFFU;
        uint32_t from = (uint32_t)(frame->gpr[6] >> 32);
        uint64_t out = frame->gpr[7];
        uint64_t capacity = frame->gpr[8];
        if (key_length > OPEN400I_RECORD_MAX_LENGTH || (packed >> 32) != 0) {
            frame->gpr[3] = (uint64_t)-22;
            return 0;
        }
        if (capacity > OPEN400I_RECORD_MAX_LENGTH) capacity = OPEN400I_RECORD_MAX_LENGTH;
        if (!copy_user_object_name(frame->gpr[3], name_length, name) ||
            (key_length != 0 && (!user_range_accessible(key, key_length, 0) ||
                                 !in_guest_ram(user_to_kernel(key), key_length))) ||
            (capacity != 0 && (!user_range_accessible(out, capacity, 1) ||
                               !in_guest_ram(user_to_kernel(out), capacity)))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        frame->gpr[3] = (uint64_t)(int64_t)record_file_position_as(
            current_job_user_id, name, (uint32_t)name_length, op, parts,
            (const char *)user_to_kernel(key), (uint32_t)key_length, from,
            (char *)user_to_kernel(out), (uint32_t)capacity);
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
    if (number == OPEN400I_SYS_SCREEN) {
        char name[OPEN400I_OBJECT_NAME_BYTES] = {0};
        uint64_t name_length = frame->gpr[4];
        uint64_t fields = frame->gpr[5], length = frame->gpr[6], capacity = frame->gpr[7];
        if (name_length == 0 || name_length >= sizeof(name) || capacity > 4096U ||
            length > capacity) {
            frame->gpr[3] = (uint64_t)-22;
            return 0;
        }
        if (!user_range_accessible(frame->gpr[3], name_length, 0) ||
            !in_guest_ram(user_to_kernel(frame->gpr[3]), name_length) ||
            (capacity != 0 && (!user_range_accessible(fields, capacity, 1) ||
                               !in_guest_ram(user_to_kernel(fields), capacity)))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        const char *from = (const char *)user_to_kernel(frame->gpr[3]);
        for (uint64_t i = 0; i < name_length; ++i) name[i] = from[i];
        static char values[4096];
        char *user_values = (char *)user_to_kernel(fields);
        for (uint64_t i = 0; i < length; ++i) values[i] = user_values[i];
        int result = program_screen(current_job_user_id, name, (uint32_t)name_length,
                                    values, (uint32_t)length, (uint32_t)capacity);
        if (result >= 0) {
            uint32_t out = (uint32_t)result >> 16;
            for (uint32_t i = 0; i < out; ++i) user_values[i] = values[i];
        }
        frame->gpr[3] = (uint64_t)(int64_t)result;
        return 0;
    }
    if (number == OPEN400I_SYS_INPUT) {
        uint64_t buffer = frame->gpr[3], capacity = frame->gpr[4];
        if (capacity > OPEN400I_INPUT_MAX_BYTES - 1U) capacity = OPEN400I_INPUT_MAX_BYTES - 1U;
        if (capacity != 0 && (!user_range_accessible(buffer, capacity, 1) ||
                              !in_guest_ram(user_to_kernel(buffer), capacity))) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        static char line[OPEN400I_INPUT_MAX_BYTES];
        uint32_t length = open400i_console_input(line, OPEN400I_INPUT_MAX_BYTES);
        if (length > capacity) length = (uint32_t)capacity;
        char *out = (char *)user_to_kernel(buffer);
        for (uint32_t i = 0; i < length; ++i) out[i] = line[i];
        frame->gpr[3] = length;
        return 0;
    }
    if (number == OPEN400I_SYS_CLOCK) {
        /* 0 wall clock (Unix seconds), 1 timebase, 2 timebase ticks per second. */
        uint64_t which = frame->gpr[3];
        if (which == 0U) {
            frame->gpr[3] = (uint64_t)open400i_clock_unix_seconds();
        } else if (which == 1U) {
            uint64_t ticks;
            __asm__ volatile("mftb %0" : "=r"(ticks));
            frame->gpr[3] = ticks;
        } else if (which == 2U) {
            frame->gpr[3] = open400i_timebase_hz;
        } else {
            frame->gpr[3] = (uint64_t)(int64_t)-22;
        }
        return 0;
    }
    if (number == OPEN400I_SYS_CALL_PROGRAM) {
        frame->gpr[3] = (uint64_t)user_call_program(frame);
        return 0;
    }
    if (number == OPEN400I_SYS_SET_PARAMETER) {
        uint64_t index = frame->gpr[3];
        uint64_t buffer = frame->gpr[4];
        uint64_t length = frame->gpr[5];
        if (index >= user_parameter_count) {
            frame->gpr[3] = (uint64_t)-61; /* ENODATA */
            return 0;
        }
        if (length > OPEN400I_PARAMETER_MAX_BYTES) {
            frame->gpr[3] = (uint64_t)-90; /* EMSGSIZE */
            return 0;
        }
        if (!user_buffer_ok(buffer, length, 0)) {
            frame->gpr[3] = (uint64_t)-14; /* EFAULT */
            return 0;
        }
        const char *source = (const char *)user_to_kernel(buffer);
        for (uint64_t i = 0; i < length; ++i) user_parameters[index][i] = source[i];
        user_parameter_lengths[index] = (uint32_t)length;
        frame->gpr[3] = 0;
        return 0;
    }
    if (number >= OPEN400I_SYS_FILE_READ && number <= OPEN400I_SYS_MEMORY) {
        frame->gpr[3] = (uint64_t)(int64_t)stream_and_memory_syscall(number, frame);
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

/*
 * Time slices (2026-12-14). While jobs run side by side (RUNJOB *ALL
 * MAXACT), a program's decrementer is set to the shorter of its slice
 * (open400i_job_slice_ticks) and what is left of its time limit. When it
 * fires, the decrementer handler (syscall.S) saves every register in the
 * frame and calls this on the program's exception stack: the slice is
 * charged to the time limit (1: the limit is over, the program ends as
 * before), and the other active jobs get a turn (open400i_job_preempt,
 * kernel.c) before the program goes on with a new slice. Their programs
 * run in their own address spaces and contexts, so nothing of this one
 * changes meanwhile.
 */
uint64_t open400i_job_slice_ticks;
volatile uint64_t open400i_job_slices;

static void kernel_exception_stop(const struct user_syscall_frame *frame);

int open400i_slice_dispatch(struct user_syscall_frame *frame)
{
    if ((frame->save[37] & MSR_PROBLEM_STATE) == 0U) {
        frame->srr0 = frame->save[36];
        frame->srr1 = frame->save[37];
        frame->gpr[0] = 9;
        kernel_exception_stop(frame);
    }
    uint64_t used = frame->dec_programmed;
    frame->limit_left = frame->limit_left > used ? frame->limit_left - used : 0;
    if (frame->limit_left == 0) return 1;
    ++open400i_job_slices;
    open400i_job_preempt();
    uint64_t next = frame->slice_ticks < frame->limit_left ? frame->slice_ticks
                                                           : frame->limit_left;
    if (next > 0x7FFFFFFFULL) next = 0x7FFFFFFFULL;
    if (next == 0) next = 1;
    frame->dec_programmed = next;
    __asm__ volatile("mtspr 22,%0" :: "r"(next) : "memory");
    return 0;
}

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
    user_sql_session = 0x80000000U | (++user_sql_runs & 0xFFFFU);
    int status = user_program_run_once(program_image, program_size);
    sql_session_end(user_sql_session);
    user_parameter_count = 0;
    return status;
}

static int user_program_run_once(const uint8_t *program_image, uint64_t program_size)
{
    /* Each active program (see CALL_PROGRAM) has an exception stack of its own. */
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
    /* Memory from OPEN400I_SYS_MEMORY starts at the page after the segments. */
    user_heap_start = 0;
    for (uint32_t i = 0; i < user_region_count; ++i)
        if (user_regions[i].end > user_heap_start) user_heap_start = user_regions[i].end;
    user_heap_start = (user_heap_start + 4095U) & ~(uint64_t)4095U;
    user_heap_end = user_heap_start;
    user_heap_region = -1;

    exception_stack_page = user_exception_stacks[user_call_depth];
    user_stack_start = mmu_user_stack_top() - USER_STACK_BYTES;
    if (exception_stack_page == 0 || !in_guest_ram(user_stack_start, USER_STACK_BYTES)) {
        status = 0x300;
        goto cleanup;
    }
    open400i_user_exit_status = -1;
    for (uint32_t i = 0; i < sizeof(syscall_frame) / sizeof(uint64_t); ++i)
        ((volatile uint64_t *)&syscall_frame)[i] = 0;

    uintptr_t frame_address = (uintptr_t)&syscall_frame;
    uintptr_t exception_stack_top = (uintptr_t)exception_stack_page + USER_EXCEPTION_STACK_BYTES;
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
    /* A fresh, zeroed stack for every program. */
    for (uint64_t i = 0; i < USER_STACK_BYTES; i += 8U)
        *(volatile uint64_t *)(uintptr_t)user_to_kernel(user_stack_start + i) = 0;
    if (!mmu_map_user_range((uintptr_t)user_stack_start, USER_STACK_BYTES, 1, 1, 0)) {
        status = 0x501;
        goto cleanup;
    }
    user_regions[user_region_count++] = (struct user_region) {
        .start = user_stack_start,
        .end = user_stack_start + USER_STACK_BYTES,
        .flags = ELF_PF_READ | ELF_PF_WRITE
    };
    console_write_bytes("PPC64 bootstrap MMU OK\n", 23);

    /* H_ENTER calls may clobber SPRGs, so install the exception context only
     * after the final mapping operation, immediately before user mode. */
    user_sprg0 = frame_address;
    user_sprg2 = exception_stack_top;
    user_sprg3 = kernel_toc;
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
    if (open400i_job_slice_ticks != 0) {
        /* Side by side: slices instead of chunks (open400i_slice_dispatch). */
        syscall_frame.timeout_chunks = 0;
        syscall_frame.slice_ticks = open400i_job_slice_ticks;
        syscall_frame.limit_left = limit_ticks;
        first = open400i_job_slice_ticks < limit_ticks ? open400i_job_slice_ticks : limit_ticks;
        if (first > period) first = period;
        syscall_frame.dec_programmed = first;
    }
    __asm__ volatile("mtspr 22,%0" :: "r"(first) : "memory");
    ++user_ctx()->running;
    int result = open400i_user_enter(entry, mmu_user_stack_top() - 64U, 0,
                                     frame_address);
    --user_ctx()->running;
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
    user_heap_start = user_heap_end = 0;
    user_heap_region = -1;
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
