/*
 * Temporary Book3S hash-MMU bootstrap for the first problem-state ELF.
 *
 * On POWER8, SDR1 is owned by the hypervisor. The pSeries guest adds HPTEs
 * through the documented H_ENTER call rather than writing SDR1 directly.
 * Kernel addresses use segment zero with problem-state access denied. User
 * ELF and stack pages live in segment one. This remains a fixed-layout
 * bootstrap rather than a general process VM subsystem.
 */
#include "open400i.h"

#define PAGE_SHIFT 12U
#define PAGE_SIZE (1ULL << PAGE_SHIFT)
#define SEGMENT_SHIFT 28U
#define SEGMENT_SIZE (1ULL << SEGMENT_SHIFT)
#define USER_SEGMENT 1ULL
#define USER_SEGMENT_START (USER_SEGMENT << SEGMENT_SHIFT)
/* 64 MiB of segment one: program segments, then a 1 MiB stack (2026-12-06). */
#define USER_STACK_TOP (USER_SEGMENT_START + 0x04000000ULL)
#define KERNEL_EXTRA_BYTES (2ULL * 1024ULL * 1024ULL)
#define HASH_VALID 0x1ULL
#define HASH_SECONDARY 0x2ULL
#define HASH_R_C 0x180ULL
#define HASH_R_M 0x10ULL             /* PAPR requires WIMG=0010 for RAM. */
#define HASH_R_N 0x4ULL              /* No execute. */
#define HASH_PP_KERNEL 0ULL          /* Supervisor read/write, problem none. */
#define HASH_PP_USER_RO 1ULL         /* Problem read; supervisor read/write. */
#define HASH_PP_USER_RW 2ULL
#define HASH_RPN_MASK 0x0FFFFFFFFFFFF000ULL
#define HASH_AVPN_MASK 0x3FFFFFFFFFFFFF80ULL
#define H_ENTER 0x8ULL
#define H_REMOVE 0x4ULL
#define H_AVPN (1ULL << 31)
#define H_SUCCESS 0LL
#define H_PTEG_FULL (-6LL)
#define SLB_ESID_VALID 0x08000000ULL
#define SLB_VSID_KS 0x800ULL
#define SLB_VSID_KP 0x400ULL
#define USER_MAPPING_LIMIT 16640U /* 65 MiB of 4 KiB pages */

struct user_hpte {
    uint64_t ptex;
    uint64_t avpn;
};

/*
 * Address spaces (2026-12-14): each of MMU_SPACES has its own VSID for the
 * user segment (2 + space) and its own 64 MiB of RAM at
 * USER_SEGMENT_START + space * 64 MiB, so programs of different jobs use
 * the same addresses without sharing memory. Space 0 maps each page to its
 * own address, as before. Switching spaces only changes the user segment's
 * SLB entry; each space keeps its translations in the hash table.
 */
#define SPACE_BYTES 0x04000000ULL
static struct user_hpte user_hptes[MMU_SPACES][USER_MAPPING_LIMIT];
static uint32_t user_hpte_counts[MMU_SPACES];
static uint32_t current_space;
#define user_hpte_count (user_hpte_counts[current_space])
static int bootstrap_enabled;

extern char __kernel_start[];
extern char __kernel_end[];
void console_write_bytes(const char *bytes, uint64_t length);

