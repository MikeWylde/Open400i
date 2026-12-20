/*
 * Open400i's first persistent object service.
 *
 * Objects are stored as an append-only sequence of records at the end of the
 * vSCSI disk. A record is visible only after its final commit sector is
 * written and its checksum is verified during recovery. Two disk banks and
 * redundant selectors allow live objects to be compacted without replacing
 * the currently selected bank until the new copy is complete.
 */
#include "open400i.h"
#include "open400i_abi.h"

#define SECTOR_BYTES 512U
#define OBJECT_SELECTOR_FIRST 16380U
#define OBJECT_BANK0_FIRST 16384U
#define OBJECT_BANK1_FIRST 20480U
#define OBJECT_BANK_SECTORS 4096U
#define OBJECT_MAX_COUNT OPEN400I_OBJECT_MAX_COUNT
#define OBJECT_MAX_RECORDS 1024U
#define OBJECT_RECORD_PUT 1U
#define OBJECT_RECORD_DELETE 2U
#define OBJECT_AUTH_PUBLIC_READ 1U
#define OBJECT_AUTH_GROUP_READ 2U
/*
 * Members of the object's group may replace its value (2026-12-06). Not
 * delete, rename, or change authority or owner. Version 4 records may carry
 * it; a kernel from before this flag stops replay at such a record, so a
 * disk that uses it must not go back to an older kernel.
 */
#define OBJECT_AUTH_GROUP_CHANGE 4U
#define OBJECT_AUTH_V4_MASK \
    (OBJECT_AUTH_PUBLIC_READ | OBJECT_AUTH_GROUP_READ | OBJECT_AUTH_GROUP_CHANGE)
/*
 * Record groups and large values (2026-12-06, selector format 4). Header
 * byte 10 bit 3 on a version 4 record means "more records of this group
 * follow": replay holds such records back and applies the whole group only
 * when its last record (bit clear) has committed. A group cut short by a
 * crash is dropped, and the next append starts where it began.
 *
 * A value larger than one record (OBJECT_PART_BYTES) is stored as the
 * object itself holding the first 16 KiB and hidden parts NAME#2..NAME#8
 * (NAME#4 until 2026-12-10) holding the rest, all written as one group (with deletes of parts a
 * smaller value no longer needs). '#' is not a name character for
 * callers, so parts are reachable only through their object: reads, the
 * authority checks, deletes and listings all go through the object. Parts
 * belong to the kernel (owner 0) and carry no authority of their own.
 */
#define OBJECT_RECORD_GROUP_NEXT 8U
#define OBJECT_PART_BYTES OPEN400I_OBJECT_MAX_BYTES
#define OBJECT_PART_MAX (OPEN400I_OBJECT_LARGE_MAX_BYTES / OPEN400I_OBJECT_MAX_BYTES)
#define OBJECT_GROUP_MAX (2U * OBJECT_PART_MAX)
/*
 * Transactions (2026-12-14). Between object_store_transaction_begin() and
 * _end(), every record carries OBJECT_RECORD_GROUP_NEXT, and _end() closes
 * the group with a terminator: a delete of OBJECT_TX_END_NAME, a name no
 * object has. So a command that writes several objects reaches the disk
 * all at once or not at all, with the same replay rule as large values.
 * A group holds at most OBJECT_TX_CHUNK records; a transaction that needs
 * more, or that must compact the bank, closes the group there and goes on
 * in a new one (each piece is still whole). If a write fails inside a
 * transaction, the store does not mount again until _end(), so the rest
 * of the command cannot commit without its beginning; the next call after
 * _end() mounts again, which drops the unfinished group. Replay holds up
 * to OBJECT_TX_CHUNK records; a kernel from before this change holds 16
 * and would drop a longer group, so such a disk must not go back to it.
 */
#define OBJECT_TX_CHUNK 96U
#define OBJECT_TX_END_NAME "SYSTEM/TXEND"
#define OBJECT_PENDING_MAX (OBJECT_TX_CHUNK > OBJECT_GROUP_MAX ? OBJECT_TX_CHUNK : OBJECT_GROUP_MAX)
static uint32_t tx_depth;
static uint32_t tx_records;  /* records in the open group */
static int tx_broken;
static int tx_closing;       /* writing the terminator */
static int compacting;
static uint32_t tx_committed; /* groups closed, for DSPSYSSTS */

struct object_index_entry {
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t size;
    uint32_t data_lba;
    uint32_t owner_id;
    uint32_t group_id;
    uint8_t authority_flags;
    uint64_t sequence;
    int active;
};

static const uint8_t object_magic[8] = {'O','4','O','B','J','0','0','1'};
static const uint8_t commit_magic[8] = {'O','4','C','O','M','0','0','1'};
static const uint8_t selector_magic[8] = {'O','4','B','A','N','K','0','1'};
static struct object_index_entry object_index[OBJECT_MAX_COUNT];
static struct object_index_entry compaction_snapshot[OBJECT_MAX_COUNT];
static uint8_t sector[SECTOR_BYTES];
static uint8_t header_copy[SECTOR_BYTES];
static uint8_t compact_value[OPEN400I_OBJECT_MAX_BYTES];
/*
 * Holds a value being rewritten with new metadata (authority or owner). It
 * must not be compact_value: if the append finds the bank full, compaction
 * reuses compact_value for every live object, and the retried append would
 * then write the last compacted object's bytes under this object's name.
 */
static uint8_t rewrite_value[OPEN400I_OBJECT_MAX_BYTES];
static uint32_t log_next_lba;
static uint32_t bank_first_lba;
static uint32_t bank_end_lba;
static uint32_t records_seen;
static uint64_t latest_sequence;
static uint64_t selector_generation;
static uint32_t selector_slot;
static uint32_t active_bank;
static int bank_has_stale_tail;
/*
 * An append cut off by a crash can leave data, header or end-marker sectors
 * past the tail that mount found (data is written before its header, so the
 * tail sector itself may be blank). Appends that end before this LBA also
 * write the blank end marker, so replay never runs into those leftovers
 * (2026-12-06; found by the crash-point test). One record spans at most a
 * header, OPEN400I_OBJECT_MAX_BYTES of data and a commit, plus a marker.
 */
#define OBJECT_RECORD_MAX_SECTORS \
    (2U + (OPEN400I_OBJECT_MAX_BYTES + SECTOR_BYTES - 1U) / SECTOR_BYTES)
static uint32_t crash_leftover_end;
static int store_ready;
static int store_failed;
/*
 * Storage-error recovery (2026-12-06). A failed read or write used to latch
 * store_failed until the next boot, refusing every later call. Now the next
 * public call first mounts the store again from disk (store_usable()): the
 * log replay is the same as at boot, so a half-written record is treated as
 * a torn tail and the next append replaces it, and a commit the device
 * accepted despite an error is kept. If the mount fails too, the call gets
 * -5 and the next one tries again. append_record() and compact_store() keep
 * the plain check: they never remount in the middle of their own work.
 */
static uint32_t active_job_group_id;
static int store_mounted_once;
static int store_recovering;
static uint32_t store_recoveries;
int object_store_init(void);

static int store_usable(void)
{
    if (store_ready && !store_failed) return 1;
    if (!store_mounted_once || store_recovering || tx_broken) return 0;
    store_recovering = 1;
    uint32_t group = active_job_group_id;
    int result = object_store_init();
    active_job_group_id = group;
    store_recovering = 0;
    if (result < 0) return 0;
    ++store_recoveries;
    return 1;
}

/* How many times the store was mounted again after a storage error. */
uint32_t object_store_recoveries(void)
{
    return store_recoveries;
}
/* Private authorities: see private_load() and the section around it. */
static uint32_t private_count;
static int private_damaged;
static void private_load(void);
/* Authorization lists: see autl_load() and the section around it. */
static uint32_t autl_count;
static int autl_damaged;
static void autl_load(void);
static uint32_t autl_level(uint32_t id, uint32_t user_id);
static int autl_index_by_id(uint32_t id);

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t get_be16(const uint8_t *p)
{
    return ((uint32_t)p[0] << 8) | p[1];
}

static uint64_t get_be64(const uint8_t *p)
{
    return ((uint64_t)get_be32(p) << 32) | get_be32(p + 4);
}

static void put_be32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static void put_be16(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void put_be64(uint8_t *p, uint64_t value)
{
    put_be32(p, (uint32_t)(value >> 32));
    put_be32(p + 4, (uint32_t)value);
}

static uint32_t hash_bytes(uint32_t hash, const uint8_t *bytes, uint32_t size)
{
    for (uint32_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 16777619U;
    }
    return hash;
}

/* Copy a user name into the canonical uppercase library/object form. */
static int canonical_name(const char *source, uint32_t length, char *target)
{
    if (source == 0 || target == 0 || length == 0 ||
        length >= OPEN400I_OBJECT_NAME_BYTES) return 0;
    uint32_t slash = UINT32_MAX;
    uint32_t component_length = 0;
    for (uint32_t i = 0; i < length; ++i) {
        uint8_t c = (uint8_t)source[i];
        if (c == '/') {
            if (slash != UINT32_MAX || component_length == 0) return 0;
            slash = i;
            component_length = 0;
            target[i] = '/';
            continue;
        }
        if (c >= 'a' && c <= 'z') c = (uint8_t)(c - 'a' + 'A');
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-' || c == '.')) return 0;
        ++component_length;
        if (component_length > 15U) return 0;
        target[i] = (char)c;
    }
    if (component_length == 0 || (slash != UINT32_MAX && slash == length - 1U))
        return 0;
    target[length] = '\0';
    return 1;
}

static int same_name(const char *left, const char *right)
{
    for (uint32_t i = 0; i < OPEN400I_OBJECT_NAME_BYTES; ++i) {
        if (left[i] != right[i]) return 0;
        if (left[i] == '\0') return 1;
    }
    return 1;
}

static int find_entry(const char *name)
{
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i)
        if (object_index[i].active && same_name(object_index[i].name, name))
            return (int)i;
    return -1;
}

static int free_entry(void)
{
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i)
        if (!object_index[i].active) return (int)i;
    return -1;
}

