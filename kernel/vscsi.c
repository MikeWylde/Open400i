/*
 * Minimal pSeries virtual-SCSI path used by the M1 storage smoke test.
 *
 * This is intentionally a small polled driver: it registers one CRQ, logs in
 * to the SRP target, and moves blocks with READ(10)/WRITE(10) over SRP. Since
 * 2026-12-06 a transfer of more than one DMA page sends up to
 * VSCSI_QUEUE_DEPTH commands before it waits, so the device works on them at
 * the same time; responses are matched to commands by tag.
 * Interrupt-driven I/O and SCSI discovery belong later.
 * The queue, IU, and data pages are mapped through the device's documented
 * PAPR DMA window with H_PUT_TCE. Interrupt-driven I/O and general SCSI
 * discovery belong to later kernel milestones.
 */
#include "open400i.h"
#include <stddef.h>

#define H_PUT_TCE       0x20U
#define H_REG_CRQ       0xFCU
#define H_SEND_CRQ      0x108U
#define H_SUCCESS       0L
#define H_CLOSED        2L

#define PAGE_BYTES      4096U
#define CRQ_ENTRIES     (PAGE_BYTES / 16U)
#define CRQ_INIT_RSP    0xC0U
#define CRQ_CMD_RSP     0x80U
#define CRQ_INIT        0x01U
#define CRQ_INIT_DONE   0x02U
#define SRP_FORMAT      0x01U
#define SRP_LOGIN_REQ   0x00U
#define SRP_LOGIN_RSP   0xC0U
#define SRP_CMD         0x02U
#define SRP_RSP         0xC1U
#define SRP_TAG_BASE    0x4F50454E00000000ULL
#define SRP_DATA_DIRECT  0x01U
#define SRP_BUF_DIRECT  0x02U
#define SRP_BUF_INDIRECT 0x04U
#define TCE_DEVICE_READ  0x1ULL
#define TCE_DEVICE_WRITE 0x2ULL
#define PROGRAM_CATALOG_LBA 8U
#define PROGRAM_DATA_FIRST_LBA 16U
#define PROGRAM_DISK_SECTORS 24576U
#define OBJECT_STORAGE_FIRST_LBA 16380U
#define PROGRAM_MAX_BYTES (2U * 1024U * 1024U)
#define PROGRAM_CATALOG_MAGIC "O4CAT001"
/* Commands in flight at once: one 256-byte IU slot in the IU page and one
 * data page each. The target grants more (its login request limit). */
#define VSCSI_QUEUE_DEPTH 4U
#define IU_SLOT_BYTES 256U

struct __attribute__((packed)) vio_crq {
    uint8_t valid;
    uint8_t format;
    uint8_t reserved;
    uint8_t status;
    uint16_t timeout;
    uint16_t iu_length;
    uint64_t iu_data_ptr;
};

struct __attribute__((packed)) srp_direct_descriptor {
    uint64_t address;
    uint32_t key;
    uint32_t length;
};

/* SRP CMD wire layout (the CDB starts at byte 32; add_data at byte 48). */
struct __attribute__((packed)) srp_command_iu {
    uint8_t opcode;
    uint8_t sol_not;
    uint8_t reserved1[3];
    uint8_t buf_fmt;
    uint8_t data_out_desc_cnt;
    uint8_t data_in_desc_cnt;
    uint64_t tag;
    uint8_t reserved2[4];
    uint64_t lun;
    uint8_t reserved3;
    uint8_t task_attr;
    uint8_t reserved4;
    uint8_t add_cdb_len;
    uint8_t cdb[16];
};

_Static_assert(sizeof(struct vio_crq) == 16, "PAPR CRQ entries are 16 bytes");
_Static_assert(sizeof(struct srp_direct_descriptor) == 16,
               "SRP direct descriptors are 16 bytes");
_Static_assert(offsetof(struct srp_command_iu, cdb) == 32,
               "SRP CDB offset must be 32 bytes");
_Static_assert(sizeof(struct srp_command_iu) == 48,
               "SRP command add_data offset must be 48 bytes");

struct vscsi_device_info {
    uint64_t unit_address;
    uint64_t dma_base;
    uint64_t dma_size;
    uint32_t liobn;
};

