/*
 * Record files (2026-12-06): fixed-length records in one ordinary object.
 * "O4PF0001": record length (4, 1-128), slot count (4), then the slots, each
 * a status byte (1 active, 0 deleted) and the record padded with blanks,
 * then FNV-1a over everything before it. A record keeps its relative record
 * number (RRN, from 1) for life; a deleted slot is not reused. Keyed files
 * ("O4PF0002") add a key length (4) to the header: the first KEYLEN bytes of
 * each record are its key, unique among live records.
 *
 * One file at a time is held in `record_file` (loaded by
 * record_file_load_as). The console commands in kernel.c work on it
 * directly; the record_file_*_as calls at the end serve the MI syscalls.
 * Errors: object-store results (-2 not found, -13 no authority, ...), -74 not
 * a valid record file, -61 no such record or key, -75 buffer too small, -90
 * data longer than the record, -28 file full, -17 duplicate key, -22 bad
 * input (such as a key for an unkeyed file), -26 the file has logical files
 * over it.
 *
 * Files with field definitions (2026-12-06) use "O4PF0003": record length,
 * slot count, key length, field count (4 each, 1-8 fields), then per field
 * a name (10, uppercase, blank-padded), a type ('A' text, 'S' signed
 * number) and a length (1-128 for A, 1-9 for S), all as bytes. The field
 * lengths add up to the record length; the key, if any, is a run of
 * leading fields. An S field holds digits, right-aligned with leading
 * zeros, and may start with '-'; adding or changing a record checks this.
 * Type 'L' (2026-12-06) is a date: always 10 characters, YYYY-MM-DD, a
 * real calendar day from 0001-01-01 to 9999-12-31; also checked on writes.
 * Type 'T' (2026-12-06) is a time of day: always 8 characters, HH:MM:SS
 * from 00:00:00 to 23:59:59 (no leap second); also checked on writes.
 * Type 'Z' (2026-12-06) is a timestamp: always 19 characters,
 * YYYY-MM-DD-HH.MM.SS, a valid date and time; also checked on writes.
 *
 * "O4PF0004" (2026-12-07, keyed and logical files): record length, slot
 * count, key length, field count, key field count, flags (bit 0: the key
 * is unique), logical file count, 4 zero bytes (4 each); then 16 bytes per
 * field (name 10, type, length, decimal places, 3 zero bytes); then 8 key
 * bytes (field index, plus 0x80 for a descending field; any fields, in any
 * order); then 48 bytes per logical file built over this one (its name,
 * 32 bytes blank-padded; flags, bit 0 unique; key field count; 8 key
 * bytes as above; 6 zero bytes); then the slots and the hash. Unlike
 * O4PF0003, an S key field sorts by its value. A unique key, the file's
 * own or a unique logical file's, is checked on every write through any
 * of them; other keys may repeat, and records with equal keys follow in
 * RRN order.
 *
 * A logical file ("O4LF0001": name length (4), the physical file's name,
 * hash) is a key over one physical file, the kind made by CRTLF or SQL
 * CREATE INDEX. Loading it loads that physical file and puts the logical
 * file's key in place of the file's own; writes go to the physical file.
 *
 * On a failed write the stored file is unchanged; memory is reloaded by the
 * next call, so nothing here needs rolling back.
 */
#include "open400i.h"
#include "open400i_abi.h"

#define HEADER_V1_BYTES 16U
#define HEADER_V2_BYTES 20U
#define HEADER_V3_BASE 24U
#define FIELD_BYTES 12U
#define HEADER_V4_BASE 40U
#define FIELD4_BYTES 16U
#define KEY4_BYTES 8U
#define LOGICAL_BYTES 48U

static uint8_t file_buffer[OPEN400I_OBJECT_LARGE_MAX_BYTES];
/* No pointer in the initializer: SLOF may load the kernel away from its link
 * address and initialized data is not relocated (found 2026-12-06: `data`
 * held the link-time address). Use record_file_bytes(). */
struct open400i_record_file record_file = { 0, 0, 0, HEADER_V1_BYTES, 0 };

/* The loaded file's layout, read from its header by parse_layout(). */
struct key_part {
    uint32_t offset, length;
    char type;
    uint8_t descending;
};
static uint32_t file_version;              /* 1-4 */
static uint32_t field_total;               /* 0 for files without fields */
static const uint8_t *field_names[OPEN400I_RECORD_MAX_FIELDS];
static char field_types[OPEN400I_RECORD_MAX_FIELDS];
static uint32_t field_lengths[OPEN400I_RECORD_MAX_FIELDS];
static uint32_t field_places[OPEN400I_RECORD_MAX_FIELDS];
static uint32_t field_offsets[OPEN400I_RECORD_MAX_FIELDS];
/* The key in use: the file's own, or a logical file's (record_file.keylen
 * is its length in bytes). */
static struct key_part key_parts[OPEN400I_RECORD_MAX_KEYS];
static uint8_t key_codes[OPEN400I_RECORD_MAX_KEYS]; /* field index | 0x80 */
static uint32_t key_count;
static int key_unique;
/* Loaded through a logical file: its name and the physical file's. */
static int via_logical;
static char physical_name[OPEN400I_OBJECT_NAME_BYTES];
static uint32_t physical_length;
static char logical_name[OPEN400I_OBJECT_NAME_BYTES];
static uint32_t logical_length;

uint8_t *record_file_bytes(void)
{
    return file_buffer;
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void put_be32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static uint32_t fnv1a(const uint8_t *data, uint32_t length)
{
    uint32_t hash = 2166136261U;
    for (uint32_t i = 0; i < length; ++i) {
        hash ^= data[i];
        hash *= 16777619U;
    }
    return hash;
}

static void copy_bytes(uint8_t *to, const uint8_t *from, uint32_t length)
{
    if (to < from) {
        for (uint32_t i = 0; i < length; ++i) to[i] = from[i];
    } else {
        for (uint32_t i = length; i > 0; --i) to[i - 1U] = from[i - 1U];
    }
}

uint32_t record_file_capacity(uint32_t rcdlen)
{
    return (OPEN400I_OBJECT_LARGE_MAX_BYTES - record_file.header - 4U) / (1U + rcdlen);
}

uint8_t *record_file_slot(uint32_t rrn)
{
    return file_buffer + record_file.header + (rrn - 1U) * (1U + record_file.rcdlen);
}

/* O4PF0004 header parts. */
static uint32_t v4_field_count(void) { return get_be32(file_buffer + 20); }
static uint32_t v4_logical_count(void) { return get_be32(file_buffer + 32); }
static uint8_t *v4_keys(void)
{
    return file_buffer + HEADER_V4_BASE + v4_field_count() * FIELD4_BYTES;
}
static uint8_t *v4_logical(uint32_t index)
{
    return v4_keys() + KEY4_BYTES + index * LOGICAL_BYTES;
}
static uint32_t v4_header(uint32_t fields, uint32_t logicals)
{
    return HEADER_V4_BASE + fields * FIELD4_BYTES + KEY4_BYTES + logicals * LOGICAL_BYTES;
}

/* Sets the key in use from key codes (field index | 0x80 descending). */
static void use_key(const uint8_t *codes, uint32_t count, int unique)
{
    key_count = count;
    key_unique = unique;
    record_file.keylen = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t field = codes[i] & 0x7FU;
        key_codes[i] = codes[i];
        key_parts[i].offset = field_offsets[field];
        key_parts[i].length = field_lengths[field];
        key_parts[i].type = field_types[field];
        key_parts[i].descending = (codes[i] & 0x80U) != 0;
        record_file.keylen += field_lengths[field];
    }
}

/*
 * Reads the field table and the file's own key from the header in
 * file_buffer (record_file.header already set). Returns 1 if they make
 * sense; the caller checks the rest.
 */
