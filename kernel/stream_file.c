/*
 * Open400i stream files (2026-12-06).
 *
 * Objects hold at most 128 KiB, which is too small for C source files with
 * their headers and for the programs the in-system C compiler writes. Stream
 * files are plain byte files of up to STREAM_FILE_MAX_BYTES (32 MiB) under a name
 * such as "hello.c" or "src/demo.c", kept in their own disk area after the
 * object banks:
 *
 *   LBA 24576 + 0   directory copy A (32 sectors)
 *   LBA 24576 + 32  directory copy B (32 sectors)
 *   LBA 24576 + 64  file data, one contiguous extent per file, to the end
 *                   of the disk (64 MiB, or 256 MiB since 2026-12-07)
 *
 * A directory copy is a 128-byte header (magic O4SF0001, sequence, entry
 * count, checksum) and up to STREAM_FILE_MAX_COUNT entries of 128 bytes.
 * Writing a file puts its bytes in a free extent first, then writes the
 * changed directory to the copy that is not current, with the next sequence
 * number. Mounting takes the valid copy with the higher sequence, so a crash
 * leaves either the old file or the new one, never a mix. A disk smaller than
 * 64 MiB (an older one) has no stream-file area: mounting reports it and the
 * calls answer -19 (no device).
 *
 * Authority: a file belongs to the profile that wrote it. Only its owner may
 * read, replace or delete it. Files owned by 0 (seeded by the host tools,
 * such as samples) may be read by everyone and changed by nobody.
 */
#include "open400i.h"
#include "open400i_abi.h"

#define SF_SECTOR 512U
#define SF_FIRST_LBA 24576U
#define SF_DIR_SECTORS 32U
#define SF_DIR_BYTES (SF_DIR_SECTORS * SF_SECTOR)
#define SF_DATA_FIRST_LBA (SF_FIRST_LBA + 2U * SF_DIR_SECTORS)
/* The area ends at the disk's end: 64 or 256 MiB (found when mounting). */
static uint32_t sf_end_lba = OPEN400I_SMALL_DISK_SECTORS;
#define SF_END_LBA sf_end_lba
#define SF_HEADER_BYTES 128U
#define SF_ENTRY_BYTES 128U
/* 8 sectors per disk command: always within the queue depth vscsi has. */
#define SF_CHUNK_SECTORS 8U

static const uint8_t sf_magic[8] = {'O', '4', 'S', 'F', '0', '0', '0', '1'};

struct sf_entry {
    char name[STREAM_FILE_NAME_BYTES];
    uint32_t size;
    uint32_t lba;
    uint32_t owner;
    uint64_t sequence; /* directory sequence of its last write */
};

static struct sf_entry sf_files[STREAM_FILE_MAX_COUNT];

/* Entry copy without struct assignment (the kernel has no memcpy). */
static void sf_copy(struct sf_entry *to, const struct sf_entry *from)
{
    volatile uint8_t *d = (volatile uint8_t *)to;
    const volatile uint8_t *s = (const volatile uint8_t *)from;
    for (uint32_t i = 0; i < sizeof(*to); ++i) d[i] = s[i];
}
static uint32_t sf_count;
static uint64_t sf_sequence;
static int sf_mounted;
static uint8_t sf_dir[SF_DIR_BYTES];
static uint8_t sf_bounce[SF_CHUNK_SECTORS * SF_SECTOR];

static uint32_t sf_get32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint64_t sf_get64(const uint8_t *p)
{
    return ((uint64_t)sf_get32(p) << 32) | sf_get32(p + 4);
}

static void sf_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void sf_put64(uint8_t *p, uint64_t v)
{
    sf_put32(p, (uint32_t)(v >> 32));
    sf_put32(p + 4, (uint32_t)v);
}

/* FNV-1a over the directory with the checksum field read as zero. */
static uint32_t sf_checksum(const uint8_t *dir)
{
    uint32_t hash = 2166136261U;
    for (uint32_t i = 0; i < SF_DIR_BYTES; ++i) {
        uint8_t byte = (i >= 20U && i < 24U) ? 0U : dir[i];
        hash = (hash ^ byte) * 16777619U;
    }
    return hash;
}

static uint32_t sf_sectors(uint32_t size)
{
    return (size + SF_SECTOR - 1U) / SF_SECTOR;
}

/* Names: 1-63 of A-Z a-z 0-9 . _ - /, not starting or ending with '/',
 * with no empty, "." or ".." parts. */