/* Add one segment-aware page translation through the pSeries hypervisor. */
static int map_page(uintptr_t address, uintptr_t physical, uint64_t vsid,
                    uint64_t pp, int no_execute, int track_user)
{
    if (track_user && user_hpte_count == USER_MAPPING_LIMIT) return 0;
    uint64_t page_number = (uint64_t)address >> PAGE_SHIFT;
    uint64_t vpn = (vsid << (SEGMENT_SHIFT - PAGE_SHIFT)) |
                   (page_number & ((1ULL << (SEGMENT_SHIFT - PAGE_SHIFT)) - 1U));
    uint64_t hash = (vpn >> (SEGMENT_SHIFT - PAGE_SHIFT)) ^
                    (vpn & ((1ULL << (SEGMENT_SHIFT - PAGE_SHIFT)) - 1U));
    hash &= open400i_hpt_group_mask;
    uint64_t avpn = (((vsid << SEGMENT_SHIFT) |
                      (address & (SEGMENT_SIZE - 1U))) >> 16) &
                    HASH_AVPN_MASK;
    uint64_t pte1 = ((uint64_t)physical & HASH_RPN_MASK) |
                    HASH_R_C | HASH_R_M | pp |
                    (no_execute ? HASH_R_N : 0U);

    /* H_ENTER takes a PTE index; the low three bits select a slot in its PTEG. */
    for (unsigned secondary = 0; secondary < 2; ++secondary) {
        uint64_t pte_group = secondary
            ? (~hash & open400i_hpt_group_mask) : hash;
        uint64_t pte_index = pte_group << 3;
        register uint64_t r3 __asm__("r3") = H_ENTER;
        register uint64_t r4 __asm__("r4") = 0;
        register uint64_t r5 __asm__("r5") = pte_index;
        register uint64_t r6 __asm__("r6") =
            avpn | (secondary ? HASH_SECONDARY : 0) | HASH_VALID;
        register uint64_t r7 __asm__("r7") = pte1;
        __asm__ volatile("sc 1"
                         : "+r"(r3), "+r"(r4)
                         : "r"(r5), "r"(r6), "r"(r7)
                         : "cr0", "memory");
        if ((int64_t)r3 == H_SUCCESS) {
            if (track_user) {
                user_hptes[current_space][user_hpte_count++] = (struct user_hpte) {
                    .ptex = r4,
                    .avpn = avpn
                };
            }
            return 1;
        }
        if ((int64_t)r3 != H_PTEG_FULL) {
            static const char digits[] = "0123456789ABCDEF";
            uint64_t status = r3;
            console_write_bytes("MMU: H_ENTER status=0x", 22);
            for (int shift = 60; shift >= 0; shift -= 4) {
                char digit = digits[(status >> shift) & 0xFU];
                console_write_bytes(&digit, 1);
            }
            console_write_bytes("\n", 1);
            return 0;
        }
    }
    console_write_bytes("MMU: H_ENTER PTEG full\n", 23);
    return 0;
}

static int map_kernel_range(uintptr_t start, uintptr_t end)
{
    start &= ~(uintptr_t)(PAGE_SIZE - 1U);
    end = (end + PAGE_SIZE - 1U) & ~(uintptr_t)(PAGE_SIZE - 1U);
    if (end < start || end > SEGMENT_SIZE) return 0;
    for (uintptr_t address = start; address < end; address += PAGE_SIZE) {
        if (!map_page(address, address, 1, HASH_PP_KERNEL, 0, 0)) return 0;
    }
    return 1;
}

int mmu_enable_bootstrap(void)
{
    if (bootstrap_enabled) return 1;
    uint64_t ram_base = open400i_memory_base;
    uint64_t ram_size = open400i_memory_size;
    uintptr_t kernel_start = (uintptr_t)__kernel_start + open400i_relocation_delta;
    uintptr_t kernel_end = (uintptr_t)__kernel_end + open400i_relocation_delta;
    if (ram_base != 0 || ram_size < SEGMENT_SIZE ||
        open400i_hpt_group_mask == 0 ||
        kernel_start >= kernel_end || kernel_end > SEGMENT_SIZE ||
        USER_STACK_TOP >= 2U * SEGMENT_SIZE)
        return 0;

    /* Segment zero uses key 0 for supervisor and key 1 for problem state. */
    uint64_t kernel_vsid = (1ULL << 12) | SLB_VSID_KP;
    uint64_t kernel_esid = SLB_ESID_VALID;
    /* Segment one uses key 1 for problem state; kernel can copy through key 0. */
    uint64_t user_vsid = ((2ULL + current_space) << 12) | SLB_VSID_KP;
    uint64_t user_esid = USER_SEGMENT_START | SLB_ESID_VALID | 1U;
    __asm__ volatile("slbia\n\tsync\n\t"
                     "slbmte %0,%1\n\t"
                     "slbmte %2,%3\n\t"
                     "sync\n\tisync"
                     :: "r"(kernel_vsid), "r"(kernel_esid),
                        "r"(user_vsid), "r"(user_esid)
                     : "memory");

    if (!map_kernel_range(0, 0x10000U) ||
        !map_kernel_range(0x00400000U, 0x00410000U) ||
        !map_kernel_range(OPEN400I_PROGRAM_STAGING,
                          OPEN400I_PROGRAM_STAGING + OPEN400I_PROGRAM_MAX) ||
        !map_kernel_range(kernel_start, kernel_end + KERNEL_EXTRA_BYTES))
        return 0;

    bootstrap_enabled = 1;
    /* SDR1 and the HPT remain hypervisor-managed; enable relocation on rfid. */
    return 1;
}