/* NAME#n for part n (2-4) of a large value; 0 if the name is too long. */
static int part_name(const char *canonical, uint32_t part,
                     char out[OPEN400I_OBJECT_NAME_BYTES], uint32_t *length)
{
    uint32_t n = 0;
    while (n < OPEN400I_OBJECT_NAME_BYTES && canonical[n] != '\0') ++n;
    if (n + 2U >= OPEN400I_OBJECT_NAME_BYTES) return 0;
    for (uint32_t i = 0; i < n; ++i) out[i] = canonical[i];
    out[n] = '#';
    out[n + 1U] = (char)('0' + part);
    for (uint32_t i = n + 2U; i < OPEN400I_OBJECT_NAME_BYTES; ++i) out[i] = '\0';
    *length = n + 2U;
    return 1;
}

/* Is this a hidden part (name ends in #2..#8)? */
static int is_part_name(const char *name)
{
    uint32_t n = 0;
    while (n < OPEN400I_OBJECT_NAME_BYTES && name[n] != '\0') ++n;
    return n > 2U && name[n - 2U] == '#' && name[n - 1U] >= '2' &&
           name[n - 1U] <= (char)('0' + OBJECT_PART_MAX);
}

/* The index entry of part `part` of the object named canonical, or -1. */
static int find_part(const char *canonical, uint32_t part)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t length = 0;
    if (!part_name(canonical, part, name, &length)) return -1;
    return find_entry(name);
}

/* How many parts the object has, itself included (1 when none). */
static uint32_t part_count(const char *canonical)
{
    uint32_t parts = 1;
    while (parts < OBJECT_PART_MAX && find_part(canonical, parts + 1U) >= 0) ++parts;
    return parts;
}

/* The object's whole size: itself plus its parts. */
static uint32_t total_size(uint32_t entry)
{
    uint32_t size = object_index[entry].size;
    uint32_t parts = part_count(object_index[entry].name);
    for (uint32_t part = 2; part <= parts; ++part)
        size += object_index[find_part(object_index[entry].name, part)].size;
    return size;
}

/* A name replay accepts: canonical, or a canonical name followed by #2..#8. */
static int stored_name_ok(const char *name, uint32_t length)
{
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    uint32_t base = length > 2U && is_part_name(name) ? length - 2U : length;
    if (!canonical_name(name, base, canonical)) return 0;
    for (uint32_t i = 0; i < base; ++i)
        if (canonical[i] != name[i]) return 0;
    return 1;
}

static int sector_is_zero(const uint8_t *bytes)
{
    for (uint32_t i = 0; i < SECTOR_BYTES; ++i)
        if (bytes[i] != 0) return 0;
    return 1;
}

static int read_sector(uint32_t lba)
{
    return vscsi_store_read(lba, sector) == 0;
}

static int write_sector(uint32_t lba)
{
    return vscsi_store_write(lba, sector) == 0;
}

/* Value data moves up to VSCSI_STORE_MAX_BLOCKS sectors per disk command
 * (2026-12-06). Headers, commits and selectors stay single-sector writes,
 * each issued only after the previous command completed. */
static uint8_t block_buffer[VSCSI_STORE_MAX_BLOCKS * SECTOR_BYTES];

static uint32_t batch_blocks(uint32_t done, uint32_t total)
{
    uint32_t count = total - done;
    return count > VSCSI_STORE_MAX_BLOCKS ? VSCSI_STORE_MAX_BLOCKS : count;
}

/* Copies size bytes of value data starting at data_lba into destination. */
static int read_value(uint32_t data_lba, uint32_t size, uint8_t *destination)
{
    uint32_t blocks = (size + SECTOR_BYTES - 1U) / SECTOR_BYTES;
    uint32_t copied = 0;
    for (uint32_t block = 0; block < blocks;) {
        uint32_t count = batch_blocks(block, blocks);
        if (vscsi_store_read_blocks(data_lba + block, count, block_buffer) != 0)
            return 0;
        uint32_t bytes = size - copied;
        if (bytes > count * SECTOR_BYTES) bytes = count * SECTOR_BYTES;
        for (uint32_t i = 0; i < bytes; ++i) destination[copied + i] = block_buffer[i];
        copied += bytes;
        block += count;
    }
    return 1;
}

static uint32_t bank_first(uint32_t bank)
{
    return bank == 0 ? OBJECT_BANK0_FIRST : OBJECT_BANK1_FIRST;
}

/*
 * Selector format 2 (2026-12-06) marks a store that this kernel has mounted:
 * its log may hold records an older kernel cannot replay (group-change
 * authority), and an older kernel would treat them as a torn tail and append
 * over them. Older kernels accept only format 1, so they refuse to mount a
 * format 2 store instead. Format 1 selectors are rewritten as 2 at mount.
 *
 * Format 3 (2026-12-06): values may be up to 16 KiB (OPEN400I_OBJECT_MAX_BYTES)
 * instead of 4 KiB. A format-2 kernel would treat a larger record as a torn
 * tail, so it must refuse the store; older selectors are rewritten as 3 at
 * mount, the same way.
 *
 * Format 4 (2026-12-06): record groups and hidden value parts (see
 * OBJECT_RECORD_GROUP_NEXT). A format-3 kernel would apply half a group
 * or stop at a part's name, so it must refuse the store too.
 */
#define SELECTOR_FORMAT 4U

static int selector_read(uint32_t slot, uint64_t *generation, uint32_t *bank,
                         uint8_t *flags, int *nonempty, uint8_t *format)
{
    if (vscsi_store_read(OBJECT_SELECTOR_FIRST + slot, sector) != 0) return -1;
    *nonempty = !sector_is_zero(sector);
    if (!*nonempty) return 0;
    for (uint32_t i = 0; i < SECTOR_BYTES; ++i) header_copy[i] = sector[i];
    uint32_t checksum = get_be32(header_copy + 20);
    for (uint32_t i = 20; i < 24; ++i) header_copy[i] = 0;
    if (header_copy[0] != selector_magic[0] || header_copy[1] != selector_magic[1] ||
        header_copy[2] != selector_magic[2] || header_copy[3] != selector_magic[3] ||
        header_copy[4] != selector_magic[4] || header_copy[5] != selector_magic[5] ||
        header_copy[6] != selector_magic[6] || header_copy[7] != selector_magic[7] ||
        header_copy[16] > 1 || (header_copy[17] & ~1U) != 0 || header_copy[18] != 0 ||
        header_copy[19] < 1U || header_copy[19] > SELECTOR_FORMAT ||
        hash_bytes(2166136261U, header_copy, SECTOR_BYTES) != checksum)
        return 0;
    *format = header_copy[19];
    *generation = get_be64(header_copy + 8);
    *bank = header_copy[16];
    *flags = header_copy[17];
    return 1;
}

static int selector_write(uint32_t slot, uint32_t bank, uint64_t generation,
                          uint8_t flags)
{
    for (uint32_t i = 0; i < SECTOR_BYTES; ++i) sector[i] = 0;
    for (uint32_t i = 0; i < 8; ++i) sector[i] = selector_magic[i];
    put_be64(sector + 8, generation);
    sector[16] = (uint8_t)bank;
    sector[17] = flags;
    sector[19] = SELECTOR_FORMAT;
    uint32_t checksum = hash_bytes(2166136261U, sector, SECTOR_BYTES);
    put_be32(sector + 20, checksum);
    return vscsi_store_write(OBJECT_SELECTOR_FIRST + slot, sector) == 0 ? 0 : -1;
}

static void apply_record(uint8_t operation, const char *name, uint32_t size,
                         uint32_t data_lba, uint64_t sequence,
                         uint32_t owner_id, uint32_t group_id,
                         uint8_t authority_flags)
{
    int index = find_entry(name);
    if (operation == OBJECT_RECORD_DELETE) {
        if (index >= 0) object_index[index].active = 0;
        return;
    }
    if (index < 0) index = free_entry();
    if (index < 0) return;
    for (uint32_t i = 0; i < OPEN400I_OBJECT_NAME_BYTES; ++i)
        object_index[index].name[i] = name[i];
    object_index[index].size = size;
    object_index[index].data_lba = data_lba;
    object_index[index].sequence = sequence;
    object_index[index].owner_id = owner_id;
    object_index[index].group_id = group_id;
    object_index[index].authority_flags = authority_flags & OBJECT_AUTH_V4_MASK;
    object_index[index].active = 1;
}

/* Records of a group not yet complete during replay. */
struct pending_record {
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint8_t operation;
    uint8_t authority_flags;
    uint32_t size, data_lba, owner_id, group_id;
    uint64_t sequence;
};
static struct pending_record pending_records[OBJECT_PENDING_MAX];