static int parse_layout(void)
{
    uint32_t version = (uint32_t)(file_buffer[7] - '0');
    file_version = version;
    field_total = 0;
    key_count = 0;
    key_unique = 0;
    if (version <= 2U) {
        if (record_file.keylen != 0) {
            key_count = 1;
            key_unique = 1;
            key_parts[0].offset = 0;
            key_parts[0].length = record_file.keylen;
            key_parts[0].type = 'A';
            key_parts[0].descending = 0;
            key_codes[0] = 0;
        }
        return 1;
    }
    uint32_t count = version == 3U ? get_be32(file_buffer + 20) : v4_field_count();
    if (count < 1U || count > OPEN400I_RECORD_MAX_FIELDS) return 0;
    uint32_t at = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *field = version == 3U ? file_buffer + HEADER_V3_BASE + i * FIELD_BYTES
                                             : file_buffer + HEADER_V4_BASE + i * FIELD4_BYTES;
        field_names[i] = field;
        field_types[i] = (char)field[10];
        field_lengths[i] = field[11];
        field_places[i] = version == 3U ? 0U : field[12];
        field_offsets[i] = at;
        at += field[11];
    }
    field_total = count;
    if (version == 3U) {
        /* The key is the leading fields that make up KEYLEN; one raw part. */
        if (record_file.keylen != 0) {
            key_count = 1;
            key_unique = 1;
            key_parts[0].offset = 0;
            key_parts[0].length = record_file.keylen;
            key_parts[0].type = 'A';
            key_parts[0].descending = 0;
            key_codes[0] = 0;
        }
        return 1;
    }
    uint32_t keys = get_be32(file_buffer + 24);
    if (keys > OPEN400I_RECORD_MAX_KEYS) return 0;
    const uint8_t *codes = v4_keys();
    for (uint32_t i = 0; i < keys; ++i)
        if ((codes[i] & 0x7FU) >= count) return 0;
    for (uint32_t d = 0; d < v4_logical_count(); ++d) {
        const uint8_t *entry = v4_logical(d);
        if (entry[33] < 1U || entry[33] > OPEN400I_RECORD_MAX_KEYS) return 0;
        for (uint32_t i = 0; i < entry[33]; ++i)
            if ((entry[34 + i] & 0x7FU) >= count) return 0;
    }
    use_key(codes, keys, (get_be32(file_buffer + 28) & 1U) != 0);
    return 1;
}

/* Rebuilds the layout after file_buffer was copied back (SQL rollback). */
void record_file_reparse(void)
{
    uint32_t keylen = record_file.keylen;
    parse_layout();
    if (file_version <= 3U) record_file.keylen = keylen;
}

/* A numeric field's text (optional '-', digits) compared by value. */
static int compare_number(const uint8_t *a, const uint8_t *b, uint32_t length)
{
    int negative_a = a[0] == '-', negative_b = b[0] == '-';
    int zero_a = 1, zero_b = 1;
    for (uint32_t i = 0; i < length; ++i) {
        if (a[i] >= '1' && a[i] <= '9') zero_a = 0;
        if (b[i] >= '1' && b[i] <= '9') zero_b = 0;
    }
    if (zero_a) negative_a = 0;
    if (zero_b) negative_b = 0;
    if (negative_a != negative_b) return negative_a ? -1 : 1;
    for (uint32_t i = 0; i < length; ++i) {
        uint8_t x = a[i] == '-' ? (uint8_t)'0' : a[i];
        uint8_t y = b[i] == '-' ? (uint8_t)'0' : b[i];
        if (x != y) {
            int result = x < y ? -1 : 1;
            return negative_a ? -result : result;
        }
    }
    return 0;
}

static int compare_part(const struct key_part *part, const uint8_t *a, const uint8_t *b)
{
    int result = 0;
    if (part->type == 'S' && file_version >= 4U) {
        result = compare_number(a, b, part->length);
    } else {
        for (uint32_t i = 0; i < part->length && result == 0; ++i)
            if (a[i] != b[i]) result = a[i] < b[i] ? -1 : 1;
    }
    return part->descending ? -result : result;
}

/*
 * Compares a record with a key, the key fields one after another as in a
 * record, over the first `parts` key fields (all of them for 0).
 */
static int compare_with_key(const uint8_t *slot, const uint8_t *key, uint32_t parts)
{
    if (parts == 0 || parts > key_count) parts = key_count;
    uint32_t at = 0;
    for (uint32_t i = 0; i < parts; ++i) {
        int result = compare_part(&key_parts[i], slot + 1U + key_parts[i].offset, key + at);
        if (result != 0) return result;
        at += key_parts[i].length;
    }
    return 0;
}

/* Two records (slots) by the key in use. */
int record_file_key_compare(const uint8_t *left, const uint8_t *right)
{
    for (uint32_t i = 0; i < key_count; ++i) {
        int result = compare_part(&key_parts[i], left + 1U + key_parts[i].offset,
                                  right + 1U + key_parts[i].offset);
        if (result != 0) return result;
    }
    return 0;
}

/* Two live records in key order, equal keys in RRN order. */
int record_file_order_compare(uint32_t left, uint32_t right)
{
    int result = record_file_key_compare(record_file_slot(left), record_file_slot(right));
    if (result != 0) return result;
    return left < right ? -1 : left > right ? 1 : 0;
}

/* The key in use, copied out of a record: key fields one after another. */
uint32_t record_file_key_of(const uint8_t *slot, uint8_t *key)
{
    uint32_t at = 0;
    for (uint32_t i = 0; i < key_count; ++i) {
        for (uint32_t n = 0; n < key_parts[i].length; ++n)
            key[at + n] = slot[1U + key_parts[i].offset + n];
        at += key_parts[i].length;
    }
    return at;
}

/* Equal under a key given as codes (fields compared as the file does). */
static int same_key(const uint8_t *codes, uint32_t count, const uint8_t *a, const uint8_t *b)
{
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t field = codes[i] & 0x7FU;
        struct key_part part = {field_offsets[field], field_lengths[field], field_types[field], 0};
        if (compare_part(&part, a + 1U + part.offset, b + 1U + part.offset) != 0) return 0;
    }
    return 1;
}

/*
 * A live record other than `except` that a write of `slot` would clash
 * with under a unique key: the file's own (when unique) or a unique
 * logical file's. Returns its RRN, or 0.
 */
uint32_t record_file_find_key(const uint8_t *slot, uint32_t except)
{
    if (file_version <= 3U) {
        if (key_count == 0) return 0;
        for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn)
            if (rrn != except && record_file_slot(rrn)[0] == 1U &&
                record_file_key_compare(record_file_slot(rrn), slot) == 0) return rrn;
        return 0;
    }
    const uint8_t *own = v4_keys();
    uint32_t own_count = get_be32(file_buffer + 24);
    int own_unique = (get_be32(file_buffer + 28) & 1U) != 0 && own_count != 0;
    for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn) {
        const uint8_t *other = record_file_slot(rrn);
        if (rrn == except || other[0] != 1U) continue;
        if (own_unique && same_key(own, own_count, other, slot)) return rrn;
        for (uint32_t d = 0; d < v4_logical_count(); ++d) {
            const uint8_t *entry = v4_logical(d);
            if ((entry[32] & 1U) != 0 && same_key(entry + 34, entry[33], other, slot))
                return rrn;
        }
    }
    return 0;
}

uint32_t record_file_field_count(void)
{
    return field_total;
}

/*
 * Field `index` (from 0) of the loaded file: name (10 bytes, blank-padded,
 * not terminated), type 'A' or 'S', length, and offset in the record.
 */
void record_file_field(uint32_t index, const char **name, char *type,
                       uint32_t *length, uint32_t *offset)
{
    *name = (const char *)field_names[index];
    *type = field_types[index];
    *length = field_lengths[index];
    *offset = field_offsets[index];
}

/* Decimal places of field `index` (0 for files before O4PF0004). */
uint32_t record_file_field_places(uint32_t index)
{
    return field_places[index];
}

