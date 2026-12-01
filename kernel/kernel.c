/*
 * ============================================================================
 * Open400i Operating System
 * ============================================================================
 *
 * File:        kernel.c
 * Description: Main kernel initialization.
 *
 * ============================================================================
 */

#include "open400i.h"

/* Write one big-endian packed word to the pSeries virtual terminal. */
static void console_write_word(uint64_t packed_word, uint64_t length)
{
    register uint64_t r3 __asm__("r3") = 0x58; /* H_PUT_TERM_CHAR */
    register uint64_t r4 __asm__("r4") = OPEN400I_VTY_REG;
    register uint64_t r5 __asm__("r5") = length;
    register uint64_t r6 __asm__("r6") = packed_word;
    register uint64_t r7 __asm__("r7") = 0;

    __asm__ volatile("sc 1"
                     : "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7)
                     :
                     : "memory", "r0", "r8", "r9", "r10", "r11", "r12",
                       "cr0", "ctr", "xer", "lr");
}

/*
 * QEMU's pSeries virtual terminal is exposed through the sPAPR hypervisor
 * call interface. 0x58 is H_PUT_TERM_CHAR; it writes a short byte string to
 * the VTY whose unit address is OPEN400I_VTY_REG.
 *
 * The unit address is an hcall identifier, not a memory-mapped UART register.
 */
/*
 * Kernel boot marker.
 *
 * This variable is stored in the BSS section.
 *
 * The boot assembly code must initialize BSS to zero before
 * entering kernel_main().
 *
 * We use this variable to verify that the kernel reached
 * its C initialization stage.
 *
 * The volatile keyword prevents the compiler from optimizing
 * away accesses to this variable.
 */

volatile uint64_t open400i_boot_marker;

/* Recorded for early-boot inspection and used by the device-tree parser. */
volatile uint64_t open400i_fdt_address;
volatile uint64_t open400i_initial_gprs[10];
volatile uint64_t open400i_memory_base;
volatile uint64_t open400i_memory_size;

struct fdt_node_state {
    uint32_t reg_address_cells;
    uint32_t reg_size_cells;
    uint32_t child_address_cells;
    uint32_t child_size_cells;
    uint8_t is_memory;
};

/* A temporary identity-mapped bump allocator for the first kernel milestone. */
extern char __kernel_end[];
static uintptr_t next_free_page;

#define PAGE_SIZE 4096ULL
#define GUEST_RAM_END ((uintptr_t)OPEN400I_RAM_MIB * 1024ULL * 1024ULL)
#define FDT_MAGIC 0xD00DFEEDU
#define FDT_HEADER_BYTES 40U
#define FDT_SCAN_BYTES (32U * 1024U * 1024U)
#define FDT_MAX_DEPTH 64U

static uint32_t fdt_word(const volatile uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) |
           ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) |
           (uint32_t)bytes[3];
}

/* Search the top 32 MiB, reserved by pSeries firmware for boot-time data. */
static uintptr_t find_fdt(void)
{
    uintptr_t start = GUEST_RAM_END - FDT_SCAN_BYTES;
    uintptr_t address = (GUEST_RAM_END - FDT_HEADER_BYTES) & ~(uintptr_t)3;

    while (address >= start) {
        const volatile uint8_t *header = (const volatile uint8_t *)address;
        /* Most candidates are ordinary RAM. Read the rest of the header only
         * after the four-byte magic matches; this keeps the early boot scan
         * cheap under QEMU TCG. */
        if (fdt_word(header) == FDT_MAGIC) {
            uint32_t total_size = fdt_word(header + 4);
            uint32_t structure_offset = fdt_word(header + 8);
            uint32_t strings_offset = fdt_word(header + 12);
            uint32_t version = fdt_word(header + 20);
            uint32_t strings_size = fdt_word(header + 32);
            uint32_t structure_size = fdt_word(header + 36);

            if (total_size >= FDT_HEADER_BYTES && total_size <= FDT_SCAN_BYTES &&
                address + total_size <= GUEST_RAM_END &&
                structure_offset <= total_size &&
                structure_size >= 8 &&
                structure_size <= total_size - structure_offset &&
                strings_offset <= total_size &&
                strings_size <= total_size - strings_offset &&
                version >= 16 && version <= 17 &&
                fdt_word(header + structure_offset) == 1 &&
                fdt_word(header + structure_offset + structure_size - 4) == 9) {
                return address;
            }
        }

        address -= 4;
    }

    return 0;
}

static int bytes_equal(const volatile uint8_t *left, const char *right,
                       uint32_t length)
{
    for (uint32_t i = 0; i < length; ++i) {
        if (left[i] != (uint8_t)right[i]) {
            return 0;
        }
    }
    return 1;
}

static uint64_t fdt_cells_to_u64(const volatile uint8_t *value,
                                uint32_t cell_count)
{
    uint64_t result = 0;
    for (uint32_t i = 0; i < cell_count; ++i) {
        result = (result << 32) | fdt_word(value + i * 4);
    }
    return result;
}