int stream_file_name_valid(const char *name, uint32_t length)
{
    if (length == 0 || length >= STREAM_FILE_NAME_BYTES) return 0;
    if (name[0] == '/' || name[length - 1U] == '/') return 0;
    uint32_t part_start = 0;
    for (uint32_t i = 0; i <= length; ++i) {
        char c = i < length ? name[i] : '/';
        if (c == '/') {
            uint32_t part = i - part_start;
            if (part == 0) return 0;
            if (part == 1 && name[part_start] == '.') return 0;
            if (part == 2 && name[part_start] == '.' && name[part_start + 1U] == '.') return 0;
            part_start = i + 1U;
            continue;
        }
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

static int sf_find(const char *name, uint32_t length)
{
    for (uint32_t i = 0; i < sf_count; ++i) {
        uint32_t n = 0;
        while (n < length && sf_files[i].name[n] == name[n]) ++n;
        if (n == length && sf_files[i].name[n] == '\0') return (int)i;
    }
    return -1;
}

static int sf_read_sectors(uint32_t lba, uint32_t count, uint8_t *buffer)
{
    while (count > 0) {
        uint32_t n = count < SF_CHUNK_SECTORS ? count : SF_CHUNK_SECTORS;
        if (vscsi_store_read_blocks(lba, n, buffer) != 0) return -1;
        lba += n;
        count -= n;
        buffer += n * SF_SECTOR;
    }
    return 0;
}

static int sf_write_sectors(uint32_t lba, uint32_t count, const uint8_t *buffer)
{
    while (count > 0) {
        uint32_t n = count < SF_CHUNK_SECTORS ? count : SF_CHUNK_SECTORS;
        if (vscsi_store_write_blocks(lba, n, buffer) != 0) return -1;
        lba += n;
        count -= n;
        buffer += n * SF_SECTOR;
    }
    return 0;
}

/* Parses sf_dir into the table; 0 if it is not a valid directory. */
static int sf_parse_dir(struct sf_entry *files, uint32_t *count, uint64_t *sequence)
{
    for (uint32_t i = 0; i < 8U; ++i)
        if (sf_dir[i] != sf_magic[i]) return 0;
    if (sf_get32(sf_dir + 20) != sf_checksum(sf_dir)) return 0;
    uint32_t n = sf_get32(sf_dir + 16);
    if (n > STREAM_FILE_MAX_COUNT) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t *e = sf_dir + SF_HEADER_BYTES + i * SF_ENTRY_BYTES;
        uint32_t length = 0;
        while (length < STREAM_FILE_NAME_BYTES && e[length] != 0) ++length;
        if (!stream_file_name_valid((const char *)e, length)) return 0;
        for (uint32_t k = 0; k < STREAM_FILE_NAME_BYTES; ++k)
            files[i].name[k] = k < length ? (char)e[k] : '\0';
        files[i].size = sf_get32(e + 64);
        files[i].lba = sf_get32(e + 68);
        files[i].owner = sf_get32(e + 72);
        files[i].sequence = sf_get64(e + 76);
        uint32_t sectors = sf_sectors(files[i].size);
        if (files[i].size > STREAM_FILE_MAX_BYTES) return 0;
        if (sectors != 0 && (files[i].lba < SF_DATA_FIRST_LBA ||
                             files[i].lba > SF_END_LBA - sectors)) return 0;
        for (uint32_t j = 0; j < i; ++j) {
            uint32_t other = sf_sectors(files[j].size);
            if (sectors != 0 && other != 0 && files[i].lba < files[j].lba + other &&
                files[j].lba < files[i].lba + sectors) return 0;
        }
    }
    *count = n;
    *sequence = sf_get64(sf_dir + 8);
    return 1;
}

static struct sf_entry sf_candidate[STREAM_FILE_MAX_COUNT];

/* 1 mounted, 0 mounted empty (new area), -1 no stream-file area on this disk. */
int stream_file_init(void)
{
    sf_mounted = 0;
    sf_count = 0;
    sf_sequence = 0;
    int found = 0;
    /* A 256 MiB disk answers a read of its last sector; a 64 MiB one does not. */
    sf_end_lba = sf_read_sectors(OPEN400I_DISK_SECTORS - 1U, 1U, sf_dir) == 0
                     ? OPEN400I_DISK_SECTORS : OPEN400I_SMALL_DISK_SECTORS;
    for (uint32_t copy = 0; copy < 2U; ++copy) {
        if (sf_read_sectors(SF_FIRST_LBA + copy * SF_DIR_SECTORS, SF_DIR_SECTORS, sf_dir) != 0)
            return -1;
        uint32_t count = 0;
        uint64_t sequence = 0;
        if (!sf_parse_dir(sf_candidate, &count, &sequence)) continue;
        if (found && sequence <= sf_sequence) continue;
        found = 1;
        sf_sequence = sequence;
        sf_count = count;
        for (uint32_t i = 0; i < count; ++i) sf_copy(&sf_files[i], &sf_candidate[i]);
    }
    sf_mounted = 1;
    return found ? 1 : 0;
}

/* Writes the table as directory sequence sf_sequence + 1. */
static int sf_commit(const struct sf_entry *files, uint32_t count)
{
    for (uint32_t i = 0; i < SF_DIR_BYTES; ++i) sf_dir[i] = 0;
    for (uint32_t i = 0; i < 8U; ++i) sf_dir[i] = sf_magic[i];
    uint64_t sequence = sf_sequence + 1U;
    sf_put64(sf_dir + 8, sequence);
    sf_put32(sf_dir + 16, count);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *e = sf_dir + SF_HEADER_BYTES + i * SF_ENTRY_BYTES;
        for (uint32_t k = 0; k < STREAM_FILE_NAME_BYTES; ++k) e[k] = (uint8_t)files[i].name[k];
        sf_put32(e + 64, files[i].size);
        sf_put32(e + 68, files[i].lba);
        sf_put32(e + 72, files[i].owner);
        sf_put64(e + 76, files[i].sequence);
    }
    sf_put32(sf_dir + 20, sf_checksum(sf_dir));
    /* Odd sequences go to copy A, even ones to copy B: never the current one. */
    uint32_t lba = SF_FIRST_LBA + ((sequence & 1U) ? 0U : SF_DIR_SECTORS);
    if (sf_write_sectors(lba, SF_DIR_SECTORS, sf_dir) != 0) return -1;
    sf_sequence = sequence;
    if (files != sf_files)
        for (uint32_t i = 0; i < count; ++i) sf_copy(&sf_files[i], &files[i]);
    sf_count = count;
    return 0;
}