/* Mount by replaying complete, checksummed records up to the first bad tail. */
int object_store_init(void)
{
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i)
        object_index[i].active = 0;
    log_next_lba = OBJECT_BANK0_FIRST;
    bank_first_lba = OBJECT_BANK0_FIRST;
    bank_end_lba = OBJECT_BANK0_FIRST + OBJECT_BANK_SECTORS;
    records_seen = 0;
    latest_sequence = 0;
    selector_generation = 0;
    selector_slot = 0;
    active_bank = 0;
    bank_has_stale_tail = 0;
    store_ready = 0;
    store_failed = 0;
    active_job_group_id = 0;
    private_count = 0;
    private_damaged = 0;
    autl_count = 0;
    autl_damaged = 0;

    uint64_t generations[2] = {0, 0};
    uint32_t banks[2] = {0, 0};
    uint8_t flags[2] = {0, 0};
    int nonempty[2] = {0, 0};
    uint8_t formats[2] = {0, 0};
    int valid[2];
    valid[0] = selector_read(0, &generations[0], &banks[0], &flags[0], &nonempty[0],
                             &formats[0]);
    valid[1] = selector_read(1, &generations[1], &banks[1], &flags[1], &nonempty[1],
                             &formats[1]);
    if (valid[0] < 0 || valid[1] < 0) return -1;
    /*
     * Upgrade valid format 1 selectors in place, the older slot first, with
     * the same generation, bank, and flags. Nothing else changes, and a
     * crash part-way leaves selectors this kernel still reads.
     */
    for (uint32_t pass = 0; pass < 2U; ++pass) {
        uint32_t newer = valid[0] > 0 && valid[1] > 0 && generations[1] > generations[0]
            ? 1U : 0U;
        uint32_t slot = pass == 0 ? newer ^ 1U : newer;
        if (valid[slot] > 0 && formats[slot] < SELECTOR_FORMAT) {
            if (selector_write(slot, banks[slot], generations[slot], flags[slot]) != 0)
                return -1;
            formats[slot] = SELECTOR_FORMAT;
        }
    }
    if (valid[0] == 0 && valid[1] == 0) {
        /* Blank selectors identify a new store or the pre-selector v1 log. */
        if (nonempty[0] || nonempty[1] || selector_write(0, 0, 1, 0) != 0)
            return -1;
        selector_slot = 0;
        selector_generation = 1;
        active_bank = 0;
    } else if (valid[0] > 0 && valid[1] > 0) {
        if (generations[0] == generations[1] && banks[0] != banks[1]) return -1;
        selector_slot = generations[1] > generations[0] ? 1U : 0U;
        selector_generation = generations[selector_slot];
        active_bank = banks[selector_slot];
        bank_has_stale_tail = flags[selector_slot] & 1U;
    } else {
        selector_slot = valid[0] > 0 ? 0U : 1U;
        selector_generation = generations[selector_slot];
        active_bank = banks[selector_slot];
        bank_has_stale_tail = flags[selector_slot] & 1U;
    }
    bank_first_lba = bank_first(active_bank);
    bank_end_lba = bank_first_lba + OBJECT_BANK_SECTORS;

    uint32_t cursor = bank_first_lba;
    int recovered_tail = 0;
    uint32_t pending_count = 0, group_start_lba = 0, group_start_records = 0;
    uint64_t group_start_sequence = 0;
    while (cursor + 1U < bank_end_lba && records_seen < OBJECT_MAX_RECORDS) {
        if (!read_sector(cursor)) return -1;
        if (sector_is_zero(sector)) break;
        for (uint32_t i = 0; i < SECTOR_BYTES; ++i) header_copy[i] = sector[i];
        if (get_be32(header_copy + 28) != 64U ||
            (header_copy[11] < 1U || header_copy[11] > 4U) ||
            (header_copy[11] < 3U && header_copy[10] != 0U) ||
            (header_copy[11] == 3U &&
             (header_copy[10] & ~OBJECT_AUTH_PUBLIC_READ) != 0U) ||
            (header_copy[11] == 4U &&
             (header_copy[10] & ~(OBJECT_AUTH_V4_MASK | OBJECT_RECORD_GROUP_NEXT)) != 0U) ||
            header_copy[0] != object_magic[0] || header_copy[1] != object_magic[1] ||
            header_copy[2] != object_magic[2] || header_copy[3] != object_magic[3] ||
            header_copy[4] != object_magic[4] || header_copy[5] != object_magic[5] ||
            header_copy[6] != object_magic[6] || header_copy[7] != object_magic[7]) {
            recovered_tail = 1;
            break;
        }

        uint8_t operation = header_copy[8];
        uint32_t name_length = header_copy[9];
        uint32_t data_length = get_be32(header_copy + 12);
        uint32_t record_version = header_copy[11];
        uint64_t sequence = record_version >= 2U
            ? get_be32(header_copy + 16) : get_be64(header_copy + 16);
        uint32_t owner_id = record_version == 4U
            ? get_be16(header_copy + 20)
            : (record_version >= 2U ? get_be32(header_copy + 20) : 0U);
        uint32_t group_id = record_version == 4U
            ? get_be16(header_copy + 22) : 0U;
        uint8_t authority_flags = record_version >= 3U ? header_copy[10] : 0U;
        uint32_t expected_hash = get_be32(header_copy + 24);
        uint32_t data_sectors = (data_length + SECTOR_BYTES - 1U) / SECTOR_BYTES;
        if ((operation != OBJECT_RECORD_PUT && operation != OBJECT_RECORD_DELETE) ||
            name_length == 0 || name_length >= OPEN400I_OBJECT_NAME_BYTES ||
            data_length > OPEN400I_OBJECT_MAX_BYTES ||
            (operation == OBJECT_RECORD_DELETE && data_length != 0) ||
            sequence != latest_sequence + 1U ||
            cursor + data_sectors + 2U > bank_end_lba) {
            recovered_tail = 1;
            break;
        }

        char name[OPEN400I_OBJECT_NAME_BYTES] = {0};
        for (uint32_t i = 0; i < name_length; ++i)
            name[i] = (char)header_copy[32U + i];
        if (!stored_name_ok(name, name_length)) {
            recovered_tail = 1;
            break;
        }

        /* Recompute over the header with its hash field cleared, then sectors. */
        for (uint32_t i = 24; i < 28; ++i) header_copy[i] = 0;
        uint32_t hash = hash_bytes(2166136261U, header_copy, SECTOR_BYTES);
        uint32_t data_lba = cursor + 1U;
        for (uint32_t block = 0; block < data_sectors;) {
            uint32_t count = batch_blocks(block, data_sectors);
            if (vscsi_store_read_blocks(data_lba + block, count, block_buffer) != 0)
                return -1;
            hash = hash_bytes(hash, block_buffer, count * SECTOR_BYTES);
            block += count;
        }

        uint32_t commit_lba = data_lba + data_sectors;
        if (!read_sector(commit_lba)) return -1;
        if (sector[0] != commit_magic[0] || sector[1] != commit_magic[1] ||
            sector[2] != commit_magic[2] || sector[3] != commit_magic[3] ||
            sector[4] != commit_magic[4] || sector[5] != commit_magic[5] ||
            sector[6] != commit_magic[6] || sector[7] != commit_magic[7] ||
            get_be64(sector + 8) != sequence || get_be32(sector + 16) != expected_hash ||
            hash != expected_hash) {
            recovered_tail = 1;
            break;
        }

        if ((authority_flags & OBJECT_RECORD_GROUP_NEXT) != 0U) {
            /* Held back until the group's last record commits. */
            if (pending_count == OBJECT_PENDING_MAX) {
                recovered_tail = 1;
                break;
            }
            if (pending_count == 0) {
                group_start_lba = cursor;
                group_start_sequence = latest_sequence;
                group_start_records = records_seen;
            }
            struct pending_record *held = &pending_records[pending_count++];
            for (uint32_t i = 0; i < OPEN400I_OBJECT_NAME_BYTES; ++i) held->name[i] = name[i];
            held->operation = operation;
            held->authority_flags = authority_flags;
            held->size = data_length;
            held->data_lba = data_lba;
            held->owner_id = owner_id;
            held->group_id = group_id;
            held->sequence = sequence;
        } else {
            for (uint32_t i = 0; i < pending_count; ++i) {
                const struct pending_record *held = &pending_records[i];
                apply_record(held->operation, held->name, held->size, held->data_lba,
                             held->sequence, held->owner_id, held->group_id,
                             held->authority_flags);
            }
            pending_count = 0;
            apply_record(operation, name, data_length, data_lba, sequence, owner_id,
                         group_id, authority_flags);
        }
        latest_sequence = sequence;
        ++records_seen;
        cursor = commit_lba + 1U;
    }
    /* Sectors up to here may hold records; leftovers of a crash may follow. */
    uint32_t scan_end = cursor;
    if (pending_count != 0) {
        /* A group cut short: drop it, and write over it from its start. */
        recovered_tail = 1;
        cursor = group_start_lba;
        latest_sequence = group_start_sequence;
        records_seen = group_start_records;
    }
    log_next_lba = cursor;
    crash_leftover_end = scan_end + OBJECT_RECORD_MAX_SECTORS + 1U;
    store_ready = 1;
    store_mounted_once = 1;
    autl_load();
    private_load();
    return recovered_tail ? 1 : 0;
}

void object_store_set_job_group(uint32_t group_id)
{
    active_job_group_id = group_id;
}

static int tx_close_group(void);

static int append_record(uint8_t operation, const char *name, uint32_t name_length,
                         const void *data, uint32_t data_length,
                         uint32_t owner_id, uint32_t group_id,
                         uint8_t authority_flags)
{
    if (!store_ready || store_failed) return -5;
    if (owner_id > UINT16_MAX || group_id > UINT16_MAX) return -22;
    int in_tx = tx_depth != 0U && !compacting && !tx_closing;
    if (in_tx && tx_records + 1U >= OBJECT_TX_CHUNK) {
        int closed = tx_close_group();
        if (closed != 0) return closed;
    }
    /* Inside a transaction keep room for the terminator (2 sectors). */
    uint32_t reserve = in_tx ? 1U : 0U;
    if (records_seen + reserve >= OBJECT_MAX_RECORDS) return -28;
    uint32_t data_sectors = (data_length + SECTOR_BYTES - 1U) / SECTOR_BYTES;
    uint32_t needed = data_sectors + 2U + 2U * reserve;
    if (log_next_lba > bank_end_lba || needed > bank_end_lba - log_next_lba)
        return -28;
    if (in_tx) authority_flags |= OBJECT_RECORD_GROUP_NEXT;

    uint32_t data_lba = log_next_lba + 1U;
    uint64_t sequence = latest_sequence + 1U;
    uint32_t commit_lba = data_lba + data_sectors;
    for (uint32_t i = 0; i < SECTOR_BYTES; ++i) header_copy[i] = 0;
    for (uint32_t i = 0; i < 8; ++i) header_copy[i] = object_magic[i];
    header_copy[8] = operation;
    header_copy[9] = (uint8_t)name_length;
    header_copy[10] = authority_flags;
    header_copy[11] = 4U;
    put_be32(header_copy + 12, data_length);
    put_be32(header_copy + 16, (uint32_t)sequence);
    put_be16(header_copy + 20, owner_id);
    put_be16(header_copy + 22, group_id);
    put_be32(header_copy + 28, 64U);
    for (uint32_t i = 0; i < name_length; ++i)
        header_copy[32U + i] = (uint8_t)name[i];
    uint32_t hash = hash_bytes(2166136261U, header_copy, SECTOR_BYTES);
    const uint8_t *source = (const uint8_t *)data;
    uint32_t copied = 0;
    for (uint32_t block = 0; block < data_sectors;) {
        uint32_t count = batch_blocks(block, data_sectors);
        for (uint32_t i = 0; i < count * SECTOR_BYTES; ++i) {
            uint8_t value = copied < data_length ? source[copied] : 0;
            block_buffer[i] = value;
            if (copied < data_length) ++copied;
        }
        hash = hash_bytes(hash, block_buffer, count * SECTOR_BYTES);
        if (vscsi_store_write_blocks(data_lba + block, count, block_buffer) != 0) {
            store_failed = 1;
            if (in_tx) tx_broken = 1;
            return -5;
        }
        block += count;
    }

    for (uint32_t i = 0; i < SECTOR_BYTES; ++i) sector[i] = header_copy[i];
    put_be32(sector + 24, hash);
    if (!write_sector(log_next_lba)) {
        store_failed = 1;
        if (in_tx) tx_broken = 1;
        return -5;
    }

    /* A reused bank may have stale records behind the new tail, and a crash
     * may have left part of a record there. Persist a blank end marker before
     * the commit so replay cannot consume that tail. */
    if ((bank_has_stale_tail || commit_lba + 1U < crash_leftover_end) &&
        commit_lba + 1U < bank_end_lba) {
        for (uint32_t i = 0; i < SECTOR_BYTES; ++i) sector[i] = 0;
        if (!write_sector(commit_lba + 1U)) {
            store_failed = 1;
            if (in_tx) tx_broken = 1;
            return -5;
        }
    }

    for (uint32_t i = 0; i < SECTOR_BYTES; ++i) sector[i] = 0;
    for (uint32_t i = 0; i < 8; ++i) sector[i] = commit_magic[i];
    put_be64(sector + 8, sequence);
    put_be32(sector + 16, hash);
    if (!write_sector(commit_lba)) {
        /* The device may have accepted the commit despite a lost response. */
        store_failed = 1;
        if (in_tx) tx_broken = 1;
        return -5;
    }
    if (in_tx) ++tx_records;

    apply_record(operation, name, data_length, data_lba, sequence, owner_id,
                 group_id, authority_flags);
    latest_sequence = sequence;
    ++records_seen;
    log_next_lba = commit_lba + 1U;
    return 0;
}