/* Position (from 1) of field `index` in the key in use, 0 if not in it;
 * 0x80 is added for a descending field. Older files: the leading fields. */
uint32_t record_file_field_key(uint32_t index)
{
    if (file_version <= 3U)
        return key_count != 0 && field_offsets[index] < record_file.keylen ? index + 1U : 0U;
    for (uint32_t i = 0; i < key_count; ++i)
        if ((key_codes[i] & 0x7FU) == index) return (i + 1U) | (key_codes[i] & 0x80U);
    return 0;
}

uint32_t record_file_key_count(void) { return key_count; }
int record_file_key_is_unique(void) { return key_unique; }
int record_file_is_logical(void) { return via_logical; }
uint32_t record_file_version(void) { return file_version; }

/* The physical file under a logical file just loaded. */
const char *record_file_physical(uint32_t *length)
{
    *length = physical_length;
    return physical_name;
}

/* Returns the field named `name` (any case, up to 10 characters), or -1. */
int record_file_find_field(const char *name, uint32_t name_length)
{
    uint32_t count = record_file_field_count();
    for (uint32_t i = 0; i < count && name_length <= 10U && name_length != 0; ++i) {
        const uint8_t *field = field_names[i];
        uint32_t n = 0;
        for (; n < 10U; ++n) {
            uint8_t want = n < name_length ? (uint8_t)name[n] : (uint8_t)' ';
            if (want >= 'a' && want <= 'z') want = (uint8_t)(want - 'a' + 'A');
            if (field[n] != want) break;
        }
        if (n == 10U) return (int)i;
    }
    return -1;
}

static int32_t days_from_civil(int32_t year, uint32_t month, uint32_t day)
{
    /* Days since 0000-03-01 style era arithmetic, shifted to 0001-01-01. */
    year -= month <= 2U ? 1 : 0;
    int32_t era = year / 400;
    uint32_t year_of_era = (uint32_t)(year - era * 400);
    uint32_t day_of_year = (153U * (month > 2U ? month - 3U : month + 9U) + 2U) / 5U + day - 1U;
    uint32_t day_of_era = year_of_era * 365U + year_of_era / 4U - year_of_era / 100U + day_of_year;
    return era * 146097 + (int32_t)day_of_era - 306;
}

/* HH:MM:SS (00:00:00-23:59:59) to seconds after midnight; 1 if valid. */
int open400i_time_parse(const char *text, int32_t *seconds)
{
    uint32_t number[3] = {0, 0, 0};
    for (uint32_t part = 0; part < 3U; ++part) {
        for (uint32_t n = 0; n < 2U; ++n) {
            char c = text[part * 3U + n];
            if (c < '0' || c > '9') return 0;
            number[part] = number[part] * 10U + (uint32_t)(c - '0');
        }
        if (part < 2U && text[part * 3U + 2U] != ':') return 0;
    }
    if (number[0] > 23U || number[1] > 59U || number[2] > 59U) return 0;
    if (seconds != 0) *seconds = (int32_t)(number[0] * 3600U + number[1] * 60U + number[2]);
    return 1;
}

/* Seconds after midnight (0-86399) to HH:MM:SS; 0 if out of range. */
int open400i_time_format(int32_t seconds, char out[8])
{
    if (seconds < 0 || seconds > 86399) return 0;
    uint32_t parts[3] = {(uint32_t)seconds / 3600U, (uint32_t)seconds / 60U % 60U,
                         (uint32_t)seconds % 60U};
    for (uint32_t part = 0; part < 3U; ++part) {
        out[part * 3U] = (char)('0' + parts[part] / 10U);
        out[part * 3U + 1U] = (char)('0' + parts[part] % 10U);
        if (part < 2U) out[part * 3U + 2U] = ':';
    }
    return 1;
}

int open400i_date_parse(const char *text, int32_t *days)
{
    static const uint8_t month_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    uint32_t number[3] = {0, 0, 0};
    static const uint8_t widths[3] = {4, 2, 2};
    uint32_t at = 0;
    for (uint32_t part = 0; part < 3U; ++part) {
        for (uint32_t n = 0; n < widths[part]; ++n) {
            char c = text[at++];
            if (c < '0' || c > '9') return 0;
            number[part] = number[part] * 10U + (uint32_t)(c - '0');
        }
        if (part < 2U && text[at++] != '-') return 0;
    }
    uint32_t year = number[0], month = number[1], day = number[2];
    if (year == 0U || month < 1U || month > 12U || day < 1U) return 0;
    uint32_t limit = month_days[month - 1U];
    if (month == 2U && (year % 4U == 0U && (year % 100U != 0U || year % 400U == 0U)))
        limit = 29U;
    if (day > limit) return 0;
    if (days != 0) *days = days_from_civil((int32_t)year, month, day);
    return 1;
}

/* YYYY-MM-DD-HH.MM.SS to seconds since 0001-01-01-00.00.00; 1 if valid. */
int open400i_timestamp_parse(const char *text, int64_t *seconds)
{
    int32_t days = 0, time = 0;
    char clock[8];
    if (!open400i_date_parse(text, &days) || text[10] != '-' ||
        text[13] != '.' || text[16] != '.') return 0;
    for (uint32_t n = 0; n < 8U; ++n) clock[n] = text[11U + n];
    clock[2] = ':';
    clock[5] = ':';
    if (!open400i_time_parse(clock, &time)) return 0;
    if (seconds != 0) *seconds = (int64_t)days * 86400 + time;
    return 1;
}

/* Seconds since 0001-01-01-00.00.00 to YYYY-MM-DD-HH.MM.SS; 0 if out of range. */
int open400i_timestamp_format(int64_t seconds, char out[19])
{
    if (seconds < 0 || seconds / 86400 > 3652058) return 0;
    char clock[8];
    if (!open400i_date_format((int32_t)(seconds / 86400), out) ||
        !open400i_time_format((int32_t)(seconds % 86400), clock)) return 0;
    out[10] = '-';
    for (uint32_t n = 0; n < 8U; ++n) out[11U + n] = clock[n];
    out[13] = '.';
    out[16] = '.';
    return 1;
}

int open400i_date_format(int32_t days, char out[10])
{
    if (days < 0 || days > 3652058) return 0; /* 9999-12-31 */
    int32_t z = days + 306;
    int32_t era = z / 146097;
    uint32_t day_of_era = (uint32_t)(z - era * 146097);
    uint32_t year_of_era = (day_of_era - day_of_era / 1460U + day_of_era / 36524U -
                            day_of_era / 146096U) / 365U;
    uint32_t day_of_year = day_of_era - (365U * year_of_era + year_of_era / 4U - year_of_era / 100U);
    uint32_t mp = (5U * day_of_year + 2U) / 153U;
    uint32_t day = day_of_year - (153U * mp + 2U) / 5U + 1U;
    uint32_t month = mp < 10U ? mp + 3U : mp - 9U;
    uint32_t year = year_of_era + (uint32_t)era * 400U + (month <= 2U ? 1U : 0U);
    out[0] = (char)('0' + year / 1000U % 10U);
    out[1] = (char)('0' + year / 100U % 10U);
    out[2] = (char)('0' + year / 10U % 10U);
    out[3] = (char)('0' + year % 10U);
    out[4] = '-';
    out[5] = (char)('0' + month / 10U);
    out[6] = (char)('0' + month % 10U);
    out[7] = '-';
    out[8] = (char)('0' + day / 10U);
    out[9] = (char)('0' + day % 10U);
    return 1;
}

/*
 * Checks a record against the numeric and date fields: returns 0, or the
 * number (from 1) of the first S field that is not digits with an optional
 * leading '-', L field that is not a valid date, or T field that is not
 * a valid time.
 */