int mmu_map_user_range(uintptr_t start, uint64_t length, int readable,
                       int writable, int executable)
{
    if (start < USER_SEGMENT_START || length == 0 || length > SEGMENT_SIZE ||
        start > USER_SEGMENT_START + SEGMENT_SIZE - length)
        return 0;
    uintptr_t end = (start + length + PAGE_SIZE - 1U) &
                    ~(uintptr_t)(PAGE_SIZE - 1U);
    uintptr_t page = start & ~(uintptr_t)(PAGE_SIZE - 1U);
    uint64_t pp = writable ? HASH_PP_USER_RW : HASH_PP_USER_RO;
    if (!readable) return 0; /* The first process profile requires readable pages. */
    for (; page < end; page += PAGE_SIZE) {
        if (!map_page(page, mmu_user_to_physical(page), 2U + current_space, pp,
                      !executable, 1)) return 0;
    }
    return 1;
}

int mmu_map_user_page(uintptr_t user_address, uintptr_t physical_address,
                     int executable)
{
    if (user_address < USER_SEGMENT_START ||
        user_address >= USER_SEGMENT_START + SEGMENT_SIZE ||
        (user_address & (PAGE_SIZE - 1U)) != 0 ||
        (physical_address & (PAGE_SIZE - 1U)) != 0)
        return 0;
    return map_page(user_address, physical_address, 2U + current_space, HASH_PP_USER_RW,
                    !executable, 1);
}

/* Remove every translation installed for the completed user job. H_REMOVE
 * invalidates the corresponding translation in the hypervisor-managed HPT. */
int mmu_unmap_user_mappings(void)
{
    while (user_hpte_count != 0) {
        const struct user_hpte *entry = &user_hptes[current_space][user_hpte_count - 1U];
        register uint64_t r3 __asm__("r3") = H_REMOVE;
        register uint64_t r4 __asm__("r4") = H_AVPN;
        register uint64_t r5 __asm__("r5") = entry->ptex;
        register uint64_t r6 __asm__("r6") = entry->avpn;
        __asm__ volatile("sc 1"
                         : "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6)
                         :
                         : "cr0", "memory");
        if ((int64_t)r3 != H_SUCCESS) {
            console_write_bytes("MMU: H_REMOVE failed\n", 21);
            return 0;
        }
        --user_hpte_count;
    }
    return 1;
}

uintptr_t mmu_user_stack_top(void)
{
    return (uintptr_t)USER_STACK_TOP;
}

/* Spaces whose RAM exists (at least 1). */
uint32_t mmu_space_count(void)
{
    uint64_t end = open400i_memory_base + open400i_memory_size;
    uint32_t count = 0;
    while (count < MMU_SPACES &&
           USER_SEGMENT_START + (count + 1U) * SPACE_BYTES <= end) ++count;
    return count == 0 ? 1U : count;
}

uint32_t mmu_current_space(void)
{
    return current_space;
}

/* Where the running space keeps a user address (the kernel runs untranslated). */
uintptr_t mmu_user_to_physical(uintptr_t user_address)
{
    return user_address + (uintptr_t)(current_space * SPACE_BYTES);
}

/* Makes space the one programs and system calls use. */
int mmu_select_space(uint32_t space)
{
    if (space >= mmu_space_count()) return 0;
    if (space == current_space) return 1;
    current_space = space;
    if (bootstrap_enabled) {
        uint64_t user_vsid = ((2ULL + space) << 12) | SLB_VSID_KP;
        uint64_t user_esid = USER_SEGMENT_START | SLB_ESID_VALID | 1U;
        __asm__ volatile("slbie %0\n\t"
                         "slbmte %1,%2\n\t"
                         "isync"
                         :: "r"(USER_SEGMENT_START), "r"(user_vsid), "r"(user_esid)
                         : "memory");
    }
    return 1;
}