/* One record of a group for append_group(). */
struct group_record {
    const char *name;
    uint32_t name_length;
    const uint8_t *data;
    uint32_t data_length;
    uint8_t operation;
    uint8_t authority_flags;
    uint32_t owner_id, group_id;
};

static int compact_store(void);

/*
 * Appends records as one group: replay applies all of them or none. The
 * group must fit in the bank as a whole (compacting first if it does not),
 * so it is never split by a compaction. A failure part-way marks the store
 * failed; the next call mounts it again, which drops the partial group.
 */
static int append_group(const struct group_record *records, uint32_t count)
{
    uint32_t needed = 1U; /* the end marker */
    for (uint32_t i = 0; i < count; ++i)
        needed += (records[i].data_length + SECTOR_BYTES - 1U) / SECTOR_BYTES + 2U;
    uint32_t extra = 0;
    if (tx_depth != 0U) {
        /* Not split between two transaction groups; room for the terminator. */
        if (tx_records != 0U && tx_records + count + 1U >= OBJECT_TX_CHUNK) {
            int closed = tx_close_group();
            if (closed != 0) return closed;
        }
        extra = 1U;
        needed += 2U;
    }
    for (uint32_t attempt = 0; ; ++attempt) {
        if (records_seen + count + extra <= OBJECT_MAX_RECORDS && log_next_lba <= bank_end_lba &&
            needed <= bank_end_lba - log_next_lba) break;
        if (attempt != 0) return -28;
        int compacted = compact_store();
        if (compacted != 0) return compacted;
    }
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t flags = records[i].authority_flags;
        if (i + 1U < count) flags |= OBJECT_RECORD_GROUP_NEXT;
        int result = append_record(records[i].operation, records[i].name,
                                   records[i].name_length, records[i].data,
                                   records[i].data_length, records[i].owner_id,
                                   records[i].group_id, flags);
        if (result != 0) {
            store_failed = 1;
            if (tx_depth != 0U) tx_broken = 1;
            return result == -28 ? -5 : result;
        }
    }
    return 0;
}

/* Ends the open transaction group with its terminator record. */
static int tx_close_group(void)
{
    if (tx_records == 0U) return 0;
    if (tx_broken) return -5;
    static const char end_name[] = OBJECT_TX_END_NAME;
    tx_closing = 1;
    int result = append_record(OBJECT_RECORD_DELETE, end_name, sizeof(end_name) - 1U,
                               0, 0, 0U, 0U, 0U);
    tx_closing = 0;
    if (result != 0) {
        store_failed = 1;
        tx_broken = 1;
        return result == -28 ? -5 : result;
    }
    tx_records = 0;
    ++tx_committed;
    return 0;
}

void object_store_transaction_begin(void)
{
    ++tx_depth;
}

/* 0, or -5 when part of the transaction could not be written. */
int object_store_transaction_end(void)
{
    if (tx_depth == 0U) return 0;
    if (--tx_depth != 0U) return 0;
    int result = tx_broken ? -5 : tx_close_group();
    tx_records = 0;
    tx_broken = 0;
    return result;
}

uint32_t object_store_transactions(void)
{
    return tx_committed;
}

/*
 * Writes the object canonical with a value of any size up to
 * OPEN400I_OBJECT_LARGE_MAX_BYTES as one group: the object with the first
 * part, its hidden parts, and deletes of parts left from a larger value.
 * (A delete is the same with data_length 0 and delete set.)
 */
static int put_parts(const char *canonical, uint32_t name_length, const uint8_t *data,
                     uint32_t data_length, int delete, uint32_t owner_id,
                     uint32_t group_id, uint8_t authority_flags)
{
    uint32_t parts = delete || data_length <= OBJECT_PART_BYTES
        ? 1U : (data_length + OBJECT_PART_BYTES - 1U) / OBJECT_PART_BYTES;
    uint32_t old_parts = part_count(canonical);
    struct group_record records[OBJECT_GROUP_MAX];
    char names[OBJECT_GROUP_MAX][OPEN400I_OBJECT_NAME_BYTES];
    uint32_t count = 0, new_entries = find_entry(canonical) < 0 && !delete ? 1U : 0U;
    for (uint32_t part = 2; part <= parts || part <= old_parts; ++part) {
        uint32_t length = 0;
        if (!part_name(canonical, part, names[count], &length)) return -7;
        struct group_record *record = &records[count++];
        record->name = names[count - 1U];
        record->name_length = length;
        record->owner_id = 0;
        record->group_id = 0;
        record->authority_flags = 0;
        if (part <= parts) {
            uint32_t from = (part - 1U) * OBJECT_PART_BYTES;
            record->operation = OBJECT_RECORD_PUT;
            record->data = data + from;
            record->data_length = data_length - from < OBJECT_PART_BYTES
                ? data_length - from : OBJECT_PART_BYTES;
            if (part > old_parts) ++new_entries;
        } else {
            record->operation = OBJECT_RECORD_DELETE;
            record->data = 0;
            record->data_length = 0;
        }
    }
    uint32_t free_entries = 0;
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i)
        if (!object_index[i].active) ++free_entries;
    if (new_entries > free_entries) return -28;
    /* The object itself goes last: it is what callers see. */
    struct group_record *record = &records[count++];
    record->name = canonical;
    record->name_length = name_length;
    record->operation = delete ? OBJECT_RECORD_DELETE : OBJECT_RECORD_PUT;
    record->data = delete ? 0 : data;
    record->data_length = delete ? 0
        : (data_length < OBJECT_PART_BYTES ? data_length : OBJECT_PART_BYTES);
    record->owner_id = owner_id;
    record->group_id = group_id;
    record->authority_flags = delete ? 0U : authority_flags;
    return append_group(records, count);
}

static int compact_store_now(void);

/* Rewrite only live values into the inactive bank, then switch its selector.
 * Both selector sectors point at the old bank before it remains untouched;
 * only after the new bank is complete is a newer selector written. */
static int compact_store(void)
{
    if (!store_ready || store_failed) return -5;
    if (selector_generation > UINT64_MAX - 2U) return -28;
    if (tx_depth != 0U) {
        int closed = tx_close_group();
        if (closed != 0) return closed;
    }
    compacting = 1;
    int result = compact_store_now();
    compacting = 0;
    return result;
}

static int compact_store_now(void)
{
    uint32_t stale_slot = selector_slot ^ 1U;
    if (selector_write(stale_slot, active_bank, selector_generation + 1U,
                       bank_has_stale_tail ? 1U : 0U) != 0) {
        store_failed = 1;
        store_ready = 0;
        return -5;
    }
    selector_slot = stale_slot;
    ++selector_generation;

    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i) {
        compaction_snapshot[i].active = object_index[i].active;
        if (!object_index[i].active) continue;
        for (uint32_t n = 0; n < OPEN400I_OBJECT_NAME_BYTES; ++n)
            compaction_snapshot[i].name[n] = object_index[i].name[n];
        compaction_snapshot[i].size = object_index[i].size;
        compaction_snapshot[i].data_lba = object_index[i].data_lba;
        compaction_snapshot[i].owner_id = object_index[i].owner_id;
        compaction_snapshot[i].group_id = object_index[i].group_id;
        compaction_snapshot[i].authority_flags = object_index[i].authority_flags;
        compaction_snapshot[i].sequence = object_index[i].sequence;
    }

    uint32_t target_bank = active_bank ^ 1U;
    active_bank = target_bank;
    bank_has_stale_tail = 1;
    crash_leftover_end = 0;
    bank_first_lba = bank_first(target_bank);
    bank_end_lba = bank_first_lba + OBJECT_BANK_SECTORS;
    log_next_lba = bank_first_lba;
    records_seen = 0;
    latest_sequence = 0;
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i)
        object_index[i].active = 0;

    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i) {
        const struct object_index_entry *entry = &compaction_snapshot[i];
        if (!entry->active) continue;
        if (!read_value(entry->data_lba, entry->size, compact_value)) {
            store_failed = 1;
            store_ready = 0;
            return -5;
        }
        uint32_t name_length = 0;
        while (name_length < OPEN400I_OBJECT_NAME_BYTES &&
               entry->name[name_length] != '\0') ++name_length;
        int result = append_record(OBJECT_RECORD_PUT, entry->name, name_length,
                                   compact_value, entry->size, entry->owner_id,
                                   entry->group_id, entry->authority_flags);
        if (result != 0) {
            store_failed = 1;
            store_ready = 0;
            return result;
        }
    }

    uint32_t commit_slot = selector_slot ^ 1U;
    if (selector_write(commit_slot, target_bank, selector_generation + 1U, 1U) != 0) {
        store_failed = 1;
        store_ready = 0;
        return -5;
    }
    selector_slot = commit_slot;
    ++selector_generation;
    return 0;
}