/* Kept active from catalog enumeration until the selected ELF is read. */
static struct vscsi_device_info boot_device;
static struct vio_crq *boot_queue;
static volatile uint8_t *boot_iu;
static volatile uint8_t *boot_data;
static uint32_t boot_crq_index;
static uint64_t boot_iu_iova;
static uint64_t boot_data_iova;
static int boot_session_active;
/* Data pages for queued commands; slot 0 is boot_data. Filled at login. */
static uintptr_t queue_data[VSCSI_QUEUE_DEPTH];
static uint64_t queue_data_iova[VSCSI_QUEUE_DEPTH];
static uint32_t queue_depth = 1U;
static uint32_t queue_tag_counter;
static struct open400i_program_entry boot_programs[OPEN400I_MAX_PROGRAMS];
static uint32_t boot_program_count;

static uint32_t read_be32(const volatile uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t read_be64_volatile(const volatile uint8_t *p)
{
    return ((uint64_t)read_be32(p) << 32) | read_be32(p + 4);
}

static int program_names_equal(const char *left, const char *right)
{
    for (uint32_t i = 0; i < OPEN400I_PROGRAM_NAME_BYTES; ++i) {
        if (left[i] != right[i]) return 0;
        if (left[i] == '\0') return 1;
    }
    return 1;
}

static uint64_t read_cells(const volatile uint8_t *p, uint32_t count)
{
    uint64_t value = 0;
    for (uint32_t i = 0; i < count; ++i)
        value = (value << 32) | read_be32(p + i * 4U);
    return value;
}

static int fdt_string_is(const volatile uint8_t *p, uint32_t size,
                         uint32_t offset, const char *name)
{
    uint32_t i = 0;
    if (offset >= size) return 0;
    while (name[i] != '\0') {
        if (offset + i >= size || p[offset + i] != (uint8_t)name[i])
            return 0;
        ++i;
    }
    return offset + i < size && p[offset + i] == 0;
}

/* Read the SCSI unit address and DMA window from the QEMU-generated FDT. */
static int find_vscsi(uintptr_t fdt_address, struct vscsi_device_info *info)
{
    const volatile uint8_t *fdt = (const volatile uint8_t *)fdt_address;
    uint32_t total = read_be32(fdt + 4);
    uint32_t structure_offset = read_be32(fdt + 8);
    uint32_t strings_offset = read_be32(fdt + 12);
    uint32_t strings_size = read_be32(fdt + 32);
    uint32_t structure_size = read_be32(fdt + 36);
    const volatile uint8_t *structure = fdt + structure_offset;
    const volatile uint8_t *strings = fdt + strings_offset;

    if (read_be32(fdt) != 0xD00DFEEDU || structure_offset > total ||
        structure_size > total - structure_offset || strings_offset > total ||
        strings_size > total - strings_offset) return 0;

    for (uint32_t name = 4; name + 8 < structure_size; ++name) {
        static const char prefix[] = "v-scsi@";
        uint32_t n = 0;
        while (n < sizeof(prefix) - 1 && structure[name + n] == prefix[n]) ++n;
        if (n != sizeof(prefix) - 1) continue;

        uint32_t end = name;
        while (end < structure_size && structure[end] != 0) ++end;
        if (end >= structure_size) continue;

        uint32_t cursor = (end + 4U) & ~3U;
        while (cursor + 4U <= structure_size) {
            uint32_t token = read_be32(structure + cursor);
            cursor += 4U;
            if (token == 2U) break;
            if (token == 4U) continue;
            if (token != 3U || cursor + 8U > structure_size) return 0;

            uint32_t length = read_be32(structure + cursor);
            uint32_t name_offset = read_be32(structure + cursor + 4U);
            cursor += 8U;
            if (length > structure_size - cursor || name_offset >= strings_size)
                return 0;
            const volatile uint8_t *value = structure + cursor;

            if (fdt_string_is(strings, strings_size, name_offset, "reg") &&
                length >= 4U) {
                info->unit_address = read_be32(value);
            } else if (fdt_string_is(strings, strings_size, name_offset,
                                     "ibm,my-dma-window") && length >= 20U) {
                info->liobn = read_be32(value);
                info->dma_base = read_cells(value + 4, 2);
                info->dma_size = read_cells(value + 12, 2);
            }
            cursor = (cursor + length + 3U) & ~3U;
        }
        return info->unit_address != 0 && info->dma_size != 0;
    }
    return 0;
}

/* PAPR hypercalls return their status in r3; inputs begin in r4. */
static long hcall3(uint64_t opcode, uint64_t a0, uint64_t a1, uint64_t a2)
{
    register uint64_t r3 __asm__("r3") = opcode;
    register uint64_t r4 __asm__("r4") = a0;
    register uint64_t r5 __asm__("r5") = a1;
    register uint64_t r6 __asm__("r6") = a2;
    __asm__ volatile("sc 1"
                     : "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6)
                     :
                     : "memory", "r0", "r7", "r8", "r9", "r10", "r11",
                       "r12", "cr0", "ctr", "xer", "lr");
    return (long)r3;
}

static int map_dma_page(const struct vscsi_device_info *device, uintptr_t page)
{
    if (page < device->dma_base ||
        page - device->dma_base > device->dma_size - PAGE_BYTES) return 0;

    uint64_t iova = page - device->dma_base;
    /* QEMU models the TCE permissions as device read/write bits. */
    long rc = hcall3(H_PUT_TCE, device->liobn, iova,
                     ((uint64_t)page & ~0xFFFULL) |
                     TCE_DEVICE_READ | TCE_DEVICE_WRITE);
    return rc == H_SUCCESS;
}

static long send_crq(uint64_t unit, uint64_t word0, uint64_t word1)
{
    return hcall3(H_SEND_CRQ, unit, word0, word1);
}

/* Make guest-written buffers visible before the virtual adapter DMA reads
 * them. POWER cache lines are 128 bytes on the target baseline. */
static void flush_dma_page(const volatile uint8_t *page)
{
    for (uint32_t offset = 0; offset < PAGE_BYTES; offset += 128U) {
        const volatile uint8_t *line = page + offset;
        __asm__ volatile("dcbf 0,%0" : : "r"(line) : "memory");
    }
    __asm__ volatile("sync" ::: "memory");
}

static uint64_t crq_word0(uint8_t valid, uint8_t format, uint16_t length)
{
    return ((uint64_t)valid << 56) | ((uint64_t)format << 48) | length;
}

static int wait_crq(struct vio_crq *queue, uint32_t *index)
{
    for (uint64_t spin = 0; spin < 30000000ULL; ++spin) {
        for (uint32_t slot = 0; slot < CRQ_ENTRIES; ++slot) {
            if (queue[slot].valid != 0) {
                *index = slot;
                __asm__ volatile("sync" ::: "memory");
                return 1;
            }
        }
        __asm__ volatile("or 27,27,27" ::: "memory");
    }
    return 0;
}

static void advance_crq(uint32_t *index)
{
    ++*index;
    if (*index == CRQ_ENTRIES) *index = 0;
}

/* Firmware can leave a vSCSI completion in flight while handing off to the
 * kernel. Match the SRP response tag before accepting a newly issued command. */
static int wait_srp_response(struct vio_crq *queue, uint32_t *index,
                             volatile uint8_t *iu, uint64_t expected_tag,
                             uint8_t expected_opcode)
{
    for (uint32_t response = 0; response < CRQ_ENTRIES; ++response) {
        if (!wait_crq(queue, index)) return 0;
        if (queue[*index].valid == CRQ_CMD_RSP &&
            queue[*index].format == SRP_FORMAT &&
            iu[0] == expected_opcode &&
            read_be64_volatile(iu + 8) == expected_tag)
            return 1;

        queue[*index].valid = 0;
        __asm__ volatile("sync" ::: "memory");
        advance_crq(index);
    }
    return 0;
}

/* Synchronous block interface: one READ(10) or WRITE(10) of 1 to 8
 * consecutive 512-byte blocks at an LBA (2026-12-06: up to one DMA page;
 * before that always one block). */
static void build_rw10(volatile uint8_t *iu, uint64_t data_iova,
                       uint64_t lba, int write, uint64_t tag, uint32_t blocks)
{
    volatile struct srp_command_iu *command =
        (volatile struct srp_command_iu *)iu;
    for (uint32_t i = 0; i < IU_SLOT_BYTES; ++i) iu[i] = 0;
    command->opcode = SRP_CMD;
    /* SRP places data-out format/counts in the high nibble/first count. */
    command->buf_fmt = write ? (uint8_t)(SRP_DATA_DIRECT << 4)
                             : SRP_DATA_DIRECT;
    command->data_out_desc_cnt = write ? 1 : 0;
    command->data_in_desc_cnt = write ? 0 : 1;
    command->tag = tag;
    command->lun = 0;
    command->task_attr = 0; /* SIMPLE. */
    command->cdb[0] = write ? 0x2A : 0x28; /* WRITE(10) / READ(10). */
    command->cdb[2] = (uint8_t)(lba >> 24);
    command->cdb[3] = (uint8_t)(lba >> 16);
    command->cdb[4] = (uint8_t)(lba >> 8);
    command->cdb[5] = (uint8_t)lba;
    command->cdb[7] = (uint8_t)(blocks >> 8);
    command->cdb[8] = (uint8_t)blocks; /* 512-byte blocks. */
    volatile struct srp_direct_descriptor *descriptor =
        (volatile struct srp_direct_descriptor *)(iu + sizeof(*command));
    descriptor->address = data_iova;
    descriptor->key = 0;
    descriptor->length = blocks * 512U;
}

static int submit_rw10_blocks(uint64_t unit, struct vio_crq *queue,
                              uint32_t *index, volatile uint8_t *iu,
                              uint64_t iu_iova, uint64_t data_iova,
                              uint64_t lba, int write, uint64_t tag,
                              uint32_t blocks)
{
    if (blocks == 0 || blocks > PAGE_BYTES / 512U) return 0x600;
    build_rw10(iu, data_iova, lba, write, tag, blocks);
    flush_dma_page(iu);
    if (iu[32] != (write ? 0x2A : 0x28)) return 0x301;

    queue[*index].valid = 0;
    flush_dma_page((const volatile uint8_t *)queue);
    long rc = send_crq(unit, crq_word0(CRQ_CMD_RSP, SRP_FORMAT, 256), iu_iova);
    if (rc != H_SUCCESS) return (int)(0x100U | ((uint32_t)rc & 0xFFU));
    if (!wait_srp_response(queue, index, iu, tag, SRP_RSP)) return 0x200;

    if (queue[*index].valid != CRQ_CMD_RSP ||
        queue[*index].format != SRP_FORMAT)
        return (int)(0x300U | ((uint32_t)queue[*index].valid << 8) |
                     queue[*index].format);
    if (iu[0] != SRP_RSP) return (int)(0x400U | iu[0]);
    uint8_t scsi_status = iu[19];
    queue[*index].valid = 0;
    __asm__ volatile("sync" ::: "memory");
    advance_crq(index);
    return scsi_status == 0 ? 1 : (int)(0x500U | scsi_status);
}

static int submit_rw10(uint64_t unit, struct vio_crq *queue, uint32_t *index,
                       volatile uint8_t *iu, uint64_t iu_iova,
                       uint64_t data_iova, uint64_t lba, int write,
                       uint64_t tag)
{
    return submit_rw10_blocks(unit, queue, index, iu, iu_iova, data_iova, lba,
                              write, tag, 1U);
}

/* Disk commands and sectors moved for the object store since boot. */
static uint32_t store_read_commands;
static uint32_t store_read_sectors;
static uint32_t store_write_commands;
static uint32_t store_write_sectors;
static uint32_t store_queued_transfers;
static uint32_t store_most_in_flight;
/* Responses that came back before a command sent earlier in the batch. */
static uint32_t queue_out_of_order;

void vscsi_store_counts(uint32_t counts[7])
{
    counts[0] = store_read_commands;
    counts[1] = store_read_sectors;
    counts[2] = store_write_commands;
    counts[3] = store_write_sectors;
    counts[4] = store_queued_transfers;
    counts[5] = store_most_in_flight;
    counts[6] = queue_out_of_order;
}

/* Moves blocks (1 to queue_depth * 8) consecutive sectors between the boot
 * session's data pages and the disk: command k covers sectors 8k..8k+7 and
 * uses IU slot k and data page k. All commands are sent before the first
 * response is awaited. Responses can come back in any order; the target puts
 * the command's tag in the response CRQ entry (and the SRP response in the
 * command's IU slot), so each is matched by tag, and responses that
 * match nothing pending (left over from firmware) are dropped. Returns 1 when
 * every command reported GOOD status, otherwise the first failure. A write's
 * data must already be in the data pages; a read leaves it there. The
 * device may finish the commands, and the sectors within one, in any order:
 * only the whole transfer is complete when this returns. */
static int transfer_queued(uint64_t lba, uint32_t blocks, int write,
                           uint32_t *commands_out, uint32_t *overtaken_out)
{
    *overtaken_out = 0;
    uint32_t commands = (blocks + 7U) / 8U;
    if (blocks == 0 || commands > queue_depth) return 0x600;
    uint64_t tags[VSCSI_QUEUE_DEPTH];
    for (uint32_t k = 0; k < commands; ++k) {
        uint32_t count = blocks - k * 8U;
        if (count > 8U) count = 8U;
        ++queue_tag_counter;
        tags[k] = SRP_TAG_BASE | 0x40000000ULL | queue_tag_counter;
        build_rw10(boot_iu + k * IU_SLOT_BYTES, queue_data_iova[k],
                   lba + k * 8U, write, tags[k], count);
    }
    flush_dma_page(boot_iu);
    boot_queue[boot_crq_index].valid = 0;
    flush_dma_page((const volatile uint8_t *)boot_queue);

    uint32_t pending = 0;
    for (uint32_t k = 0; k < commands; ++k) {
        long rc = send_crq(boot_device.unit_address,
                           crq_word0(CRQ_CMD_RSP, SRP_FORMAT, IU_SLOT_BYTES),
                           boot_iu_iova + k * IU_SLOT_BYTES);
        if (rc != H_SUCCESS) {
            /* Collect what was sent before reporting the failure. */
            commands = k;
            if (k == 0) return (int)(0x100U | ((uint32_t)rc & 0xFFU));
            break;
        }
        pending |= 1U << k;
    }
    uint32_t sent = commands;
    *commands_out = sent;
    int result = 1;
    for (uint32_t seen = 0; pending != 0 && seen < CRQ_ENTRIES; ++seen) {
        if (!wait_crq(boot_queue, &boot_crq_index)) return 0x200;
        volatile struct vio_crq *entry = &boot_queue[boot_crq_index];
        uint32_t k = 0;
        while (k < sent && tags[k] != entry->iu_data_ptr) ++k;
        if (entry->valid == CRQ_CMD_RSP && entry->format == SRP_FORMAT &&
            k < sent) {
            volatile uint8_t *iu = boot_iu + k * IU_SLOT_BYTES;
            if ((pending & (1U << k)) != 0 && iu[0] == SRP_RSP &&
                read_be64_volatile(iu + 8) == tags[k]) {
                if ((pending & ((1U << k) - 1U)) != 0) ++*overtaken_out;
                pending &= ~(1U << k);
                if (iu[19] != 0 && result == 1)
                    result = (int)(0x500U | iu[19]);
            }
        }
        entry->valid = 0;
        __asm__ volatile("sync" ::: "memory");
        advance_crq(&boot_crq_index);
    }
    if (pending != 0) return 0x200;
    if (sent != (blocks + 7U) / 8U) return 0x100;
    return result;
}

int vscsi_block_smoke(uintptr_t fdt_address,
                      struct open400i_program_entry *programs,
                      uint32_t program_capacity, uint32_t *program_count)
{
    if (programs == 0 || program_count == 0 ||
        program_capacity < OPEN400I_MAX_PROGRAMS) return 1;
    boot_session_active = 0;
    struct vscsi_device_info device = {0};
    if (!find_vscsi(fdt_address, &device) || device.dma_size < PAGE_BYTES)
        return 2;

    struct vio_crq *queue = (struct vio_crq *)page_alloc();
    volatile uint8_t *iu = (volatile uint8_t *)page_alloc();
    volatile uint8_t *data = (volatile uint8_t *)page_alloc();
    if (queue == 0 || iu == 0 || data == 0) return 3;

    uintptr_t queue_page = (uintptr_t)queue;
    uintptr_t iu_page = (uintptr_t)iu;
    uintptr_t data_page = (uintptr_t)data;
    for (uint32_t i = 0; i < PAGE_BYTES; ++i) {
        ((volatile uint8_t *)queue_page)[i] = 0;
        iu[i] = 0;
        data[i] = 0;
    }
    flush_dma_page((const volatile uint8_t *)queue);
    flush_dma_page(iu);
    flush_dma_page(data);

    if (!map_dma_page(&device, queue_page) || !map_dma_page(&device, iu_page) ||
        !map_dma_page(&device, data_page)) return 4;

    uint64_t queue_iova = queue_page - device.dma_base;
    uint64_t iu_iova = iu_page - device.dma_base;
    uint64_t data_iova = data_page - device.dma_base;
    long rc = hcall3(H_REG_CRQ, device.unit_address, queue_iova, PAGE_BYTES);
    if (rc != H_SUCCESS && rc != H_CLOSED) return 5;

    uint32_t crq_index = 0;
    /* Open the CRQ link with INIT; QEMU returns INIT_COMPLETE. */
    if (send_crq(device.unit_address, 0xC001000000000000ULL, 0) != H_SUCCESS)
        return 6;
    if (!wait_crq(queue, &crq_index)) return 7;
    if (queue[crq_index].valid != CRQ_INIT_RSP ||
        queue[crq_index].format != CRQ_INIT_DONE)
        return (int)(0x10000U | ((uint32_t)queue[crq_index].valid << 8) |
                     queue[crq_index].format);
    queue[crq_index].valid = 0;
    __asm__ volatile("sync" ::: "memory");
    advance_crq(&crq_index);

    /* SRP_LOGIN_REQ: tag 1, 256-byte IU, direct and indirect buffer formats. */
    for (uint32_t i = 0; i < 256; ++i) iu[i] = 0;
    iu[0] = SRP_LOGIN_REQ;
    uint64_t login_tag = SRP_TAG_BASE | 1;
    *(volatile uint64_t *)(iu + 8) = login_tag;
    iu[18] = 1; /* req_it_iu_len = 256, big-endian. */
    iu[25] = SRP_BUF_DIRECT | SRP_BUF_INDIRECT;
    queue[crq_index].valid = 0;
    flush_dma_page(iu);
    flush_dma_page((const volatile uint8_t *)queue);
    rc = send_crq(device.unit_address,
                  crq_word0(CRQ_CMD_RSP, SRP_FORMAT, 64), iu_iova);
    if (rc != H_SUCCESS || !wait_srp_response(queue, &crq_index, iu, login_tag,
                                              SRP_LOGIN_RSP)) return 8;
    int login_ok = queue[crq_index].valid == CRQ_CMD_RSP &&
                   queue[crq_index].format == SRP_FORMAT && iu[0] == SRP_LOGIN_RSP;
    queue[crq_index].valid = 0;
    __asm__ volatile("sync" ::: "memory");
    advance_crq(&crq_index);
    if (!login_ok) return 9;

    /* Read the known sector through the same block transfer helper. */
    for (uint32_t i = 0; i < 512; ++i) data[i] = 0;
    __asm__ volatile("sync" ::: "memory");
    int read_status = 0;
    for (uint64_t attempt = 0; attempt < 3; ++attempt) {
        read_status = submit_rw10(device.unit_address, queue, &crq_index,
                                  iu, iu_iova, data_iova, 1, 0,
                                  SRP_TAG_BASE | (2 + attempt));
        if (read_status == 1) break;
        /* SCSI devices can report power-on unit attention once. Retry after
         * consuming that response; stop for all other protocol failures. */
        if (read_status != 0x502) return 0x10000 | read_status;
        for (uint32_t i = 0; i < 512; ++i) data[i] = 0;
        flush_dma_page(data);
    }
    if (read_status != 1) return 0x10000 | read_status;
    flush_dma_page(data);

    for (uint32_t i = 0; i < 512; ++i) {
        if (data[i] != (uint8_t)(i ^ 0x5AU))
            return (int)(0x20000U | (i << 8) | data[i]);
    }

    /* Write a distinct pattern to LBA 2, then read it back through SRP. */
    for (uint32_t i = 0; i < 512; ++i) data[i] = (uint8_t)(i ^ 0xA5U);
    flush_dma_page(data);
    int write_status = 0;
    for (uint64_t attempt = 0; attempt < 3; ++attempt) {
        write_status = submit_rw10(device.unit_address, queue, &crq_index,
                                   iu, iu_iova, data_iova, 2, 1,
                                   SRP_TAG_BASE | (5 + attempt));
        if (write_status == 1) break;
        if (write_status != 0x502) return 0x30000 | write_status;
    }
    if (write_status != 1) return 0x30000 | write_status;

    for (uint32_t i = 0; i < 512; ++i) data[i] = 0;
    flush_dma_page(data);
    int verify_status = submit_rw10(device.unit_address, queue, &crq_index,
                                    iu, iu_iova, data_iova, 2, 0,
                                    SRP_TAG_BASE | 8);
    if (verify_status != 1) return 0x40000 | verify_status;
    flush_dma_page(data);
    for (uint32_t i = 0; i < 512; ++i) {
        if (data[i] != (uint8_t)(i ^ 0xA5U))
            return (int)(0x50000U | (i << 8) | data[i]);
    }

    /* LBA 8 stores the bounded program catalog; ELF payloads begin at LBA 16. */
    for (uint32_t i = 0; i < 512; ++i) data[i] = 0;
    int header_status = submit_rw10(device.unit_address, queue, &crq_index,
                                    iu, iu_iova, data_iova, PROGRAM_CATALOG_LBA,
                                    0, SRP_TAG_BASE | 9);
    if (header_status != 1) return 0x60000 | header_status;
    flush_dma_page(data);
    static const uint8_t catalog_magic[8] = {'O', '4', 'C', 'A', 'T', '0', '0', '1'};
    for (uint32_t i = 0; i < 8; ++i)
        if (data[i] != catalog_magic[i]) return 0x61000 | i;
    uint32_t count = read_be32(data + 8);
    if (count == 0 || count > OPEN400I_MAX_PROGRAMS ||
        count > program_capacity) return 0x62000;

    for (uint32_t i = 0; i < count; ++i) {
        const volatile uint8_t *descriptor = data + 16U + i * 32U;
        uint32_t name_length = 0;
        while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
               descriptor[name_length] != 0) {
            uint8_t c = descriptor[name_length];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
                return 0x63000 | i;
            ++name_length;
        }
        if (name_length == 0 || name_length == OPEN400I_PROGRAM_NAME_BYTES)
            return 0x64000 | i;
        for (uint32_t n = 0; n < OPEN400I_PROGRAM_NAME_BYTES; ++n)
            programs[i].name[n] = (char)descriptor[n];
        programs[i].start_lba = read_be64_volatile(descriptor + 16);
        programs[i].size = read_be64_volatile(descriptor + 24);
        uint64_t sectors = (programs[i].size + 511U) / 512U;
        if (programs[i].size == 0 || programs[i].size > PROGRAM_MAX_BYTES ||
            programs[i].start_lba < PROGRAM_DATA_FIRST_LBA || sectors == 0 ||
            programs[i].start_lba > PROGRAM_DISK_SECTORS - sectors)
            return 0x65000 | i;
        for (uint32_t j = 0; j < i; ++j) {
            uint64_t other_sectors = (programs[j].size + 511U) / 512U;
            if (programs[i].start_lba < programs[j].start_lba + other_sectors &&
                programs[i].start_lba + sectors > programs[j].start_lba)
                return 0x66000 | i;
            if (program_names_equal(programs[i].name, programs[j].name))
                return 0x67000 | i;
        }
    }
    *program_count = count;
    boot_program_count = count;
    for (uint32_t i = 0; i < count; ++i) boot_programs[i] = programs[i];

    /* Extra data pages for queued commands; without them transfers use one
     * command at a time. */
    queue_data[0] = data_page;
    queue_data_iova[0] = data_iova;
    queue_depth = 1U;
    for (uint32_t k = 1; k < VSCSI_QUEUE_DEPTH; ++k) {
        volatile uint8_t *extra = (volatile uint8_t *)page_alloc();
        if (extra == 0) break;
        for (uint32_t i = 0; i < PAGE_BYTES; ++i) extra[i] = 0;
        flush_dma_page(extra);
        if (!map_dma_page(&device, (uintptr_t)extra)) break;
        queue_data[k] = (uintptr_t)extra;
        queue_data_iova[k] = (uintptr_t)extra - device.dma_base;
        queue_depth = k + 1U;
    }

    /* Keep DMA pages and CRQ registered until the menu-selected image loads. */
    boot_device = device;
    boot_queue = queue;
    boot_iu = iu;
    boot_data = data;
    boot_crq_index = crq_index;
    boot_iu_iova = iu_iova;
    boot_data_iova = data_iova;
    boot_session_active = 1;
    return 1;
}