uint32_t record_file_check_fields(const uint8_t *slot)
{
    uint32_t count = record_file_field_count();
    for (uint32_t i = 0; i < count; ++i) {
        const char *name = 0;
        char type = 0;
        uint32_t length = 0, offset = 0;
        record_file_field(i, &name, &type, &length, &offset);
        if (type == 'L') {
            if (!open400i_date_parse((const char *)slot + 1U + offset, 0)) return i + 1U;
            continue;
        }
        if (type == 'T') {
            if (!open400i_time_parse((const char *)slot + 1U + offset, 0)) return i + 1U;
            continue;
        }
        if (type == 'Z') {
            if (!open400i_timestamp_parse((const char *)slot + 1U + offset, 0)) return i + 1U;
            continue;
        }
        if (type != 'S') continue;
        const uint8_t *value = slot + 1U + offset;
        for (uint32_t n = 0; n < length; ++n) {
            uint8_t c = value[n];
            if ((c < '0' || c > '9') && !(n == 0 && c == '-' && length > 1U))
                return i + 1U;
        }
    }
    return 0;
}

static void start_common(void)
{
    via_logical = 0;
    record_file.slots = 0;
}

/*
 * Sets up an empty file with fields: names (count x 10 bytes, uppercase,
 * blank-padded), types and lengths; the key is the first key_fields
 * fields. The caller has checked the definitions (record_file_fields_ok).
 */
void record_file_start_fields(uint32_t count, const char *names, const char *types,
                              const uint8_t *lengths, uint32_t key_fields)
{
    static const char magic[] = "O4PF0003";
    uint32_t rcdlen = 0, keylen = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *field = file_buffer + HEADER_V3_BASE + i * FIELD_BYTES;
        for (uint32_t n = 0; n < 10U; ++n) field[n] = (uint8_t)names[i * 10U + n];
        field[10] = (uint8_t)types[i];
        field[11] = lengths[i];
        rcdlen += lengths[i];
        if (i < key_fields) keylen += lengths[i];
    }
    for (uint32_t i = 0; i < 8U; ++i) file_buffer[i] = (uint8_t)magic[i];
    put_be32(file_buffer + 20, count);
    record_file.rcdlen = rcdlen;
    record_file.keylen = keylen;
    record_file.header = HEADER_V3_BASE + count * FIELD_BYTES;
    start_common();
    parse_layout();
}

/*
 * Sets up an empty O4PF0004 file: fields as for record_file_start_fields,
 * then the key as codes (field index, + 0x80 descending), key_count 0-8,
 * and whether the key is unique. The caller has checked the fields.
 */
/* Decimal places for the next record_file_start_keyed() (2026-12-10). */
static uint8_t next_places[OPEN400I_RECORD_MAX_FIELDS];

void record_file_next_places(const uint8_t *places, uint32_t count)
{
    for (uint32_t i = 0; i < OPEN400I_RECORD_MAX_FIELDS; ++i)
        next_places[i] = i < count ? places[i] : 0U;
}

void record_file_start_keyed(uint32_t count, const char *names, const char *types,
                             const uint8_t *lengths, const uint8_t *codes,
                             uint32_t key_fields, int unique)
{
    static const char magic[] = "O4PF0004";
    uint32_t rcdlen = 0;
    for (uint32_t i = 0; i < HEADER_V4_BASE; ++i) file_buffer[i] = 0;
    for (uint32_t i = 0; i < 8U; ++i) file_buffer[i] = (uint8_t)magic[i];
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *field = file_buffer + HEADER_V4_BASE + i * FIELD4_BYTES;
        for (uint32_t n = 0; n < 10U; ++n) field[n] = (uint8_t)names[i * 10U + n];
        field[10] = (uint8_t)types[i];
        field[11] = lengths[i];
        for (uint32_t n = 12; n < FIELD4_BYTES; ++n) field[n] = 0;
        field[12] = types[i] == 'S' ? next_places[i] : 0U;
        rcdlen += lengths[i];
    }
    for (uint32_t i = 0; i < OPEN400I_RECORD_MAX_FIELDS; ++i) next_places[i] = 0;
    put_be32(file_buffer + 20, count);
    put_be32(file_buffer + 24, key_fields);
    put_be32(file_buffer + 28, unique ? 1U : 0U);
    uint8_t *keys = v4_keys();
    for (uint32_t i = 0; i < KEY4_BYTES; ++i) keys[i] = i < key_fields ? codes[i] : 0U;
    record_file.rcdlen = rcdlen;
    record_file.header = v4_header(count, 0);
    start_common();
    parse_layout();
    put_be32(file_buffer + 16, record_file.keylen);
}

/*
 * Checks field definitions: 1-8 fields, names of 1-10 characters (A-Z,
 * 0-9, _, not starting with a digit, blank-padded), no duplicates, types A
 * (1-128) or S (1-9), total length at most OPEN400I_RECORD_MAX_LENGTH, and
 * key_fields at most count. Returns 1 if valid.
 */
int record_file_fields_ok(uint32_t count, const char *names, const char *types,
                          const uint8_t *lengths, uint32_t key_fields)
{
    if (count < 1U || count > OPEN400I_RECORD_MAX_FIELDS || key_fields > count) return 0;
    uint32_t total = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const char *name = names + i * 10U;
        uint32_t used = 0;
        while (used < 10U && name[used] != ' ') ++used;
        if (used == 0 || (name[0] >= '0' && name[0] <= '9')) return 0;
        for (uint32_t n = 0; n < 10U; ++n) {
            char c = name[n];
            int ok = n >= used ? c == ' '
                : ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_');
            if (!ok) return 0;
        }
        for (uint32_t j = 0; j < i; ++j) {
            uint32_t n = 0;
            while (n < 10U && names[j * 10U + n] == name[n]) ++n;
            if (n == 10U) return 0;
        }
        if (!(types[i] == 'A' && lengths[i] >= 1U && lengths[i] <= OPEN400I_RECORD_MAX_LENGTH) &&
            !(types[i] == 'S' && lengths[i] >= 1U && lengths[i] <= 9U) &&
            !(types[i] == 'L' && lengths[i] == 10U) &&
            !(types[i] == 'T' && lengths[i] == 8U) &&
            !(types[i] == 'Z' && lengths[i] == 19U)) return 0;
        total += lengths[i];
    }
    return total <= OPEN400I_RECORD_MAX_LENGTH;
}

/* Sets up an empty file in memory (version 2 when keylen is not 0). */
void record_file_start(uint32_t rcdlen, uint32_t keylen)
{
    static const char magic[] = "O4PF0001";
    for (uint32_t i = 0; i < 8U; ++i) file_buffer[i] = (uint8_t)magic[i];
    if (keylen != 0) file_buffer[7] = '2';
    record_file.rcdlen = rcdlen;
    record_file.keylen = keylen;
    record_file.header = keylen != 0 ? HEADER_V2_BYTES : HEADER_V1_BYTES;
    start_common();
    parse_layout();
}

/* Checks the physical file in file_buffer (`result` bytes) and sets the
 * layout; 0 or -74. */
