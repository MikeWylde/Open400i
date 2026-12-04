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
#define OBJECT_MAX_COUNT 32U
#define OBJECT_MAX_RECORDS 1024U
#define OBJECT_RECORD_PUT 1U
#define OBJECT_RECORD_DELETE 2U
#define OBJECT_AUTH_PUBLIC_READ 1U
#define OBJECT_AUTH_GROUP_READ 2U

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
static uint32_t log_next_lba;
static uint32_t bank_first_lba;
static uint32_t bank_end_lba;
static uint32_t records_seen;
static uint64_t latest_sequence;
static uint64_t selector_generation;
static uint32_t selector_slot;
static uint32_t active_bank;
static int bank_has_stale_tail;
static int store_ready;
static int store_failed;
static uint32_t active_job_group_id;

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

static uint32_t bank_first(uint32_t bank)
{
    return bank == 0 ? OBJECT_BANK0_FIRST : OBJECT_BANK1_FIRST;
}

static int selector_read(uint32_t slot, uint64_t *generation, uint32_t *bank,
                         uint8_t *flags, int *nonempty)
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
        header_copy[19] != 1 || hash_bytes(2166136261U, header_copy, SECTOR_BYTES) != checksum)
        return 0;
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
    sector[19] = 1U;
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
    object_index[index].authority_flags = authority_flags;
    object_index[index].active = 1;
}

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

    uint64_t generations[2] = {0, 0};
    uint32_t banks[2] = {0, 0};
    uint8_t flags[2] = {0, 0};
    int nonempty[2] = {0, 0};
    int valid[2];
    valid[0] = selector_read(0, &generations[0], &banks[0], &flags[0], &nonempty[0]);
    valid[1] = selector_read(1, &generations[1], &banks[1], &flags[1], &nonempty[1]);
    if (valid[0] < 0 || valid[1] < 0) return -1;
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
             (header_copy[10] & ~(OBJECT_AUTH_PUBLIC_READ | OBJECT_AUTH_GROUP_READ)) != 0U) ||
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
        char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
        if (!canonical_name(name, name_length, canonical) || !same_name(name, canonical)) {
            recovered_tail = 1;
            break;
        }

        /* Recompute over the header with its hash field cleared, then sectors. */
        for (uint32_t i = 24; i < 28; ++i) header_copy[i] = 0;
        uint32_t hash = hash_bytes(2166136261U, header_copy, SECTOR_BYTES);
        uint32_t data_lba = cursor + 1U;
        for (uint32_t block = 0; block < data_sectors; ++block) {
            if (!read_sector(data_lba + block)) return -1;
            hash = hash_bytes(hash, sector, SECTOR_BYTES);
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

        apply_record(operation, name, data_length, data_lba, sequence, owner_id,
                     group_id, authority_flags);
        latest_sequence = sequence;
        ++records_seen;
        cursor = commit_lba + 1U;
    }
    log_next_lba = cursor;
    store_ready = 1;
    return recovered_tail ? 1 : 0;
}

void object_store_set_job_group(uint32_t group_id)
{
    active_job_group_id = group_id;
}

static int append_record(uint8_t operation, const char *name, uint32_t name_length,
                         const void *data, uint32_t data_length,
                         uint32_t owner_id, uint32_t group_id,
                         uint8_t authority_flags)
{
    if (!store_ready || store_failed) return -5;
    if (owner_id > UINT16_MAX || group_id > UINT16_MAX) return -22;
    if (records_seen >= OBJECT_MAX_RECORDS) return -28;
    uint32_t data_sectors = (data_length + SECTOR_BYTES - 1U) / SECTOR_BYTES;
    uint32_t needed = data_sectors + 2U;
    if (log_next_lba > bank_end_lba || needed > bank_end_lba - log_next_lba)
        return -28;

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
    for (uint32_t block = 0; block < data_sectors; ++block) {
        for (uint32_t i = 0; i < SECTOR_BYTES; ++i) {
            uint8_t value = copied < data_length ? source[copied] : 0;
            sector[i] = value;
            if (copied < data_length) ++copied;
        }
        hash = hash_bytes(hash, sector, SECTOR_BYTES);
        if (!write_sector(data_lba + block)) {
            store_failed = 1;
            return -5;
        }
    }

    for (uint32_t i = 0; i < SECTOR_BYTES; ++i) sector[i] = header_copy[i];
    put_be32(sector + 24, hash);
    if (!write_sector(log_next_lba)) {
        store_failed = 1;
        return -5;
    }

    /* A reused bank may have stale records behind the new tail. Persist a
     * blank end marker before the commit so replay cannot consume that tail. */
    if (bank_has_stale_tail && commit_lba + 1U < bank_end_lba) {
        for (uint32_t i = 0; i < SECTOR_BYTES; ++i) sector[i] = 0;
        if (!write_sector(commit_lba + 1U)) {
            store_failed = 1;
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
        return -5;
    }

    apply_record(operation, name, data_length, data_lba, sequence, owner_id,
                 group_id, authority_flags);
    latest_sequence = sequence;
    ++records_seen;
    log_next_lba = commit_lba + 1U;
    return 0;
}

/* Rewrite only live values into the inactive bank, then switch its selector.
 * Both selector sectors point at the old bank before it remains untouched;
 * only after the new bank is complete is a newer selector written. */
static int compact_store(void)
{
    if (!store_ready || store_failed) return -5;
    if (selector_generation > UINT64_MAX - 2U) return -28;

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
        uint32_t copied = 0;
        uint32_t data_sectors = (entry->size + SECTOR_BYTES - 1U) / SECTOR_BYTES;
        for (uint32_t block = 0; block < data_sectors; ++block) {
            if (!read_sector(entry->data_lba + block)) {
                store_failed = 1;
                store_ready = 0;
                return -5;
            }
            uint32_t count = entry->size - copied;
            if (count > SECTOR_BYTES) count = SECTOR_BYTES;
            for (uint32_t n = 0; n < count; ++n)
                compact_value[copied + n] = sector[n];
            copied += count;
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

int object_store_put_as(uint32_t user_id, const char *name,
                        uint32_t name_length, const void *data,
                        uint32_t data_length)
{
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical) ||
        (data_length != 0 && data == 0)) return -22;
    if (data_length > OPEN400I_OBJECT_MAX_BYTES) return -7;
    int entry = find_entry(canonical);
    if (entry >= 0 && user_id != 0U &&
        object_index[entry].owner_id != user_id) return -13;
    if (entry < 0 && free_entry() < 0) return -28;
    uint32_t owner_id = entry >= 0 ? object_index[entry].owner_id : user_id;
    uint32_t group_id = entry >= 0 ? object_index[entry].group_id
                                   : active_job_group_id;
    uint8_t authority_flags = entry >= 0
        ? object_index[entry].authority_flags : 0U;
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
    if (!store_ready || store_failed) return -5;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical))
        return -22;
    int entry = find_entry(canonical);
    if (entry < 0) return -2;
    if (user_id != 0U && object_index[entry].owner_id != user_id &&
        (object_index[entry].authority_flags & OBJECT_AUTH_PUBLIC_READ) == 0U &&
        !((object_index[entry].authority_flags & OBJECT_AUTH_GROUP_READ) != 0U &&
          active_job_group_id != 0U &&
          object_index[entry].group_id == active_job_group_id)) return -13;
    uint32_t size = object_index[entry].size;
    if (size > capacity || (size != 0 && data == 0)) return -28;
    uint32_t blocks = (size + SECTOR_BYTES - 1U) / SECTOR_BYTES;
    uint8_t *destination = (uint8_t *)data;
    uint32_t copied = 0;
    for (uint32_t block = 0; block < blocks; ++block) {
        if (!read_sector(object_index[entry].data_lba + block)) {
            store_failed = 1;
            return -5;
        }
        uint32_t count = size - copied;
        if (count > SECTOR_BYTES) count = SECTOR_BYTES;
        for (uint32_t i = 0; i < count; ++i) destination[copied + i] = sector[i];
        copied += count;
    }
    return (int)size;
}