/*
 * SYSTEM/ is the kernel's namespace (profile table, per-profile job queues
 * and logs). Only kernel callers (user_id 0) may touch it: programs get -13
 * for every operation and never see it in listings. Without this a program
 * could pre-create another profile's future queue object or delete its own
 * job history behind the kernel's back.
 */
static int is_kernel_name(const char *canonical)
{
    static const char prefix[] = "SYSTEM/";
    for (uint32_t i = 0; i + 1U < sizeof(prefix); ++i)
        if (canonical[i] != prefix[i]) return 0;
    return 1;
}

static int put_internal(uint32_t user_id, uint32_t new_owner_id,
                        const char *name, uint32_t name_length,
                        const void *data, uint32_t data_length);

/*
 * Private authorities (2026-12-06): a named profile may read (*USE, level 1)
 * or also replace (*CHANGE, level 2) one object, beyond the owner, group
 * and public rules. Kept in the kernel object SYSTEM/PRVAUT (absent when
 * there are none): "O4PA0001", count (4), then up to PRIVATE_MAX entries of
 * canonical name (32, zero-filled), user ID (4), level (1), zero (3), then
 * FNV-1a over everything before it. Only the owner deletes or changes an
 * object's authority, as before. Entries for an object are removed before
 * the object is deleted, so an interruption can only lose a grant, never
 * hand one to a later object of the same name; mounting also drops entries
 * whose object is gone. A table that fails its checks is ignored (no
 * private authority at all) and replaced at the next change.
 */
#define PRIVATE_MAX 64U
#define PRIVATE_ENTRY_BYTES 40U
#define PRIVATE_HEADER_BYTES 12U
#define PRIVATE_NAME "SYSTEM/PRVAUT"

struct private_entry {
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t user_id;
    uint32_t level;
};

static struct private_entry private_table[PRIVATE_MAX];
static struct private_entry private_next[PRIVATE_MAX];
static uint8_t private_buffer[PRIVATE_HEADER_BYTES + PRIVATE_MAX * PRIVATE_ENTRY_BYTES + 4U];

/*
 * The access user_id has to an object through private authorities: its own
 * grant (level 1 or 2) or the object's authorization list (an entry with
 * level 3 whose user ID field is the list ID), whichever is higher.
 */
static uint32_t private_level(const char *canonical, uint32_t user_id)
{
    uint32_t best = 0;
    for (uint32_t i = 0; i < private_count; ++i) {
        if (!same_name(private_table[i].name, canonical)) continue;
        uint32_t level = private_table[i].level == 3U
            ? autl_level(private_table[i].user_id, user_id)
            : private_table[i].user_id == user_id ? private_table[i].level : 0U;
        if (level > best) best = level;
    }
    return best;
}

static void private_copy(struct private_entry *to, const struct private_entry *from)
{
    for (uint32_t n = 0; n < OPEN400I_OBJECT_NAME_BYTES; ++n) to->name[n] = from->name[n];
    to->user_id = from->user_id;
    to->level = from->level;
}

/* Writes private_next[0..count) as the table, then makes it current. */
static int private_commit(uint32_t count)
{
    static const char name[] = PRIVATE_NAME;
    int result;
    if (count == 0) {
        result = object_store_delete_as(0U, name, sizeof(name) - 1U);
        if (result == -2) result = 0;
    } else {
        static const char magic[] = "O4PA0001";
        for (uint32_t i = 0; i < 8U; ++i) private_buffer[i] = (uint8_t)magic[i];
        put_be32(private_buffer + 8, count);
        for (uint32_t i = 0; i < count; ++i) {
            uint8_t *p = private_buffer + PRIVATE_HEADER_BYTES + i * PRIVATE_ENTRY_BYTES;
            for (uint32_t n = 0; n < OPEN400I_OBJECT_NAME_BYTES; ++n)
                p[n] = (uint8_t)private_next[i].name[n];
            put_be32(p + 32, private_next[i].user_id);
            put_be32(p + 36, private_next[i].level << 24);
        }
        uint32_t body = PRIVATE_HEADER_BYTES + count * PRIVATE_ENTRY_BYTES;
        put_be32(private_buffer + body, hash_bytes(2166136261U, private_buffer, body));
        result = put_internal(0U, 0U, name, sizeof(name) - 1U, private_buffer, body + 4U);
    }
    if (result != 0) return result;
    for (uint32_t i = 0; i < count; ++i) private_copy(&private_table[i], &private_next[i]);
    private_count = count;
    private_damaged = 0;
    return 0;
}

/*
 * Removes the entries for one object (canonical != 0) or one user ID;
 * writes the table only when something was removed.
 */
static int private_remove(const char *canonical, uint32_t user_id)
{
    uint32_t kept = 0;
    for (uint32_t i = 0; i < private_count; ++i) {
        int match = canonical != 0 ? same_name(private_table[i].name, canonical)
                                   : private_table[i].user_id == user_id &&
                                     private_table[i].level != 3U;
        if (!match) private_copy(&private_next[kept++], &private_table[i]);
    }
    return kept == private_count ? 0 : private_commit(kept);
}

/* Reads SYSTEM/PRVAUT after mount and drops entries for missing objects. */
static void private_load(void)
{
    static const char name[] = PRIVATE_NAME;
    private_count = 0;
    private_damaged = 0;
    int size = object_store_get_as(0U, name, sizeof(name) - 1U, private_buffer,
                                   sizeof(private_buffer));
    if (size == -2) return;
    static const char magic[] = "O4PA0001";
    int valid = size >= (int)(PRIVATE_HEADER_BYTES + 4U);
    for (uint32_t i = 0; valid && i < 8U; ++i)
        if (private_buffer[i] != (uint8_t)magic[i]) valid = 0;
    uint32_t count = valid ? get_be32(private_buffer + 8) : 0U;
    uint32_t body = PRIVATE_HEADER_BYTES + count * PRIVATE_ENTRY_BYTES;
    if (valid && (count == 0 || count > PRIVATE_MAX || (uint32_t)size != body + 4U ||
                  get_be32(private_buffer + body) !=
                      hash_bytes(2166136261U, private_buffer, body))) valid = 0;
    uint32_t kept = 0;
    for (uint32_t i = 0; valid && i < count; ++i) {
        const uint8_t *p = private_buffer + PRIVATE_HEADER_BYTES + i * PRIVATE_ENTRY_BYTES;
        struct private_entry *entry = &private_next[kept];
        for (uint32_t n = 0; n < OPEN400I_OBJECT_NAME_BYTES; ++n) entry->name[n] = (char)p[n];
        entry->user_id = get_be32(p + 32);
        entry->level = get_be32(p + 36) >> 24;
        if (entry->name[OPEN400I_OBJECT_NAME_BYTES - 1U] != '\0' ||
            entry->user_id == 0 || entry->user_id > UINT16_MAX ||
            entry->level < 1U || entry->level > 3U || (get_be32(p + 36) & 0xFFFFFFU) != 0U) {
            valid = 0;
            break;
        }
        /* Keep grants for live objects; list links also need their list. */
        if (find_entry(entry->name) >= 0 &&
            (entry->level != 3U || autl_damaged || autl_index_by_id(entry->user_id) >= 0))
            ++kept;
    }
    if (!valid) {
        private_damaged = 1;
        return;
    }
    for (uint32_t i = 0; i < kept; ++i) private_copy(&private_table[i], &private_next[i]);
    private_count = kept;
    /* Drop leftovers on disk too; if that fails they stay ignored in memory. */
    if (kept != count) (void)private_commit(kept);
}

/*
 * Kernel-only: sets profile user_id's private authority to one object, 1
 * (*USE), 2 (*CHANGE), or 0 (remove; -61 when there was none). The caller
 * checks that the actor may change the object's authority. -2 no such
 * object, -13 a SYSTEM/ object, -28 the table is full, -22 bad input.
 */
int object_store_set_private(const char *name, uint32_t name_length,
                             uint32_t user_id, uint32_t level)
{
    if (!store_usable()) return -5;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical) || user_id == 0 ||
        user_id > UINT16_MAX || level > 2U) return -22;
    if (is_kernel_name(canonical)) return -13;
    if (find_entry(canonical) < 0) return -2;
    uint32_t count = 0;
    int found = 0;
    for (uint32_t i = 0; i < private_count; ++i) {
        if (private_table[i].user_id == user_id && private_table[i].level != 3U &&
            same_name(private_table[i].name, canonical)) {
            found = 1;
            if (level == 0) continue;
            private_copy(&private_next[count], &private_table[i]);
            private_next[count++].level = level;
            continue;
        }
        private_copy(&private_next[count++], &private_table[i]);
    }
    if (level == 0 && !found) return -61;
    if (level != 0 && !found) {
        if (count >= PRIVATE_MAX) return -28;
        for (uint32_t n = 0; n < OPEN400I_OBJECT_NAME_BYTES; ++n)
            private_next[count].name[n] = canonical[n];
        private_next[count].user_id = user_id;
        private_next[count++].level = level;
    }
    return private_commit(count);
}

/*
 * Kernel-only: the index-th (from 0) private authority to one object, for
 * DSPOBJAUT. 0, or -2 past the last.
 */
int object_store_get_private(const char *name, uint32_t name_length, uint32_t index,
                             uint32_t *user_id, uint32_t *level)
{
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical)) return -22;
    for (uint32_t i = 0; i < private_count; ++i) {
        if (!same_name(private_table[i].name, canonical) ||
            private_table[i].level == 3U) continue;
        if (index-- != 0) continue;
        *user_id = private_table[i].user_id;
        *level = private_table[i].level;
        return 0;
    }
    return -2;
}