/* Find the first memory range described by the FDT's /memory node. */
static int parse_fdt_memory(uintptr_t fdt_address)
{
    const volatile uint8_t *fdt = (const volatile uint8_t *)fdt_address;
    uint32_t total_size = fdt_word(fdt + 4);
    uint32_t structure_offset = fdt_word(fdt + 8);
    uint32_t strings_offset = fdt_word(fdt + 12);
    uint32_t strings_size = fdt_word(fdt + 32);
    uint32_t structure_size = fdt_word(fdt + 36);
    const volatile uint8_t *structure;
    const volatile uint8_t *strings;
    /* QEMU's full pSeries tree can nest more deeply than a tiny board DTB. */
    struct fdt_node_state nodes[FDT_MAX_DEPTH];
    uint32_t depth = 0;
    uint32_t cursor = 0;

    for (uint32_t i = 0; i < FDT_MAX_DEPTH; ++i) {
        nodes[i].reg_address_cells = 2;
        nodes[i].reg_size_cells = 2;
        nodes[i].child_address_cells = 2;
        nodes[i].child_size_cells = 2;
        nodes[i].is_memory = 0;
    }

    if (fdt_word(fdt) != FDT_MAGIC || total_size < FDT_HEADER_BYTES ||
        structure_offset > total_size || structure_size > total_size - structure_offset ||
        strings_offset > total_size || strings_size > total_size - strings_offset) {
        return 0;
    }

    structure = fdt + structure_offset;
    strings = fdt + strings_offset;

    while (cursor + 4 <= structure_size) {
        uint32_t token = fdt_word(structure + cursor);
        cursor += 4;

        if (token == 1) { /* FDT_BEGIN_NODE */
            uint32_t name_start = cursor;
            uint32_t name_length = 0;
            while (cursor < structure_size && structure[cursor] != 0) {
                ++cursor;
                ++name_length;
            }
            if (cursor >= structure_size || depth >= FDT_MAX_DEPTH) {
                return 0;
            }
            ++cursor;
            cursor = (cursor + 3) & ~3U;

            struct fdt_node_state node = { 2, 2, 2, 2, 0 };
            if (depth != 0) {
                node.reg_address_cells = nodes[depth - 1].child_address_cells;
                node.reg_size_cells = nodes[depth - 1].child_size_cells;
                node.child_address_cells = node.reg_address_cells;
                node.child_size_cells = node.reg_size_cells;
            }
            node.is_memory = name_length >= 6 &&
                             bytes_equal(structure + name_start, "memory", 6);
            nodes[depth++] = node;
        } else if (token == 2) { /* FDT_END_NODE */
            if (depth == 0) {
                return 0;
            }
            --depth;
        } else if (token == 3) { /* FDT_PROP */
            if (depth == 0 || cursor + 8 > structure_size) {
                return 0;
            }
            uint32_t property_length = fdt_word(structure + cursor);
            uint32_t name_offset = fdt_word(structure + cursor + 4);
            cursor += 8;
            if (property_length > structure_size - cursor || name_offset >= strings_size) {
                return 0;
            }
            const volatile uint8_t *property_name = strings + name_offset;
            uint32_t property_name_length = 0;
            while (name_offset + property_name_length < strings_size &&
                   property_name[property_name_length] != 0) {
                ++property_name_length;
            }
            if (name_offset + property_name_length >= strings_size) {
                return 0;
            }

            struct fdt_node_state *node = &nodes[depth - 1];
            const volatile uint8_t *value = structure + cursor;
            if (property_name_length == 14 &&
                bytes_equal(property_name, "#address-cells", 14) &&
                property_length == 4) {
                node->child_address_cells = fdt_word(value);
            } else if (property_name_length == 11 &&
                       bytes_equal(property_name, "#size-cells", 11) &&
                       property_length == 4) {
                node->child_size_cells = fdt_word(value);
            } else if (property_name_length == 11 &&
                       bytes_equal(property_name, "device_type", 11) &&
                       property_length >= 6 && bytes_equal(value, "memory", 6)) {
                node->is_memory = 1;
            } else if (property_name_length == 3 &&
                       bytes_equal(property_name, "reg", 3) && node->is_memory &&
                       node->reg_address_cells >= 1 && node->reg_address_cells <= 2 &&
                       node->reg_size_cells >= 1 && node->reg_size_cells <= 2 &&
                       property_length >= 4 * (node->reg_address_cells +
                                               node->reg_size_cells)) {
                uint64_t memory_base = fdt_cells_to_u64(
                    value, node->reg_address_cells);
                uint64_t memory_size = fdt_cells_to_u64(
                    value + node->reg_address_cells * 4, node->reg_size_cells);

                /* Reject malformed or truncated ranges before they can cap
                 * the allocator below the loaded kernel. */
                if (memory_size == 0 || memory_base >= GUEST_RAM_END ||
                    memory_size > GUEST_RAM_END - memory_base ||
                    memory_base + memory_size <= (uintptr_t)__kernel_end) {
                    return 0;
                }

                open400i_memory_base = memory_base;
                open400i_memory_size = memory_size;
                return 1;
            }

            cursor += property_length;
            cursor = (cursor + 3) & ~3U;
        } else if (token == 4) { /* FDT_NOP */
            continue;
        } else if (token == 9) { /* FDT_END */
            break;
        } else {
            return 0;
        }
    }
    return 0;
}