int object_store_delete_as(uint32_t user_id, const char *name,
                           uint32_t name_length)
{
    if (!store_ready || store_failed) return -5;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical)) return -22;
    int entry = find_entry(canonical);
    if (entry < 0) return -2;
    if (user_id != 0U && object_index[entry].owner_id != user_id) return -13;
    uint32_t owner_id = object_index[entry].owner_id;
    uint32_t group_id = object_index[entry].group_id;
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
    if (!store_ready || store_failed) return -5;
    if (enabled != 0 && enabled != 1) return -22;
    char canonical[OPEN400I_OBJECT_NAME_BYTES] = {0};
    if (!canonical_name(name, name_length, canonical)) return -22;
    int entry = find_entry(canonical);
    if (entry < 0) return -2;
    if (user_id != 0U && object_index[entry].owner_id != user_id) return -13;

    uint32_t size = object_index[entry].size;
    int read_result = object_store_get_as(user_id, canonical, name_length,
                                          compact_value, sizeof(compact_value));
    if (read_result < 0) return read_result;
    uint8_t flags = object_index[entry].authority_flags;
    if (enabled) flags |= authority;
    else flags &= (uint8_t)~authority;
    uint32_t owner_id = object_index[entry].owner_id;
    uint32_t group_id = object_index[entry].group_id;

    int result = append_record(OBJECT_RECORD_PUT, canonical, name_length,
                               compact_value, size, owner_id, group_id, flags);
    if (result != -28) return result;
    result = compact_store();
    if (result != 0) return result;
    return append_record(OBJECT_RECORD_PUT, canonical, name_length,
                         compact_value, size, owner_id, group_id, flags);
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

int object_store_list_as(uint32_t user_id, void *buffer, uint32_t capacity)
{
    if (!store_ready || store_failed) return -5;
    if (capacity != 0 && buffer == 0) return -22;
    uint32_t active = 0;
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i)
        if (object_index[i].active &&
            (user_id == 0U || object_index[i].owner_id == user_id ||
             (object_index[i].authority_flags & OBJECT_AUTH_PUBLIC_READ) != 0U ||
             ((object_index[i].authority_flags & OBJECT_AUTH_GROUP_READ) != 0U &&
              active_job_group_id != 0U &&
              object_index[i].group_id == active_job_group_id)))
            ++active;
    if (active > capacity / OPEN400I_OBJECT_LIST_ENTRY_BYTES) return -28;
    uint8_t *output = (uint8_t *)buffer;
    uint32_t output_index = 0;
    for (uint32_t i = 0; i < OBJECT_MAX_COUNT; ++i) {
        if (!object_index[i].active ||
            (user_id != 0U && object_index[i].owner_id != user_id &&
             (object_index[i].authority_flags & OBJECT_AUTH_PUBLIC_READ) == 0U &&
             !((object_index[i].authority_flags & OBJECT_AUTH_GROUP_READ) != 0U &&
               active_job_group_id != 0U &&
               object_index[i].group_id == active_job_group_id)))
            continue;
        uint32_t offset = output_index * OPEN400I_OBJECT_LIST_ENTRY_BYTES;
        for (uint32_t n = 0; n < OPEN400I_OBJECT_NAME_BYTES; ++n)
            output[offset + n] = (uint8_t)object_index[i].name[n];
        put_be32(output + offset + 32U, object_index[i].size);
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