static int check_physical(int result)
{
    static const char magic[] = "O4PF000";
    int valid = result >= (int)(HEADER_V1_BYTES + 4U);
    for (uint32_t i = 0; valid && i < 7U; ++i)
        if (file_buffer[i] != (uint8_t)magic[i]) valid = 0;
    static char names[OPEN400I_RECORD_MAX_FIELDS * 10U];
    static char types[OPEN400I_RECORD_MAX_FIELDS];
    static uint8_t lengths[OPEN400I_RECORD_MAX_FIELDS];
    if (valid && file_buffer[7] == '1') {
        record_file.header = HEADER_V1_BYTES;
        record_file.keylen = 0;
    } else if (valid && file_buffer[7] == '2' && result >= (int)(HEADER_V2_BYTES + 4U)) {
        record_file.header = HEADER_V2_BYTES;
        record_file.keylen = get_be32(file_buffer + 16);
    } else if (valid && file_buffer[7] == '3' && result >= (int)(HEADER_V3_BASE + 4U)) {
        uint32_t count = get_be32(file_buffer + 20);
        record_file.header = HEADER_V3_BASE + count * FIELD_BYTES;
        record_file.keylen = get_be32(file_buffer + 16);
        valid = count >= 1U && count <= OPEN400I_RECORD_MAX_FIELDS &&
                result >= (int)(record_file.header + 4U);
        uint32_t total = 0, keylen_ok = record_file.keylen == 0;
        for (uint32_t i = 0; valid && i < count; ++i) {
            const uint8_t *field = file_buffer + HEADER_V3_BASE + i * FIELD_BYTES;
            for (uint32_t n = 0; n < 10U; ++n) names[i * 10U + n] = (char)field[n];
            types[i] = (char)field[10];
            lengths[i] = field[11];
            total += field[11];
            if (total == record_file.keylen) keylen_ok = 1;
        }
        valid = valid && keylen_ok && total == get_be32(file_buffer + 8) &&
                record_file_fields_ok(count, names, types, lengths, 0U);
    } else if (valid && file_buffer[7] == '4' && result >= (int)(HEADER_V4_BASE + 4U)) {
        uint32_t count = v4_field_count(), logicals = v4_logical_count();
        valid = count >= 1U && count <= OPEN400I_RECORD_MAX_FIELDS &&
                logicals <= OPEN400I_RECORD_MAX_LOGICALS &&
                get_be32(file_buffer + 24) <= OPEN400I_RECORD_MAX_KEYS &&
                result >= (int)(v4_header(count, logicals) + 4U);
        uint32_t total = 0;
        for (uint32_t i = 0; valid && i < count; ++i) {
            const uint8_t *field = file_buffer + HEADER_V4_BASE + i * FIELD4_BYTES;
            for (uint32_t n = 0; n < 10U; ++n) names[i * 10U + n] = (char)field[n];
            types[i] = (char)field[10];
            lengths[i] = field[11];
            total += field[11];
            /* Decimal places (2026-12-10): S fields only, at most their digits. */
            if (field[12] != 0 && (field[10] != 'S' || field[12] > field[11])) valid = 0;
        }
        valid = valid && total == get_be32(file_buffer + 8) &&
                record_file_fields_ok(count, names, types, lengths, 0U);
        if (valid) record_file.header = v4_header(count, logicals);
        /* The key comes from the header (parse_layout); not the last file's
         * (2026-12-11: a short file could fail to load as damaged right
         * after one with a longer key; found by tests/sql_fuzz.c). */
        record_file.keylen = 0;
    } else {
        valid = 0;
    }
    if (valid) {
        record_file.rcdlen = get_be32(file_buffer + 8);
        record_file.slots = get_be32(file_buffer + 12);
        valid = record_file.rcdlen >= 1U &&
                record_file.rcdlen <= OPEN400I_RECORD_MAX_LENGTH &&
                record_file.keylen <= record_file.rcdlen &&
                (record_file.header != HEADER_V2_BYTES || record_file.keylen != 0) &&
                record_file.slots <= record_file_capacity(record_file.rcdlen) &&
                parse_layout();
    }
    uint32_t body = valid ? record_file.header +
                            record_file.slots * (1U + record_file.rcdlen) : 0U;
    if (!valid || result != (int)(body + 4U) ||
        get_be32(file_buffer + body) != fnv1a(file_buffer, body)) {
        record_file.slots = 0;
        return -74;
    }
    return 0;
}

static int same_object_name(const uint8_t *stored, const char *name, uint32_t length)
{
    for (uint32_t n = 0; n < OPEN400I_OBJECT_NAME_BYTES; ++n) {
        uint8_t a = stored[n], b = n < length ? (uint8_t)name[n] : (uint8_t)' ';
        if (a >= 'a' && a <= 'z') a = (uint8_t)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (uint8_t)(b - 'a' + 'A');
        if (a != b) return 0;
    }
    return 1;
}

/* The logical file entry named `name` in a loaded O4PF0004 file, or -1. */
static int find_logical(const char *name, uint32_t length)
{
    if (file_version != 4U) return -1;
    for (uint32_t d = 0; d < v4_logical_count(); ++d)
        if (same_object_name(v4_logical(d), name, length)) return (int)d;
    return -1;
}

/* A logical file object in file_buffer: the physical file's name; 1 if valid. */
static int parse_logical_object(int result)
{
    static const char magic[] = "O4LF0001";
    if (result < 16) return 0;
    for (uint32_t i = 0; i < 8U; ++i)
        if (file_buffer[i] != (uint8_t)magic[i]) return 0;
    uint32_t length = get_be32(file_buffer + 8);
    if (length == 0 || length >= OPEN400I_OBJECT_NAME_BYTES ||
        result != (int)(12U + length + 4U) ||
        get_be32(file_buffer + 12U + length) != fnv1a(file_buffer, 12U + length)) return 0;
    for (uint32_t n = 0; n < length; ++n) physical_name[n] = (char)file_buffer[12U + n];
    physical_name[length] = '\0';
    physical_length = length;
    return 1;
}

int record_file_load_as(uint32_t user_id, const char *name, uint32_t length)
{
    via_logical = 0;
    int result = object_store_get_as(user_id, name, length, file_buffer,
                                     sizeof(file_buffer));
    if (result < 0) return result;
    if (result >= 8 && file_buffer[2] == 'L' && file_buffer[3] == 'F') {
        if (!parse_logical_object(result) || length >= OPEN400I_OBJECT_NAME_BYTES) return -74;
        for (uint32_t n = 0; n < length; ++n) logical_name[n] = name[n];
        logical_length = length;
        result = object_store_get_as(user_id, physical_name, physical_length, file_buffer,
                                     sizeof(file_buffer));
        if (result < 0) return result;
        result = check_physical(result);
        if (result != 0) return result;
        int entry = find_logical(name, length);
        if (entry < 0) {
            record_file.slots = 0;
            return -74;
        }
        const uint8_t *logical = v4_logical((uint32_t)entry);
        use_key(logical + 34, logical[33], (logical[32] & 1U) != 0);
        via_logical = 1;
        return 0;
    }
    return check_physical(result);
}

int record_file_save_as(uint32_t user_id, const char *name, uint32_t length)
{
    if (via_logical) {
        name = physical_name;
        length = physical_length;
    }
    uint32_t body = record_file.header + record_file.slots * (1U + record_file.rcdlen);
    put_be32(file_buffer + 8, record_file.rcdlen);
    put_be32(file_buffer + 12, record_file.slots);
    if (record_file.header >= HEADER_V2_BYTES && file_version <= 3U)
        put_be32(file_buffer + 16, record_file.keylen);
    put_be32(file_buffer + body, fnv1a(file_buffer, body));
    int result = object_store_put_as(user_id, name, length, file_buffer, body + 4U);
    return result < 0 ? result : (result != 0 ? -5 : 0);
}

/* Copies a live record (all RCDLEN bytes) to out; returns RCDLEN. */
static int copy_record(uint32_t rrn, char *out, uint32_t capacity)
{
    if (rrn == 0 || rrn > record_file.slots || record_file_slot(rrn)[0] != 1U)
        return -61;
    if (capacity < record_file.rcdlen) return -75;
    const uint8_t *slot = record_file_slot(rrn);
    for (uint32_t n = 0; n < record_file.rcdlen; ++n) out[n] = (char)slot[1U + n];
    return (int)record_file.rcdlen;
}

/*
 * The layout of a file for MI call 20: record length, key length, (2
 * bytes each, big-endian), flags (bit 0 the key is unique, bit 1 a logical
 * file, bit 2 numeric key fields sort by value), field count, slot count
 * (2 bytes), then 16 bytes per field: name (10), type, length, offset (2),
 * decimal places, and the field's place in the key (from 1, + 0x80 when
 * descending; 0 when not a key field). Returns the field count, or -75 if
 * `capacity` cannot hold it all.
 */