/* Kernel-only: entries in use and whether the table was found damaged. */
uint32_t object_store_private_count(int *damaged)
{
    *damaged = private_damaged;
    return private_count;
}

/*
 * Authorization lists (2026-12-06): a named list of profiles, each with
 * *USE (1) or *CHANGE (2). An object secured by a list gives every profile
 * on it that access. Kept in the kernel object SYSTEM/AUTL (absent when
 * there are no lists): "O4AL0001", next list ID (4), list count (4), then
 * per list a name (10, uppercase, blank-padded), two zero bytes, the list
 * ID (4), owner user ID (4), entry count (4), and AUTL_ENTRIES entries of
 * user ID (4) and level (4); then FNV-1a. The link from an object to its
 * list is a SYSTEM/PRVAUT entry with level 3 whose user ID field holds the
 * list ID (an older kernel treats such a table as damaged and grants no
 * private authority at all). A list that still secures objects cannot be
 * deleted. A damaged SYSTEM/AUTL is ignored: lists then grant nothing.
 */
#define AUTL_MAX 8U
#define AUTL_ENTRIES 16U
#define AUTL_BYTES (24U + AUTL_ENTRIES * 8U)
#define AUTL_HEADER_BYTES 16U
#define AUTL_NAME "SYSTEM/AUTL"
#define PRIVATE_LEVEL_LIST 3U

struct autl_list {
    char name[10];
    uint32_t id;
    uint32_t owner_id;
    uint32_t count;
    uint32_t users[AUTL_ENTRIES];
    uint32_t levels[AUTL_ENTRIES];
};

static struct autl_list autl_table[AUTL_MAX];
static struct autl_list autl_next[AUTL_MAX];
static uint32_t autl_next_id;
static uint8_t autl_buffer[AUTL_HEADER_BYTES + AUTL_MAX * AUTL_BYTES + 4U];

static void autl_copy(struct autl_list *to, const struct autl_list *from)
{
    for (uint32_t n = 0; n < 10U; ++n) to->name[n] = from->name[n];
    to->id = from->id;
    to->owner_id = from->owner_id;
    to->count = from->count;
    for (uint32_t i = 0; i < AUTL_ENTRIES; ++i) {
        to->users[i] = from->users[i];
        to->levels[i] = from->levels[i];
    }
}

static int autl_index_by_id(uint32_t id)
{
    for (uint32_t i = 0; i < autl_count; ++i)
        if (autl_table[i].id == id) return (int)i;
    return -1;
}

/* Level (0-2) that list `id` gives user_id. */
static uint32_t autl_level(uint32_t id, uint32_t user_id)
{
    int index = autl_index_by_id(id);
    if (index < 0) return 0;
    for (uint32_t i = 0; i < autl_table[index].count; ++i)
        if (autl_table[index].users[i] == user_id) return autl_table[index].levels[i];
    return 0;
}

/* Canonical list name (uppercase, blank-padded); 1 if valid. */
static int autl_canonical(const char *name, uint32_t length, char out[10])
{
    if (length == 0 || length > 10U || (name[0] >= '0' && name[0] <= '9')) return 0;
    for (uint32_t n = 0; n < 10U; ++n) {
        char c = n < length ? name[n] : ' ';
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (n < length && !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
            return 0;
        out[n] = c;
    }
    return 1;
}

static int autl_find(const char canonical[10])
{
    for (uint32_t i = 0; i < autl_count; ++i) {
        uint32_t n = 0;
        while (n < 10U && autl_table[i].name[n] == canonical[n]) ++n;
        if (n == 10U) return (int)i;
    }
    return -1;
}

/* Writes autl_next[0..count) and next_id, then makes them current. */
static int autl_commit(uint32_t count, uint32_t next_id)
{
    static const char name[] = AUTL_NAME;
    int result;
    if (count == 0) {
        result = object_store_delete_as(0U, name, sizeof(name) - 1U);
        if (result == -2) result = 0;
    } else {
        static const char magic[] = "O4AL0001";
        uint32_t body = AUTL_HEADER_BYTES + count * AUTL_BYTES;
        for (uint32_t i = 0; i < body; ++i) autl_buffer[i] = 0;
        for (uint32_t i = 0; i < 8U; ++i) autl_buffer[i] = (uint8_t)magic[i];
        put_be32(autl_buffer + 8, next_id);
        put_be32(autl_buffer + 12, count);
        for (uint32_t i = 0; i < count; ++i) {
            uint8_t *p = autl_buffer + AUTL_HEADER_BYTES + i * AUTL_BYTES;
            for (uint32_t n = 0; n < 10U; ++n) p[n] = (uint8_t)autl_next[i].name[n];
            put_be32(p + 12, autl_next[i].id);
            put_be32(p + 16, autl_next[i].owner_id);
            put_be32(p + 20, autl_next[i].count);
            for (uint32_t e = 0; e < autl_next[i].count; ++e) {
                put_be32(p + 24 + e * 8U, autl_next[i].users[e]);
                put_be32(p + 28 + e * 8U, autl_next[i].levels[e]);
            }
        }
        put_be32(autl_buffer + body, hash_bytes(2166136261U, autl_buffer, body));
        result = put_internal(0U, 0U, name, sizeof(name) - 1U, autl_buffer, body + 4U);
    }
    if (result != 0) return result;
    for (uint32_t i = 0; i < count; ++i) autl_copy(&autl_table[i], &autl_next[i]);
    autl_count = count;
    autl_next_id = next_id;
    autl_damaged = 0;
    return 0;
}

static void autl_load(void)
{
    static const char name[] = AUTL_NAME;
    autl_count = 0;
    autl_damaged = 0;
    autl_next_id = 1;
    int size = object_store_get_as(0U, name, sizeof(name) - 1U, autl_buffer,
                                   sizeof(autl_buffer));
    if (size == -2) return;
    static const char magic[] = "O4AL0001";
    int valid = size >= (int)(AUTL_HEADER_BYTES + 4U);
    for (uint32_t i = 0; valid && i < 8U; ++i)
        if (autl_buffer[i] != (uint8_t)magic[i]) valid = 0;
    uint32_t next_id = valid ? get_be32(autl_buffer + 8) : 0U;
    uint32_t count = valid ? get_be32(autl_buffer + 12) : 0U;
    uint32_t body = AUTL_HEADER_BYTES + count * AUTL_BYTES;
    if (valid && (count == 0 || count > AUTL_MAX || (uint32_t)size != body + 4U ||
                  next_id == 0 || next_id > UINT16_MAX + 1U ||
                  get_be32(autl_buffer + body) !=
                      hash_bytes(2166136261U, autl_buffer, body))) valid = 0;
    for (uint32_t i = 0; valid && i < count; ++i) {
        const uint8_t *p = autl_buffer + AUTL_HEADER_BYTES + i * AUTL_BYTES;
        struct autl_list *list = &autl_next[i];
        for (uint32_t n = 0; n < 10U; ++n) list->name[n] = (char)p[n];
        list->id = get_be32(p + 12);
        list->owner_id = get_be32(p + 16);
        list->count = get_be32(p + 20);
        char check[10];
        uint32_t used = 0;
        while (used < 10U && list->name[used] != ' ') ++used;
        if (!autl_canonical(list->name, used, check)) valid = 0;
        for (uint32_t n = 0; valid && n < 10U; ++n)
            if (check[n] != list->name[n]) valid = 0;
        if (list->id == 0 || list->id >= next_id || list->count > AUTL_ENTRIES ||
            list->owner_id == 0 || list->owner_id > UINT16_MAX || p[10] != 0 || p[11] != 0)
            valid = 0;
        for (uint32_t e = 0; valid && e < list->count; ++e) {
            list->users[e] = get_be32(p + 24 + e * 8U);
            list->levels[e] = get_be32(p + 28 + e * 8U);
            if (list->users[e] == 0 || list->users[e] > UINT16_MAX ||
                list->levels[e] < 1U || list->levels[e] > 2U) valid = 0;
        }
        for (uint32_t j = 0; valid && j < i; ++j)
            if (autl_next[j].id == list->id) valid = 0;
    }
    if (!valid) {
        autl_damaged = 1;
        return;
    }
    for (uint32_t i = 0; i < count; ++i) autl_copy(&autl_table[i], &autl_next[i]);
    autl_count = count;
    autl_next_id = next_id;
}

/* Copies the current lists to autl_next (to change one and commit). */
static void autl_stage(void)
{
    for (uint32_t i = 0; i < autl_count; ++i) autl_copy(&autl_next[i], &autl_table[i]);
}

/* Kernel-only: creates an empty list. -17 exists, -28 full, -22 bad name. */
int object_store_autl_create(const char *name, uint32_t length, uint32_t owner_id)
{
    if (!store_usable()) return -5;
    char canonical[10];
    if (!autl_canonical(name, length, canonical) || owner_id == 0 ||
        owner_id > UINT16_MAX) return -22;
    if (autl_find(canonical) >= 0) return -17;
    if (autl_count >= AUTL_MAX || autl_next_id > UINT16_MAX) return -28;
    if (autl_damaged) {
        /*
         * The damaged table is about to be replaced and list IDs restart:
         * drop every object's list link first, so no object can end up
         * secured by a new list that reuses an old ID.
         */
        uint32_t kept = 0;
        for (uint32_t i = 0; i < private_count; ++i)
            if (private_table[i].level != PRIVATE_LEVEL_LIST)
                private_copy(&private_next[kept++], &private_table[i]);
        if (kept != private_count) {
            int dropped = private_commit(kept);
            if (dropped != 0) return dropped;
        }
    }
    autl_stage();
    struct autl_list *list = &autl_next[autl_count];
    for (uint32_t n = 0; n < 10U; ++n) list->name[n] = canonical[n];
    list->id = autl_next_id;
    list->owner_id = owner_id;
    list->count = 0;
    return autl_commit(autl_count + 1U, autl_next_id + 1U);
}

/* Kernel-only: owner of a list, or -2. */
int object_store_autl_owner(const char *name, uint32_t length, uint32_t *owner_id)
{
    char canonical[10];
    if (!autl_canonical(name, length, canonical)) return -22;
    int index = autl_find(canonical);
    if (index < 0) return -2;
    *owner_id = autl_table[index].owner_id;
    return 0;
}

/* Kernel-only: deletes a list; -16 while it secures an object. */
int object_store_autl_delete(const char *name, uint32_t length)
{
    if (!store_usable()) return -5;
    char canonical[10];
    if (!autl_canonical(name, length, canonical)) return -22;
    int index = autl_find(canonical);
    if (index < 0) return -2;
    for (uint32_t i = 0; i < private_count; ++i)
        if (private_table[i].level == PRIVATE_LEVEL_LIST &&
            private_table[i].user_id == autl_table[index].id) return -16;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < autl_count; ++i)
        if (i != (uint32_t)index) autl_copy(&autl_next[kept++], &autl_table[i]);
    return autl_commit(kept, autl_next_id);
}