/* First free extent of `sectors`, leaving every current file in place. */
static uint32_t sf_allocate(uint32_t sectors)
{
    uint32_t candidate = SF_DATA_FIRST_LBA;
    for (;;) {
        if (candidate > SF_END_LBA || SF_END_LBA - candidate < sectors) return 0;
        uint32_t moved = 0;
        for (uint32_t i = 0; i < sf_count; ++i) {
            uint32_t other = sf_sectors(sf_files[i].size);
            if (other == 0) continue;
            if (candidate < sf_files[i].lba + other && sf_files[i].lba < candidate + sectors) {
                candidate = sf_files[i].lba + other;
                moved = 1;
            }
        }
        if (!moved) return candidate;
    }
}

static int sf_may_read(const struct sf_entry *file, uint32_t user_id)
{
    return file->owner == 0 || file->owner == user_id;
}

int stream_file_size(uint32_t user_id, const char *name, uint32_t length)
{
    if (!sf_mounted) return -19;
    if (!stream_file_name_valid(name, length)) return -22;
    int index = sf_find(name, length);
    if (index < 0) return -2;
    if (!sf_may_read(&sf_files[index], user_id)) return -13;
    return (int)sf_files[index].size;
}

/* Copies up to `capacity` bytes from `offset`; returns the count copied. */
int stream_file_read(uint32_t user_id, const char *name, uint32_t length,
                     uint32_t offset, void *buffer, uint32_t capacity)
{
    int size = stream_file_size(user_id, name, length);
    if (size < 0) return size;
    const struct sf_entry *file = &sf_files[sf_find(name, length)];
    if (offset >= file->size) return 0;
    uint32_t wanted = file->size - offset;
    if (wanted > capacity) wanted = capacity;
    uint8_t *out = (uint8_t *)buffer;
    uint32_t done = 0;
    while (done < wanted) {
        uint32_t position = offset + done;
        uint32_t sector = position / SF_SECTOR;
        uint32_t within = position % SF_SECTOR;
        uint32_t span = within + (wanted - done);
        uint32_t sectors = sf_sectors(span);
        if (sectors > SF_CHUNK_SECTORS) sectors = SF_CHUNK_SECTORS;
        if (vscsi_store_read_blocks(file->lba + sector, sectors, sf_bounce) != 0) return -5;
        uint32_t take = sectors * SF_SECTOR - within;
        if (take > wanted - done) take = wanted - done;
        for (uint32_t i = 0; i < take; ++i) out[done + i] = sf_bounce[within + i];
        done += take;
    }
    return (int)done;
}