int vscsi_load_program(uint32_t index, void *program_buffer,
                       uint64_t program_capacity, uint64_t *program_size)
{
    if (!boot_session_active || index >= boot_program_count ||
        program_buffer == 0 || program_size == 0) return 1;
    int status = 0;
    uint64_t start_lba = boot_programs[index].start_lba;
    uint64_t image_size = boot_programs[index].size;
    if (image_size == 0 || image_size > PROGRAM_MAX_BYTES ||
        image_size > program_capacity) return 4;

    volatile uint8_t *destination = (volatile uint8_t *)program_buffer;
    /* One command per DMA page (8 blocks) since 2026-12-06, up to
     * queue_depth of them in flight at once. */
    uint64_t batch_bytes = (uint64_t)queue_depth * PAGE_BYTES;
    for (uint64_t offset = 0; offset < image_size; offset += batch_bytes) {
        uint64_t chunk = image_size - offset;
        if (chunk > batch_bytes) chunk = batch_bytes;
        uint32_t blocks = (uint32_t)((chunk + 511U) / 512U);
        uint32_t commands = 0, overtaken = 0;
        status = transfer_queued(start_lba + offset / 512U, blocks, 0,
                                 &commands, &overtaken);
        if (status != 1) return 0x200 | status;
        __asm__ volatile("sync" ::: "memory");
        for (uint64_t i = 0; i < chunk; ++i) {
            const volatile uint8_t *page =
                (const volatile uint8_t *)queue_data[i / PAGE_BYTES];
            destination[offset + i] = page[i % PAGE_BYTES];
        }
    }
    *program_size = image_size;
    return 0;
}