int record_file_describe_as(uint32_t user_id, const char *name, uint32_t length,
                            uint8_t *out, uint32_t capacity)
{
    int result = record_file_load_as(user_id, name, length);
    if (result != 0) return result;
    uint32_t count = record_file_field_count();
    if (capacity < 8U + 16U * count) return -75;
    out[0] = (uint8_t)(record_file.rcdlen >> 8);
    out[1] = (uint8_t)record_file.rcdlen;
    out[2] = (uint8_t)(record_file.keylen >> 8);
    out[3] = (uint8_t)record_file.keylen;
    out[4] = (uint8_t)((key_count != 0 && key_unique ? 1U : 0U) | (via_logical ? 2U : 0U) |
                       (file_version >= 4U ? 4U : 0U));
    out[5] = (uint8_t)count;
    /* slot count (2026-12-07): lets a program tell a deleted record from the end */
    out[6] = (uint8_t)(record_file.slots >> 8);
    out[7] = (uint8_t)record_file.slots;
    for (uint32_t i = 0; i < count; ++i) {
        const char *field_name = 0;
        char type = 0;
        uint32_t field_length = 0, offset = 0;
        record_file_field(i, &field_name, &type, &field_length, &offset);
        uint8_t *entry = out + 8U + 16U * i;
        for (uint32_t n = 0; n < 10U; ++n) entry[n] = (uint8_t)field_name[n];
        entry[10] = (uint8_t)type;
        entry[11] = (uint8_t)field_length;
        entry[12] = (uint8_t)(offset >> 8);
        entry[13] = (uint8_t)offset;
        entry[14] = (uint8_t)field_places[i];
        entry[15] = file_version >= 4U ? (uint8_t)record_file_field_key(i) : 0U;
    }
    return (int)count;
}

int record_file_read_as(uint32_t user_id, const char *name, uint32_t length,
                        uint32_t rrn, char *out, uint32_t capacity)
{
    int result = record_file_load_as(user_id, name, length);
    return result != 0 ? result : copy_record(rrn, out, capacity);
}

/*
 * The live record a positioning operation finds in the loaded file (see
 * OPEN400I_RECORD_FIRST ... in open400i_abi.h), or 0. `key` holds the key
 * fields one after another, compared over the first `parts` of them (0:
 * all); NEXT and PREV take the full key of the record at `from` and step
 * from there, so the record may have been deleted meanwhile. A file without
 * a key is in RRN order (FIRST, LAST, NEXT, PREV only).
 */
uint32_t record_file_position(uint32_t op, const uint8_t *key, uint32_t parts, uint32_t from)
{
    int want_last = op == OPEN400I_RECORD_LAST || op == OPEN400I_RECORD_LE ||
                    op == OPEN400I_RECORD_LT || op == OPEN400I_RECORD_PREV;
    uint32_t best = 0;
    for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn) {
        const uint8_t *slot = record_file_slot(rrn);
        if (slot[0] != 1U) continue;
        int c = op == OPEN400I_RECORD_FIRST || op == OPEN400I_RECORD_LAST ? 0
              : compare_with_key(slot, key,
                                 op == OPEN400I_RECORD_NEXT || op == OPEN400I_RECORD_PREV ? 0U : parts);
        int ok;
        switch (op) {
        case OPEN400I_RECORD_FIRST: case OPEN400I_RECORD_LAST: ok = 1; break;
        case OPEN400I_RECORD_EQ: ok = c == 0; break;
        case OPEN400I_RECORD_GE: ok = c >= 0; break;
        case OPEN400I_RECORD_GT: ok = c > 0; break;
        case OPEN400I_RECORD_LE: ok = c <= 0; break;
        case OPEN400I_RECORD_LT: ok = c < 0; break;
        case OPEN400I_RECORD_NEXT: ok = c > 0 || (c == 0 && rrn > from); break;
        case OPEN400I_RECORD_PREV: ok = c < 0 || (c == 0 && rrn < from); break;
        default: return 0;
        }
        if (!ok) continue;
        if (best == 0) {
            best = rrn;
        } else {
            int order = record_file_order_compare(rrn, best);
            if (want_last ? order > 0 : order < 0) best = rrn;
        }
    }
    return best;
}

/*
 * MI call RECORD_POSITION: loads the file (physical or logical), runs
 * record_file_position with the key blank-padded to the length of the
 * first `parts` key fields, copies the record found and returns its RRN.
 * -61 when there is none; -22 for a key operation on a file without a key,
 * a key that is too long, or an unknown operation.
 */
int record_file_position_as(uint32_t user_id, const char *name, uint32_t length,
                            uint32_t op, uint32_t parts, const char *key, uint32_t key_length,
                            uint32_t from, char *out, uint32_t capacity)
{
    int result = record_file_load_as(user_id, name, length);
    if (result != 0) return result;
    if (op < OPEN400I_RECORD_FIRST || op > OPEN400I_RECORD_PREV) return -22;
    int keyed_op = op >= OPEN400I_RECORD_EQ && op <= OPEN400I_RECORD_LT;
    if (keyed_op && key_count == 0) return -22;
    if (parts > key_count) return -22;
    if (op == OPEN400I_RECORD_NEXT || op == OPEN400I_RECORD_PREV) parts = 0;
    uint32_t wanted_length = 0;
    for (uint32_t i = 0; i < (parts == 0 ? key_count : parts); ++i)
        wanted_length += key_parts[i].length;
    if (key_length > wanted_length) return -22;
    static uint8_t wanted[OPEN400I_RECORD_MAX_LENGTH];
    if ((op == OPEN400I_RECORD_NEXT || op == OPEN400I_RECORD_PREV) && key_length == 0) {
        /* No key given: step from the record at `from`, which must be live. */
        if (from == 0 || from > record_file.slots || record_file_slot(from)[0] != 1U)
            return -61;
        record_file_key_of(record_file_slot(from), wanted);
    } else {
        for (uint32_t n = 0; n < wanted_length; ++n)
            wanted[n] = n < key_length ? (uint8_t)key[n] : (uint8_t)' ';
    }
    uint32_t rrn = record_file_position(op, wanted, parts, from);
    if (rrn == 0) return -61;
    result = copy_record(rrn, out, capacity);
    return result < 0 ? result : (int)rrn;
}

/*
 * Finds the record whose key is `key` (blank-padded to KEYLEN), copies it to
 * out, and returns its RRN.
 */
int record_file_read_key_as(uint32_t user_id, const char *name, uint32_t length,
                            const char *key, uint32_t key_length,
                            char *out, uint32_t capacity)
{
    int result = record_file_load_as(user_id, name, length);
    if (result != 0) return result;
    if (record_file.keylen == 0 || key_length > record_file.keylen) return -22;
    static uint8_t wanted[OPEN400I_RECORD_MAX_LENGTH];
    for (uint32_t n = 0; n < record_file.keylen; ++n)
        wanted[n] = n < key_length ? (uint8_t)key[n] : (uint8_t)' ';
    uint32_t rrn = record_file_position(OPEN400I_RECORD_EQ, wanted, 0U, 0U);
    if (rrn == 0) return -61;
    result = copy_record(rrn, out, capacity);
    return result < 0 ? result : (int)rrn;
}

/*
 * The live record with the smallest key greater than `key` (blank-padded;
 * key_length 0 means "from the start"): copies it and returns its RRN, or
 * -61 after the last key. Lets a program read a keyed file in key order.
 */
int record_file_read_next_as(uint32_t user_id, const char *name, uint32_t length,
                             const char *key, uint32_t key_length,
                             char *out, uint32_t capacity)
{
    int result = record_file_load_as(user_id, name, length);
    if (result != 0) return result;
    if (record_file.keylen == 0 || key_length > record_file.keylen) return -22;
    static uint8_t after[OPEN400I_RECORD_MAX_LENGTH];
    for (uint32_t n = 0; n < record_file.keylen; ++n)
        after[n] = n < key_length ? (uint8_t)key[n] : (uint8_t)' ';
    uint32_t rrn = record_file_position(key_length == 0 ? OPEN400I_RECORD_FIRST
                                                        : OPEN400I_RECORD_GT, after, 0U, 0U);
    if (rrn == 0) return -61;
    result = copy_record(rrn, out, capacity);
    return result < 0 ? result : (int)rrn;
}