/* Creates or replaces a whole file. 0, or -13, -22, -27 (too big), -28 (full), -5. */
int stream_file_write(uint32_t user_id, const char *name, uint32_t length,
                      const void *data, uint32_t size)
{
    if (!sf_mounted) return -19;
    if (!stream_file_name_valid(name, length)) return -22;
    if (size > STREAM_FILE_MAX_BYTES) return -27;
    int index = sf_find(name, length);
    if (index >= 0 && sf_files[index].owner != user_id) return -13;
    if (index < 0 && sf_count >= STREAM_FILE_MAX_COUNT) return -28;
    uint32_t sectors = sf_sectors(size);
    uint32_t lba = 0;
    if (sectors != 0) {
        lba = sf_allocate(sectors);
        if (lba == 0) return -28;
        const uint8_t *in = (const uint8_t *)data;
        uint32_t whole = size / SF_SECTOR;
        if (sf_write_sectors(lba, whole, in) != 0) return -5;
        if (size % SF_SECTOR != 0) {
            for (uint32_t i = 0; i < SF_SECTOR; ++i)
                sf_bounce[i] = i < size % SF_SECTOR ? in[whole * SF_SECTOR + i] : 0;
            if (vscsi_store_write_blocks(lba + whole, 1U, sf_bounce) != 0) return -5;
        }
    }
    static struct sf_entry next[STREAM_FILE_MAX_COUNT];
    uint32_t count = sf_count;
    for (uint32_t i = 0; i < count; ++i) sf_copy(&next[i], &sf_files[i]);
    uint32_t slot = index >= 0 ? (uint32_t)index : count++;
    for (uint32_t k = 0; k < STREAM_FILE_NAME_BYTES; ++k)
        next[slot].name[k] = k < length ? name[k] : '\0';
    next[slot].size = size;
    next[slot].lba = lba;
    next[slot].owner = user_id;
    next[slot].sequence = sf_sequence + 1U;
    return sf_commit(next, count) == 0 ? 0 : -5;
}

int stream_file_delete(uint32_t user_id, const char *name, uint32_t length)
{
    if (!sf_mounted) return -19;
    if (!stream_file_name_valid(name, length)) return -22;
    int index = sf_find(name, length);
    if (index < 0) return -2;
    if (sf_files[index].owner != user_id) return -13;
    static struct sf_entry next[STREAM_FILE_MAX_COUNT];
    uint32_t count = 0;
    for (uint32_t i = 0; i < sf_count; ++i)
        if ((int)i != index) sf_copy(&next[count++], &sf_files[i]);
    return sf_commit(next, count) == 0 ? 0 : -5;
}

/*
 * Lists the files `user_id` may read, STREAM_FILE_LIST_ENTRY_BYTES each:
 * the name (NUL-padded to 64 bytes), then size and owner as big-endian
 * 32-bit numbers. Returns the number of entries written.
 */
int stream_file_list(uint32_t user_id, void *buffer, uint32_t capacity)
{
    if (!sf_mounted) return -19;
    uint8_t *out = (uint8_t *)buffer;
    uint32_t written = 0;
    for (uint32_t i = 0; i < sf_count; ++i) {
        if (!sf_may_read(&sf_files[i], user_id)) continue;
        if ((written + 1U) * STREAM_FILE_LIST_ENTRY_BYTES > capacity) break;
        uint8_t *e = out + written * STREAM_FILE_LIST_ENTRY_BYTES;
        for (uint32_t k = 0; k < STREAM_FILE_NAME_BYTES; ++k) e[k] = (uint8_t)sf_files[i].name[k];
        sf_put32(e + 64, sf_files[i].size);
        sf_put32(e + 68, sf_files[i].owner);
        ++written;
    }
    return (int)written;
}

/* Files and bytes in use, and free sectors in the data area. */
void stream_file_usage(uint32_t *files, uint32_t *bytes, uint32_t *free_sectors)
{
    uint32_t used = 0, total = 0;
    for (uint32_t i = 0; i < sf_count; ++i) {
        used += sf_sectors(sf_files[i].size);
        total += sf_files[i].size;
    }
    *files = sf_count;
    *bytes = total;
    *free_sectors = sf_mounted ? (SF_END_LBA - SF_DATA_FIRST_LBA) - used : 0;
}