static void *page_alloc(void)
{
    if (next_free_page == 0) {
        uintptr_t kernel_end = (uintptr_t)__kernel_end;
        next_free_page = (kernel_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    }

    uintptr_t ram_end = open400i_memory_size != 0
        ? (uintptr_t)(open400i_memory_base + open400i_memory_size)
        : GUEST_RAM_END;
    if (ram_end < PAGE_SIZE || next_free_page > ram_end - PAGE_SIZE) {
        return 0;
    }

    void *page = (void *)next_free_page;
    next_free_page += PAGE_SIZE;
    return page;
}


/*
 * ============================================================================
 * kernel_main()
 * ============================================================================
 *
 * This is the main entry point of the Open400i kernel.
 *
 * It is called by boot/entry.S.
 *
 * At this early development stage, we do not yet have:
 *
 * - Serial console
 * - Memory manager
 * - Interrupt controller
 * - Device manager
 * - Scheduler
 *
 * Those components will be introduced incrementally.
 *
 * ============================================================================
 */

void kernel_main(uint64_t arg0, uint64_t arg1)
{
    (void)arg1;


    /*
     * Store a recognizable 64-bit value.
     *
     * Hexadecimal representation:
     *
     * 0x4F 50 45 4E 34 30 30 49
     *
     * These bytes correspond to the ASCII characters:
     *
     * OPEN400I
     */
    open400i_boot_marker = 0x4F50454E34303049ULL;

    /* Make early boot observable before adding drivers and a shell. */
    /* These constants are packed in display order for the PAPR hcall ABI. */
    console_write_word(0x4F70656E34303069ULL, 8); /* "Open400i" */
    console_write_word(0x20302E312E302062ULL, 8); /* " 0.1.0 b" */
    console_write_word(0x6F6F746564206F6EULL, 8); /* "ooted on" */
    console_write_word(0x2051454D55207073ULL, 8); /* " QEMU ps" */
    console_write_word(0x65726965730D0A00ULL, 7); /* "eries\r\n" */

    /* On a conventional pSeries Linux handoff arg0 is the FDT pointer. */
    open400i_fdt_address = arg0;
    if (arg0 < 0x00100000ULL || arg0 >= GUEST_RAM_END ||
        fdt_word((const volatile uint8_t *)arg0) != FDT_MAGIC) {
        open400i_fdt_address = find_fdt();
    }

    if (open400i_fdt_address != 0) {
        console_write_word(0x46445420666F756EULL, 8); /* "FDT foun" */
        console_write_word(0x640D0A0000000000ULL, 3); /* "d\r\n" */
        if (parse_fdt_memory(open400i_fdt_address)) {
            console_write_word(0x52414D206D617020ULL, 8); /* "RAM map " */
            console_write_word(0x666F756E640D0A00ULL, 7); /* "found\r\n" */
        } else {
            /* Keep the configured QEMU RAM limit as a safe early fallback. */
            console_write_word(0x52414D206D617020ULL, 8); /* "RAM map " */
            console_write_word(0x696E76616C69640DULL, 8); /* "invalid\r" */
            console_write_word(0x0A00000000000000ULL, 1); /* "\n" */
        }
    } else {
        console_write_word(0x4E6F204644540D0AULL, 8); /* "No FDT\r\n" */
    }

    /*
     * Early memory-manager proof: reserve two pages above the kernel image,
     * write/read sentinels, and verify they are distinct. This is a bump
     * allocator only; it is not yet a free-list or a complete RAM map.
     */
    volatile uint64_t *page_a = (volatile uint64_t *)page_alloc();
    volatile uint64_t *page_b = (volatile uint64_t *)page_alloc();
    if (page_a != 0 && page_b != 0 && page_a != page_b) {
        page_a[0] = 0x4F50454E34303031ULL;
        page_b[0] = 0x4F50454E34303032ULL;
        if (page_a[0] == 0x4F50454E34303031ULL &&
            page_b[0] == 0x4F50454E34303032ULL) {
            console_write_word(0x5061676520616C6CULL, 8); /* "Page all" */
            console_write_word(0x6F6361746F72204FULL, 8); /* "ocator O" */
            console_write_word(0x4B0D0A0000000000ULL, 3); /* "K\r\n" */
        }
    }


    /*
     * Kernel halt loop.
     *
     * We intentionally stop execution here.
     *
     * A real operating system must not return from its kernel
     * entry point to the bootloader.
     *
     * Later, this loop will be replaced with the kernel's
     * main initialization sequence and scheduler.
     */

    for (;;)
    {
        /*
         * Prevent the compiler from removing the loop body.
         *
         * This instruction does not perform useful work.
         * It simply acts as a harmless PowerPC instruction.
         */
        __asm__ volatile ("or 27,27,27" ::: "memory");
    }
}