/* Replaces live record rrn (blank-padded); 0 on success. */
int record_file_update_as(uint32_t user_id, const char *name, uint32_t length,
                          uint32_t rrn, const char *data, uint32_t data_length)
{
    int result = record_file_load_as(user_id, name, length);
    if (result != 0) return result;
    if (rrn == 0 || rrn > record_file.slots || record_file_slot(rrn)[0] != 1U) return -61;
    uint32_t holder = record_lock_holder(name, length, rrn);
    if (holder != 0 && holder != open400i_job_now()) return -16; /* locked */
    if (data_length > record_file.rcdlen) return -90;
    uint8_t *slot = record_file_slot(rrn);
    for (uint32_t n = 0; n < record_file.rcdlen; ++n)
        slot[1U + n] = n < data_length ? (uint8_t)data[n] : (uint8_t)' ';
    if (record_file_check_fields(slot) != 0) return -22;
    if (record_file_find_key(slot, rrn) != 0) return -17;
    result = record_file_save_as(user_id, name, length);
    if (result == 0) record_lock_release(name, length, rrn, open400i_job_now());
    return result;
}

/* Deletes live record rrn; its RRN is not reused. 0 on success. */
int record_file_delete_as(uint32_t user_id, const char *name, uint32_t length,
                          uint32_t rrn)
{
    int result = record_file_load_as(user_id, name, length);
    if (result != 0) return result;
    if (rrn == 0 || rrn > record_file.slots || record_file_slot(rrn)[0] != 1U) return -61;
    uint32_t holder = record_lock_holder(name, length, rrn);
    if (holder != 0 && holder != open400i_job_now()) return -16; /* locked */
    record_file_slot(rrn)[0] = 0U;
    result = record_file_save_as(user_id, name, length);
    if (result == 0) record_lock_release(name, length, rrn, open400i_job_now());
    return result;
}

/* Appends a record (blank-padded); returns its RRN. */
int record_file_add_as(uint32_t user_id, const char *name, uint32_t length,
                       const char *data, uint32_t data_length)
{
    int result = record_file_load_as(user_id, name, length);
    if (result != 0) return result;
    if (data_length > record_file.rcdlen) return -90;
    if (record_file.slots >= record_file_capacity(record_file.rcdlen)) return -28;
    uint8_t *slot = record_file_slot(record_file.slots + 1U);
    for (uint32_t n = 0; n < record_file.rcdlen; ++n)
        slot[1U + n] = n < data_length ? (uint8_t)data[n] : (uint8_t)' ';
    slot[0] = 1U;
    if (record_file_check_fields(slot) != 0) return -22;
    if (record_file_find_key(slot, 0U) != 0) return -17;
    ++record_file.slots;
    result = record_file_save_as(user_id, name, length);
    return result != 0 ? result : (int)record_file.slots;
}

/*
 * Turns a loaded O4PF0003 file into O4PF0004 with the same records and the
 * same (unique, leading) key. 0, or -28 if the larger header does not fit.
 */
static int upgrade_to_v4(void)
{
    uint32_t count = field_total;
    uint32_t old_header = record_file.header;
    uint32_t header = v4_header(count, 0);
    uint32_t body = record_file.slots * (1U + record_file.rcdlen);
    if (header + body + 4U > OPEN400I_OBJECT_LARGE_MAX_BYTES) return -28;
    static uint8_t fields[OPEN400I_RECORD_MAX_FIELDS * FIELD_BYTES];
    for (uint32_t i = 0; i < count * FIELD_BYTES; ++i) fields[i] = file_buffer[HEADER_V3_BASE + i];
    uint32_t keylen = record_file.keylen, own_keys = 0, at = 0;
    while (keylen != 0 && own_keys < count && at < keylen) at += fields[own_keys++ * FIELD_BYTES + 11U];
    copy_bytes(file_buffer + header, file_buffer + old_header, body);
    for (uint32_t i = 8; i < HEADER_V4_BASE; ++i) file_buffer[i] = 0;
    file_buffer[7] = '4';
    put_be32(file_buffer + 8, record_file.rcdlen);
    put_be32(file_buffer + 12, record_file.slots);
    put_be32(file_buffer + 16, keylen);
    put_be32(file_buffer + 20, count);
    put_be32(file_buffer + 24, own_keys);
    put_be32(file_buffer + 28, own_keys != 0 ? 1U : 0U);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *field = file_buffer + HEADER_V4_BASE + i * FIELD4_BYTES;
        for (uint32_t n = 0; n < FIELD_BYTES; ++n) field[n] = fields[i * FIELD_BYTES + n];
        for (uint32_t n = FIELD_BYTES; n < FIELD4_BYTES; ++n) field[n] = 0;
    }
    uint8_t *keys = v4_keys();
    for (uint32_t i = 0; i < KEY4_BYTES; ++i) keys[i] = (uint8_t)(i < own_keys ? i : 0U);
    record_file.header = header;
    parse_layout();
    return 0;
}

/*
 * CRTLF / CREATE INDEX: a logical file `name` over the physical file
 * `physical` with fields, keyed on `count` (1-8) of its fields (names,
 * 10 bytes each, uppercase, blank-padded; descending[i] for a descending
 * field), unique or not. The physical file records it (at most
 * OPEN400I_RECORD_MAX_LOGICALS), so writes through any file keep a unique
 * key unique and the physical file cannot be deleted first. An O4PF0003
 * file becomes O4PF0004. Returns 0; -22 for an unknown field or a bad
 * count; -74 for a file without fields, a logical file, or damage; -17 if
 * existing records repeat a unique key (*clash is one of them); -28 when
 * there is no room; or an object-store error. The caller checks that no
 * object is named `name`.
 */
int record_file_create_logical_as(uint32_t user_id, const char *name, uint32_t length,
                                  const char *physical, uint32_t physical_len,
                                  const char *names, const uint8_t *descending,
                                  uint32_t count, int unique, uint32_t *clash)
{
    *clash = 0;
    if (length == 0 || length >= OPEN400I_OBJECT_NAME_BYTES ||
        physical_len == 0 || physical_len >= OPEN400I_OBJECT_NAME_BYTES) return -22;
    int result = record_file_load_as(user_id, physical, physical_len);
    if (result != 0) return result;
    if (via_logical || field_total == 0) return -74;
    if (count < 1U || count > OPEN400I_RECORD_MAX_KEYS) return -22;
    uint8_t codes[OPEN400I_RECORD_MAX_KEYS];
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t used = 0;
        while (used < 10U && names[i * 10U + used] != ' ') ++used;
        int field = record_file_find_field(names + i * 10U, used);
        if (field < 0) return -22;
        codes[i] = (uint8_t)((uint32_t)field | (descending[i] ? 0x80U : 0U));
    }
    if (file_version == 3U) {
        result = upgrade_to_v4();
        if (result != 0) return result;
    }
    uint32_t logicals = v4_logical_count();
    uint32_t body = record_file.slots * (1U + record_file.rcdlen);
    if (logicals >= OPEN400I_RECORD_MAX_LOGICALS ||
        record_file.header + LOGICAL_BYTES + body + 4U > OPEN400I_OBJECT_LARGE_MAX_BYTES)
        return -28;
    if (unique) {
        for (uint32_t a = 1; a <= record_file.slots; ++a) {
            if (record_file_slot(a)[0] != 1U) continue;
            for (uint32_t b = a + 1U; b <= record_file.slots; ++b)
                if (record_file_slot(b)[0] == 1U &&
                    same_key(codes, count, record_file_slot(a), record_file_slot(b))) {
                    *clash = b;
                    return -17;
                }
        }
    }
    uint8_t *entry = v4_logical(logicals);
    copy_bytes(entry + LOGICAL_BYTES, entry, body);
    for (uint32_t n = 0; n < LOGICAL_BYTES; ++n) entry[n] = 0;
    for (uint32_t n = 0; n < OPEN400I_OBJECT_NAME_BYTES; ++n) {
        char c = n < length ? name[n] : ' ';
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        entry[n] = (uint8_t)c;
    }
    entry[32] = unique ? 1U : 0U;
    entry[33] = (uint8_t)count;
    for (uint32_t i = 0; i < count; ++i) entry[34U + i] = codes[i];
    put_be32(file_buffer + 32, logicals + 1U);
    record_file.header += LOGICAL_BYTES;
    parse_layout();
    result = record_file_save_as(user_id, physical, physical_len);
    if (result != 0) return result;
    /* The logical file object itself; on failure take the entry back out. */
    static uint8_t object[12U + OPEN400I_OBJECT_NAME_BYTES + 4U];
    static const char magic[] = "O4LF0001";
    for (uint32_t i = 0; i < 8U; ++i) object[i] = (uint8_t)magic[i];
    put_be32(object + 8, physical_len);
    for (uint32_t n = 0; n < physical_len; ++n) object[12U + n] = (uint8_t)physical[n];
    put_be32(object + 12U + physical_len, fnv1a(object, 12U + physical_len));
    result = object_store_put_as(user_id, name, length, object, 12U + physical_len + 4U);
    if (result != 0) {
        copy_bytes(entry, entry + LOGICAL_BYTES, body);
        put_be32(file_buffer + 32, logicals);
        record_file.header -= LOGICAL_BYTES;
        parse_layout();
        record_file_save_as(user_id, physical, physical_len);
        return result < 0 ? result : -5;
    }
    return 0;
}