/*
 * Kernel-only: sets user_id's level on a list, 1 *USE, 2 *CHANGE, or 0 to
 * remove (-61 when absent). -28 when the list has AUTL_ENTRIES entries.
 */
int object_store_autl_set(const char *name, uint32_t length, uint32_t user_id,
                          uint32_t level)
{
    if (!store_usable()) return -5;
    char canonical[10];
    if (!autl_canonical(name, length, canonical) || user_id == 0 ||
        user_id > UINT16_MAX || level > 2U) return -22;
    int index = autl_find(canonical);
    if (index < 0) return -2;
    autl_stage();
    struct autl_list *list = &autl_next[index];
    uint32_t at = list->count;
    for (uint32_t i = 0; i < list->count; ++i)
        if (list->users[i] == user_id) at = i;
    if (at == list->count) {
        if (level == 0) return -61;
        if (list->count >= AUTL_ENTRIES) return -28;
        list->users[list->count] = user_id;
        list->levels[list->count++] = level;
    } else if (level == 0) {
        for (uint32_t i = at; i + 1U < list->count; ++i) {
            list->users[i] = list->users[i + 1U];
            list->levels[i] = list->levels[i + 1U];
        }
        --list->count;
    } else {
        list->levels[at] = level;
    }
    return autl_commit(autl_count, autl_next_id);
}

/*
 * Kernel-only: the index-th list (from 0): name (10, blank-padded), owner,
 * and entry count; -2 past the last. Entries come from
 * object_store_autl_entry.
 */
int object_store_autl_get(uint32_t index, const char **name, uint32_t *owner_id,
                          uint32_t *count)
{
    if (index >= autl_count) return -2;
    *name = autl_table[index].name;
    *owner_id = autl_table[index].owner_id;
    *count = autl_table[index].count;
    return 0;
}

int object_store_autl_entry(uint32_t index, uint32_t entry, uint32_t *user_id,
                            uint32_t *level)
{
    if (index >= autl_count || entry >= autl_table[index].count) return -2;
    *user_id = autl_table[index].users[entry];
    *level = autl_table[index].levels[entry];
    return 0;
}

/* Index of a list by name (for DSPAUTL), or -2. */
int object_store_autl_index(const char *name, uint32_t length)
{
    char canonical[10];
    if (!autl_canonical(name, length, canonical)) return -22;
    int index = autl_find(canonical);
    return index < 0 ? -2 : index;
}

/*
 * Kernel-only: secures an object with a list (list != 0) or removes its
 * list (list_length 0; -61 when it had none). An object has at most one
 * list; securing replaces the old one.
 */
int object_store_set_autl(const char *object, uint32_t object_length,
                          const char *list, uint32_t list_length)
{
    if (!store_usable()) return -5;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(object, object_length, canonical)) return -22;
    if (is_kernel_name(canonical)) return -13;
    if (find_entry(canonical) < 0) return -2;
    uint32_t id = 0;
    if (list_length != 0) {
        char list_name[10];
        if (!autl_canonical(list, list_length, list_name)) return -22;
        int index = autl_find(list_name);
        if (index < 0) return -2;
        id = autl_table[index].id;
    }
    uint32_t count = 0;
    int found = 0;
    for (uint32_t i = 0; i < private_count; ++i) {
        if (private_table[i].level == PRIVATE_LEVEL_LIST &&
            same_name(private_table[i].name, canonical)) {
            found = 1;
            continue;
        }
        private_copy(&private_next[count++], &private_table[i]);
    }
    if (id == 0 && !found) return -61;
    if (id != 0) {
        if (count >= PRIVATE_MAX) return -28;
        for (uint32_t n = 0; n < OPEN400I_OBJECT_NAME_BYTES; ++n)
            private_next[count].name[n] = canonical[n];
        private_next[count].user_id = id;
        private_next[count++].level = PRIVATE_LEVEL_LIST;
    }
    return private_commit(count);
}

/* Kernel-only: the list securing an object (10-byte name) or -2. */
int object_store_get_autl(const char *object, uint32_t object_length, const char **list)
{
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(object, object_length, canonical)) return -22;
    for (uint32_t i = 0; i < private_count; ++i) {
        if (private_table[i].level != PRIVATE_LEVEL_LIST ||
            !same_name(private_table[i].name, canonical)) continue;
        int index = autl_index_by_id(private_table[i].user_id);
        if (index < 0) return -2;
        *list = autl_table[index].name;
        return 0;
    }
    return -2;
}

/* Kernel-only: lists and whether SYSTEM/AUTL was found damaged. */
uint32_t object_store_autl_count(int *damaged)
{
    *damaged = autl_damaged;
    return autl_count;
}

int object_store_put_as(uint32_t user_id, const char *name,
                        uint32_t name_length, const void *data,
                        uint32_t data_length)
{
    return put_internal(user_id, user_id, name, name_length, data, data_length);
}

/*
 * Kernel-only put that names the owner of a newly created object. The kernel
 * writes per-profile bookkeeping this way: the object is attributed to the
 * profile (so DLTUSRPRF can find it) even though programs cannot reach it.
 */
int object_store_put_owned(uint32_t owner_id, const char *name,
                           uint32_t name_length, const void *data,
                           uint32_t data_length)
{
    if (owner_id == 0 || owner_id > UINT16_MAX) return -22;
    return put_internal(0U, owner_id, name, name_length, data, data_length);
}

static int put_internal(uint32_t user_id, uint32_t new_owner_id,
                        const char *name, uint32_t name_length,
                        const void *data, uint32_t data_length)
{
    if (!store_usable()) return -5;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical) ||
        (data_length != 0 && data == 0)) return -22;
    if (data_length > OPEN400I_OBJECT_LARGE_MAX_BYTES) return -7;
    if (user_id != 0U && is_kernel_name(canonical)) return -13;
    int entry = find_entry(canonical);
    if (entry >= 0 && user_id != 0U &&
        object_index[entry].owner_id != user_id &&
        private_level(canonical, user_id) < 2U &&
        !((object_index[entry].authority_flags & OBJECT_AUTH_GROUP_CHANGE) != 0U &&
          active_job_group_id != 0U &&
          object_index[entry].group_id == active_job_group_id)) return -13;
    if (entry < 0 && free_entry() < 0) return -28;
    if (entry < 0 && !is_kernel_name(canonical)) {
        /* A new object never inherits grants left behind for its name. */
        int removed = private_remove(canonical, 0U);
        if (removed != 0) return removed;
    }
    uint32_t owner_id = entry >= 0 ? object_index[entry].owner_id : new_owner_id;
    uint32_t group_id = entry >= 0 ? object_index[entry].group_id
                                   : active_job_group_id;
    uint8_t authority_flags = entry >= 0
        ? object_index[entry].authority_flags : 0U;
    if (data_length > OBJECT_PART_BYTES || part_count(canonical) > 1U)
        return put_parts(canonical, name_length, (const uint8_t *)data, data_length, 0,
                         owner_id, group_id, authority_flags);
    int result = append_record(OBJECT_RECORD_PUT, canonical, name_length,
                               data, data_length, owner_id, group_id,
                               authority_flags);
    if (result != -28) return result;
    result = compact_store();
    if (result != 0) return result;
    return append_record(OBJECT_RECORD_PUT, canonical, name_length,
                         data, data_length, owner_id, group_id, authority_flags);
}

int object_store_get_as(uint32_t user_id, const char *name,
                        uint32_t name_length, void *data, uint32_t capacity)
{
    if (!store_usable()) return -5;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical))
        return -22;
    if (user_id != 0U && is_kernel_name(canonical)) return -13;
    int entry = find_entry(canonical);
    if (entry < 0) return -2;
    if (user_id != 0U && object_index[entry].owner_id != user_id &&
        (object_index[entry].authority_flags & OBJECT_AUTH_PUBLIC_READ) == 0U &&
        private_level(canonical, user_id) == 0U &&
        !((object_index[entry].authority_flags & OBJECT_AUTH_GROUP_READ) != 0U &&
          active_job_group_id != 0U &&
          object_index[entry].group_id == active_job_group_id)) return -13;
    uint32_t size = total_size((uint32_t)entry);
    if (size > capacity || (size != 0 && data == 0)) return -28;
    if (!read_value(object_index[entry].data_lba, object_index[entry].size, (uint8_t *)data)) {
        store_failed = 1;
        return -5;
    }
    uint32_t done = object_index[entry].size;
    uint32_t parts = part_count(canonical);
    for (uint32_t part = 2; part <= parts; ++part) {
        int piece = find_part(canonical, part);
        if (!read_value(object_index[piece].data_lba, object_index[piece].size,
                        (uint8_t *)data + done)) {
            store_failed = 1;
            return -5;
        }
        done += object_index[piece].size;
    }
    return (int)size;
}

int object_store_delete_as(uint32_t user_id, const char *name,
                           uint32_t name_length)
{
    if (!store_usable()) return -5;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical)) return -22;
    if (user_id != 0U && is_kernel_name(canonical)) return -13;
    int entry = find_entry(canonical);
    if (entry < 0) return -2;
    if (user_id != 0U && object_index[entry].owner_id != user_id) return -13;
    /* Grants go first: an interruption then loses a grant, not leaks one. */
    if (!is_kernel_name(canonical)) {
        int removed = private_remove(canonical, 0U);
        if (removed != 0) return removed;
        entry = find_entry(canonical); /* the table write may have compacted */
        if (entry < 0) return -2;
    }
    uint32_t owner_id = object_index[entry].owner_id;
    uint32_t group_id = object_index[entry].group_id;
    if (part_count(canonical) > 1U)
        return put_parts(canonical, name_length, 0, 0, 1, owner_id, group_id, 0U);
    int result = append_record(OBJECT_RECORD_DELETE, canonical, name_length,
                               0, 0, owner_id, group_id, 0U);
    if (result != -28) return result;
    result = compact_store();
    if (result != 0) return result;
    return append_record(OBJECT_RECORD_DELETE, canonical, name_length,
                         0, 0, owner_id, group_id, 0U);
}