/* Object-store counts only; program loads are not counted. */
static void note_transfer(uint32_t commands, int write, uint32_t sectors,
                          uint32_t overtaken)
{
    queue_out_of_order += overtaken;
    if (write) {
        store_write_commands += commands;
        store_write_sectors += sectors;
    } else {
        store_read_commands += commands;
        store_read_sectors += sectors;
    }
    if (commands > 1U) ++store_queued_transfers;
    if (commands > store_most_in_flight) store_most_in_flight = commands;
}

/* Small synchronous sector hooks for the kernel object store and, since
 * 2026-12-06, the stream files after it (up to OPEN400I_DISK_SECTORS). The
 * object log follows the bounded host-seeded program area. */
int vscsi_store_read_blocks(uint32_t lba, uint32_t count, void *buffer)
{
    if (!boot_session_active || buffer == 0 || count == 0 ||
        count > VSCSI_STORE_MAX_BLOCKS || lba < OBJECT_STORAGE_FIRST_LBA ||
        lba >= OPEN400I_DISK_SECTORS || count > OPEN400I_DISK_SECTORS - lba)
        return -1;
    if (count > queue_depth * 8U) return -1;
    uint32_t commands = 0, overtaken = 0;
    int status = transfer_queued(lba, count, 0, &commands, &overtaken);
    note_transfer(commands, 0, count, overtaken);
    if (status != 1) return -2;
    __asm__ volatile("sync" ::: "memory");
    uint8_t *destination = (uint8_t *)buffer;
    for (uint32_t i = 0; i < count * 512U; ++i) {
        const volatile uint8_t *page =
            (const volatile uint8_t *)queue_data[i / PAGE_BYTES];
        destination[i] = page[i % PAGE_BYTES];
    }
    return 0;
}