/* Logical files over the loaded physical file (DSPDBR). */
uint32_t record_file_logical_count(void)
{
    return file_version == 4U && !via_logical ? v4_logical_count() : 0U;
}

/* Logical file `index`: its name (32 bytes, blank-padded), unique or not,
 * and its key as codes (field index, + 0x80 descending); returns the key
 * field count. */
uint32_t record_file_logical(uint32_t index, const char **name, int *unique,
                             const uint8_t **codes)
{
    const uint8_t *entry = v4_logical(index);
    *name = (const char *)entry;
    *unique = (entry[32] & 1U) != 0;
    *codes = entry + 34;
    return entry[33];
}

/*
 * Before an object is deleted (DLTOBJ, DROP TABLE, DROP INDEX), with the
 * system's authority: -26 for a physical file that still has logical files
 * over it; for a logical file, takes it out of its physical file's list
 * (a missing physical file is not an error). 0 when the delete may go on.
 */
int record_file_before_delete(const char *name, uint32_t length)
{
    int result = object_store_get_as(0U, name, length, file_buffer, sizeof(file_buffer));
    via_logical = 0;
    if (result < 16) return 0;
    if (file_buffer[0] == 'O' && file_buffer[1] == '4' && file_buffer[2] == 'P' &&
        file_buffer[3] == 'F' && file_buffer[7] == '4')
        return get_be32(file_buffer + 32) != 0 ? -26 : 0;
    if (!(file_buffer[2] == 'L' && file_buffer[3] == 'F') || !parse_logical_object(result))
        return 0;
    static char physical[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t physical_len = physical_length;
    for (uint32_t n = 0; n <= physical_len; ++n) physical[n] = physical_name[n];
    result = object_store_get_as(0U, physical, physical_len, file_buffer, sizeof(file_buffer));
    if (result < 0 || check_physical(result) != 0) return 0;
    int index = find_logical(name, length);
    if (index < 0) return 0;
    uint8_t *entry = v4_logical((uint32_t)index);
    uint8_t *end = record_file_slot(record_file.slots + 1U);
    copy_bytes(entry, entry + LOGICAL_BYTES, (uint32_t)(end - (entry + LOGICAL_BYTES)));
    put_be32(file_buffer + 32, v4_logical_count() - 1U);
    record_file.header -= LOGICAL_BYTES;
    parse_layout();
    result = record_file_save_as(0U, physical, physical_len);
    return result == 0 ? 0 : -5;
}

/*
 * Record locks (2026-12-10). A script job that reads a record with
 * RTVRCD ... LOCK(*YES) holds it until it changes or deletes it, releases
 * it (RLSRCD), locks another record of the same file, or ends. While it is
 * held, other jobs cannot change or delete that record (scripts wait for
 * it, SQL and programs are refused). Locks name the physical file, so a
 * logical file over it shares them. Jobs are the only holders: outside a
 * job (open400i_job_now() is 0) nothing is locked and nothing waits. The
 * table is in memory only; a restart drops it with the jobs.
 */
#define RECORD_LOCKS 16U

struct record_lock {
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t length;
    uint32_t rrn;
    uint32_t job; /* 0: a free entry */
};

static struct record_lock record_locks[RECORD_LOCKS];

static char lock_upper(char c)
{
    return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

/* The physical file of the loaded file `name` (a logical file's own). */
static void lock_target(const char **name, uint32_t *length)
{
    if (via_logical) {
        *name = physical_name;
        *length = physical_length;
    }
}

static int lock_same_file(const struct record_lock *lock, const char *name, uint32_t length)
{
    if (lock->job == 0 || lock->length != length) return 0;
    for (uint32_t n = 0; n < length; ++n)
        if (lock->name[n] != lock_upper(name[n])) return 0;
    return 1;
}

/* The job holding record rrn of the loaded file `name`, or 0. */
uint32_t record_lock_holder(const char *name, uint32_t length, uint32_t rrn)
{
    lock_target(&name, &length);
    for (uint32_t i = 0; i < RECORD_LOCKS; ++i)
        if (lock_same_file(&record_locks[i], name, length) && record_locks[i].rrn == rrn)
            return record_locks[i].job;
    return 0;
}

/* A job other than `job` holding any record of the loaded file, or 0. */
uint32_t record_lock_other_holder(const char *name, uint32_t length, uint32_t job)
{
    lock_target(&name, &length);
    for (uint32_t i = 0; i < RECORD_LOCKS; ++i)
        if (lock_same_file(&record_locks[i], name, length) && record_locks[i].job != job)
            return record_locks[i].job;
    return 0;
}

/* Releases job's lock on the loaded file `name` (rrn 0: whichever record). */
void record_lock_release(const char *name, uint32_t length, uint32_t rrn, uint32_t job)
{
    if (job == 0) return;
    lock_target(&name, &length);
    for (uint32_t i = 0; i < RECORD_LOCKS; ++i)
        if (lock_same_file(&record_locks[i], name, length) && record_locks[i].job == job &&
            (rrn == 0 || record_locks[i].rrn == rrn))
            record_locks[i].job = 0;
}

/*
 * job locks record rrn of the loaded file `name`, giving up the record of
 * that file it held before. 0, -16 if another job holds it, -28 if 16
 * records are locked already.
 */
int record_lock_take(const char *name, uint32_t length, uint32_t rrn, uint32_t job)
{
    uint32_t holder = record_lock_holder(name, length, rrn);
    if (holder != 0 && holder != job) return -16;
    record_lock_release(name, length, 0, job);
    lock_target(&name, &length);
    for (uint32_t i = 0; i < RECORD_LOCKS; ++i) {
        struct record_lock *lock = &record_locks[i];
        if (lock->job != 0) continue;
        for (uint32_t n = 0; n < length; ++n) lock->name[n] = lock_upper(name[n]);
        lock->length = length;
        lock->rrn = rrn;
        lock->job = job;
        return 0;
    }
    return -28;
}

/* Everything job holds, when it ends. */
void record_lock_release_job(uint32_t job)
{
    for (uint32_t i = 0; i < RECORD_LOCKS; ++i)
        if (record_locks[i].job == job) record_locks[i].job = 0;
}