static int set_authority_as(uint32_t user_id, const char *name,
                            uint32_t name_length, uint8_t authority,
                            int enabled)
{
    if (!store_usable()) return -5;
    if (enabled != 0 && enabled != 1) return -22;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical)) return -22;
    if (user_id != 0U && is_kernel_name(canonical)) return -13;
    int entry = find_entry(canonical);
    if (entry < 0) return -2;
    if (user_id != 0U && object_index[entry].owner_id != user_id) return -13;

    /* Only the object's own record is rewritten; its parts (if any) keep
     * theirs, since authority is checked on the object alone. */
    uint32_t size = object_index[entry].size;
    if (!read_value(object_index[entry].data_lba, size, rewrite_value)) {
        store_failed = 1;
        return -5;
    }
    uint8_t flags = object_index[entry].authority_flags;
    if (enabled) flags |= authority;
    else flags &= (uint8_t)~authority;
    uint32_t owner_id = object_index[entry].owner_id;
    uint32_t group_id = object_index[entry].group_id;

    int result = append_record(OBJECT_RECORD_PUT, canonical, name_length,
                               rewrite_value, size, owner_id, group_id, flags);
    if (result != -28) return result;
    result = compact_store();
    if (result != 0) return result;
    return append_record(OBJECT_RECORD_PUT, canonical, name_length,
                         rewrite_value, size, owner_id, group_id, flags);
}

int object_store_set_public_read_as(uint32_t user_id, const char *name,
                                    uint32_t name_length, int enabled)
{
    return set_authority_as(user_id, name, name_length,
                            OBJECT_AUTH_PUBLIC_READ, enabled);
}

int object_store_set_group_read_as(uint32_t user_id, const char *name,
                                   uint32_t name_length, int enabled)
{
    return set_authority_as(user_id, name, name_length,
                            OBJECT_AUTH_GROUP_READ, enabled);
}

/*
 * Group change: setting it also grants group read; clearing group read (with
 * object_store_set_group_read_as) leaves change set, so callers clear both.
 */
int object_store_set_group_change_as(uint32_t user_id, const char *name,
                                     uint32_t name_length, int enabled)
{
    if (enabled) {
        int result = set_authority_as(user_id, name, name_length,
                                      OBJECT_AUTH_GROUP_READ, 1);
        if (result != 0) return result;
    }
    return set_authority_as(user_id, name, name_length,
                            OBJECT_AUTH_GROUP_CHANGE, enabled);
}

/*
 * Kernel-only metadata query for DSPOBJAUT: owner, group, and authority
 * flags (1 public read, 2 group read, 4 group change).
 */
int object_store_get_authority(const char *name, uint32_t name_length,
                               uint32_t *owner_id, uint32_t *group_id,
                               uint32_t *flags)
{
    if (!store_usable()) return -5;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical)) return -22;
    int entry = find_entry(canonical);
    if (entry < 0) return -2;
    *owner_id = object_index[entry].owner_id;
    *group_id = object_index[entry].group_id;
    *flags = object_index[entry].authority_flags;
    return 0;
}

int object_store_list_as(uint32_t user_id, void *buffer, uint32_t capacity)
{
    if (!store_usable()) return -5;
    if (capacity != 0 && buffer == 0) return -22;
    uint32_t active = 0;
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i)
        if (object_index[i].active && !is_part_name(object_index[i].name) &&
            (user_id == 0U || !is_kernel_name(object_index[i].name)) &&
            (user_id == 0U || object_index[i].owner_id == user_id ||
             (object_index[i].authority_flags & OBJECT_AUTH_PUBLIC_READ) != 0U ||
             private_level(object_index[i].name, user_id) != 0U ||
             ((object_index[i].authority_flags & OBJECT_AUTH_GROUP_READ) != 0U &&
              active_job_group_id != 0U &&
              object_index[i].group_id == active_job_group_id)))
            ++active;
    if (active > capacity / OPEN400I_OBJECT_LIST_ENTRY_BYTES) return -28;
    uint8_t *output = (uint8_t *)buffer;
    uint32_t output_index = 0;
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i) {
        if (!object_index[i].active || is_part_name(object_index[i].name) ||
            (user_id != 0U && is_kernel_name(object_index[i].name)) ||
            (user_id != 0U && object_index[i].owner_id != user_id &&
             (object_index[i].authority_flags & OBJECT_AUTH_PUBLIC_READ) == 0U &&
             private_level(object_index[i].name, user_id) == 0U &&
             !((object_index[i].authority_flags & OBJECT_AUTH_GROUP_READ) != 0U &&
               active_job_group_id != 0U &&
               object_index[i].group_id == active_job_group_id)))
            continue;
        uint32_t offset = output_index * OPEN400I_OBJECT_LIST_ENTRY_BYTES;
        for (uint32_t n = 0; n < OPEN400I_OBJECT_NAME_BYTES; ++n)
            output[offset + n] = (uint8_t)object_index[i].name[n];
        put_be32(output + offset + 32U, total_size(i));
        put_be32(output + offset + 36U, 0);
        ++output_index;
    }
    return (int)active;
}

/* Kernel-internal compatibility helpers retain administrative access. */
int object_store_put(const char *name, uint32_t name_length,
                     const void *data, uint32_t data_length)
{
    return object_store_put_as(0U, name, name_length, data, data_length);
}

int object_store_get(const char *name, uint32_t name_length,
                     void *data, uint32_t capacity)
{
    return object_store_get_as(0U, name, name_length, data, capacity);
}

int object_store_delete(const char *name, uint32_t name_length)
{
    return object_store_delete_as(0U, name, name_length);
}

int object_store_list(void *buffer, uint32_t capacity)
{
    return object_store_list_as(0U, buffer, capacity);
}

/* Counts live objects owned by one profile; DLTUSRPRF reports what it orphans. */
/*
 * Kernel-only usage figures for DSPSYSSTS: live objects and the table size,
 * sectors used in the active log bank and its size, and which bank.
 */
int object_store_usage(uint32_t *objects, uint32_t *object_capacity,
                       uint32_t *log_used, uint32_t *log_capacity,
                       uint32_t *bank)
{
    if (!store_usable()) return -5;
    uint32_t count = 0;
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i)
        if (object_index[i].active) ++count;
    *objects = count;
    *object_capacity = OBJECT_MAX_COUNT;
    *log_used = log_next_lba - bank_first_lba;
    *log_capacity = bank_end_lba - bank_first_lba;
    *bank = active_bank;
    return 0;
}

int object_store_count_owned(uint32_t owner_id)
{
    if (!store_usable()) return -5;
    int count = 0;
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i)
        if (object_index[i].active && object_index[i].owner_id == owner_id)
            ++count;
    return count;
}

/* Kernel-only metadata query: reports the owning user ID of one object. */
int object_store_get_owner(const char *name, uint32_t name_length,
                           uint32_t *owner_id)
{
    if (!store_usable()) return -5;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (owner_id == 0 || !canonical_name(name, name_length, canonical)) return -22;
    int entry = find_entry(canonical);
    if (entry < 0) return -2;
    *owner_id = object_index[entry].owner_id;
    return 0;
}

/*
 * Kernel-only ownership transfer. Writes one PUT record carrying the new owner
 * (group and read flags unchanged), so the change is atomic: replay sees either
 * the old record or the new one. When replacement is non-null it becomes the
 * value in the same record; library markers use this because their value
 * embeds the owner ID and must change together with the owner field.
 */
int object_store_reassign(const char *name, uint32_t name_length,
                          uint32_t new_owner_id, const void *replacement,
                          uint32_t replacement_length)
{
    if (!store_usable()) return -5;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical) || new_owner_id == 0 ||
        new_owner_id > UINT16_MAX) return -22;
    if (replacement_length > OPEN400I_OBJECT_MAX_BYTES) return -7;
    int entry = find_entry(canonical);
    if (entry < 0) return -2;
    uint32_t size = replacement_length;
    if (replacement != 0) {
        const uint8_t *source = (const uint8_t *)replacement;
        for (uint32_t i = 0; i < size; ++i) rewrite_value[i] = source[i];
    } else {
        /* The object's own record only; parts stay as they are. */
        size = object_index[entry].size;
        if (!read_value(object_index[entry].data_lba, size, rewrite_value)) {
            store_failed = 1;
            return -5;
        }
    }
    uint32_t group_id = object_index[entry].group_id;
    uint8_t flags = object_index[entry].authority_flags;
    int result = append_record(OBJECT_RECORD_PUT, canonical, name_length,
                               rewrite_value, size, new_owner_id, group_id, flags);
    if (result != -28) return result;
    result = compact_store();
    if (result != 0) return result;
    return append_record(OBJECT_RECORD_PUT, canonical, name_length,
                         rewrite_value, size, new_owner_id, group_id, flags);
}

/*
 * Kernel-only: removes a deleted profile's private authorities and its
 * entries on authorization lists.
 */
int object_store_revoke_user(uint32_t user_id)
{
    if (!store_usable()) return -5;
    int result = private_remove(0, user_id);
    if (result != 0) return result;
    int changed = 0;
    for (uint32_t i = 0; i < autl_count; ++i) {
        autl_copy(&autl_next[i], &autl_table[i]);
        struct autl_list *list = &autl_next[i];
        uint32_t kept = 0;
        for (uint32_t e = 0; e < list->count; ++e) {
            if (list->users[e] == user_id) { changed = 1; continue; }
            list->users[kept] = list->users[e];
            list->levels[kept++] = list->levels[e];
        }
        list->count = kept;
    }
    return changed ? autl_commit(autl_count, autl_next_id) : 0;
}