/* The device writes the blocks of one command in an order it chooses; the
 * object store only relies on a command being complete when it returns. */
int vscsi_store_write_blocks(uint32_t lba, uint32_t count, const void *buffer)
{
    if (!boot_session_active || buffer == 0 || count == 0 ||
        count > VSCSI_STORE_MAX_BLOCKS || lba < OBJECT_STORAGE_FIRST_LBA ||
        lba >= OPEN400I_DISK_SECTORS || count > OPEN400I_DISK_SECTORS - lba)
        return -1;
    if (count > queue_depth * 8U) return -1;
    const uint8_t *source = (const uint8_t *)buffer;
    for (uint32_t i = 0; i < count * 512U; ++i) {
        volatile uint8_t *page = (volatile uint8_t *)queue_data[i / PAGE_BYTES];
        page[i % PAGE_BYTES] = source[i];
    }
    for (uint32_t k = 0; k * PAGE_BYTES < count * 512U; ++k)
        flush_dma_page((const volatile uint8_t *)queue_data[k]);
    uint32_t commands = 0, overtaken = 0;
    int status = transfer_queued(lba, count, 1, &commands, &overtaken);
    note_transfer(commands, 1, count, overtaken);
    return status == 1 ? 0 : -2;
}

int vscsi_store_read(uint32_t lba, void *buffer)
{
    return vscsi_store_read_blocks(lba, 1U, buffer);
}

int vscsi_store_write(uint32_t lba, const void *buffer)
{
    return vscsi_store_write_blocks(lba, 1U, buffer);
}

void vscsi_close(void)
{
    if (boot_session_active) {
        (void)hcall3(0x100U, boot_device.unit_address, 0, 0); /* H_FREE_CRQ */
        boot_session_active = 0;
        boot_program_count = 0;
    }
}
