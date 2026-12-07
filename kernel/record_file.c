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
 * input (such as a key for an unkeyed file).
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
 * On a failed write the stored file is unchanged; memory is reloaded by the
 * next call, so nothing here needs rolling back.
 */
#include "open400i.h"
#include "open400i_abi.h"

#define HEADER_V1_BYTES 16U
#define HEADER_V2_BYTES 20U
#define HEADER_V3_BASE 24U
#define FIELD_BYTES 12U

static uint8_t file_buffer[OPEN400I_OBJECT_LARGE_MAX_BYTES];
/* No pointer in the initializer: SLOF may load the kernel away from its link
 * address and initialized data is not relocated (found 2026-12-06: `data`
 * held the link-time address). Use record_file_bytes(). */
struct open400i_record_file record_file = { 0, 0, 0, HEADER_V1_BYTES, 0 };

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

uint32_t record_file_capacity(uint32_t rcdlen)
{
    return (OPEN400I_OBJECT_LARGE_MAX_BYTES - record_file.header - 4U) / (1U + rcdlen);
}

uint8_t *record_file_slot(uint32_t rrn)
{
    return file_buffer + record_file.header + (rrn - 1U) * (1U + record_file.rcdlen);
}

int record_file_key_compare(const uint8_t *left, const uint8_t *right)
{
    for (uint32_t i = 1; i <= record_file.keylen; ++i)
        if (left[i] != right[i]) return left[i] < right[i] ? -1 : 1;
    return 0;
}

uint32_t record_file_find_key(const uint8_t *slot, uint32_t except)
{
    for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn)
        if (rrn != except && record_file_slot(rrn)[0] == 1U &&
            record_file_key_compare(record_file_slot(rrn), slot) == 0) return rrn;
    return 0;
}

uint32_t record_file_field_count(void)
{
    return record_file.header > HEADER_V2_BYTES ? get_be32(file_buffer + 20) : 0U;
}

/*
 * Field `index` (from 0) of the loaded file: name (10 bytes, blank-padded,
 * not terminated), type 'A' or 'S', length, and offset in the record.
 */
void record_file_field(uint32_t index, const char **name, char *type,
                       uint32_t *length, uint32_t *offset)
{
    uint32_t at = 0;
    for (uint32_t i = 0; i <= index; ++i) {
        const uint8_t *field = file_buffer + HEADER_V3_BASE + i * FIELD_BYTES;
        if (i == index) {
            *name = (const char *)field;
            *type = (char)field[10];
            *length = field[11];
            *offset = at;
            return;
        }
        at += field[11];
    }
}

/* Returns the field named `name` (any case, up to 10 characters), or -1. */
int record_file_find_field(const char *name, uint32_t name_length)
{
    uint32_t count = record_file_field_count();
    for (uint32_t i = 0; i < count && name_length <= 10U && name_length != 0; ++i) {
        const uint8_t *field = file_buffer + HEADER_V3_BASE + i * FIELD_BYTES;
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
    record_file.slots = 0;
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
    record_file.slots = 0;
}

int record_file_load_as(uint32_t user_id, const char *name, uint32_t length)
{
    int result = object_store_get_as(user_id, name, length, file_buffer,
                                     sizeof(file_buffer));
    if (result < 0) return result;
    static const char magic[] = "O4PF000";
    int valid = result >= (int)(HEADER_V1_BYTES + 4U);
    for (uint32_t i = 0; valid && i < 7U; ++i)
        if (file_buffer[i] != (uint8_t)magic[i]) valid = 0;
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
        static char names[OPEN400I_RECORD_MAX_FIELDS * 10U];
        static char types[OPEN400I_RECORD_MAX_FIELDS];
        static uint8_t lengths[OPEN400I_RECORD_MAX_FIELDS];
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
                record_file.slots <= record_file_capacity(record_file.rcdlen);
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

int record_file_save_as(uint32_t user_id, const char *name, uint32_t length)
{
    uint32_t body = record_file.header + record_file.slots * (1U + record_file.rcdlen);
    put_be32(file_buffer + 8, record_file.rcdlen);
    put_be32(file_buffer + 12, record_file.slots);
    if (record_file.header >= HEADER_V2_BYTES) put_be32(file_buffer + 16, record_file.keylen);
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
 * The layout of a file for MI call 20: record length, key length, field
 * count (2 bytes each, big-endian), 2 zero bytes, then 16 bytes per field:
 * name (10), type, length, offset (2), 2 zero bytes. Returns the field
 * count, or -75 if `capacity` cannot hold it all.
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
    out[4] = 0;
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
        entry[14] = 0;
        entry[15] = 0;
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
    static uint8_t wanted[1U + OPEN400I_RECORD_MAX_LENGTH];
    for (uint32_t n = 0; n < record_file.keylen; ++n)
        wanted[1U + n] = n < key_length ? (uint8_t)key[n] : (uint8_t)' ';
    uint32_t rrn = record_file_find_key(wanted, 0U);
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
    static uint8_t after[1U + OPEN400I_RECORD_MAX_LENGTH];
    for (uint32_t n = 0; n < record_file.keylen; ++n)
        after[1U + n] = n < key_length ? (uint8_t)key[n] : (uint8_t)' ';
    uint32_t best = 0;
    for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn) {
        const uint8_t *slot = record_file_slot(rrn);
        if (slot[0] != 1U) continue;
        if (key_length != 0 && record_file_key_compare(slot, after) <= 0) continue;
        if (best == 0 || record_file_key_compare(slot, record_file_slot(best)) < 0)
            best = rrn;
    }
    if (best == 0) return -61;
    result = copy_record(best, out, capacity);
    return result < 0 ? result : (int)best;
}

/* Replaces live record rrn (blank-padded); 0 on success. */
int record_file_update_as(uint32_t user_id, const char *name, uint32_t length,
                          uint32_t rrn, const char *data, uint32_t data_length)
{
    int result = record_file_load_as(user_id, name, length);
    if (result != 0) return result;
    if (rrn == 0 || rrn > record_file.slots || record_file_slot(rrn)[0] != 1U) return -61;
    if (data_length > record_file.rcdlen) return -90;
    uint8_t *slot = record_file_slot(rrn);
    for (uint32_t n = 0; n < record_file.rcdlen; ++n)
        slot[1U + n] = n < data_length ? (uint8_t)data[n] : (uint8_t)' ';
    if (record_file_check_fields(slot) != 0) return -22;
    if (record_file.keylen != 0 && record_file_find_key(slot, rrn) != 0) return -17;
    return record_file_save_as(user_id, name, length);
}

/* Deletes live record rrn; its RRN is not reused. 0 on success. */
int record_file_delete_as(uint32_t user_id, const char *name, uint32_t length,
                          uint32_t rrn)
{
    int result = record_file_load_as(user_id, name, length);
    if (result != 0) return result;
    if (rrn == 0 || rrn > record_file.slots || record_file_slot(rrn)[0] != 1U) return -61;
    record_file_slot(rrn)[0] = 0U;
    return record_file_save_as(user_id, name, length);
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
    if (record_file.keylen != 0 && record_file_find_key(slot, 0U) != 0) return -17;
    ++record_file.slots;
    result = record_file_save_as(user_id, name, length);
    return result != 0 ? result : (int)record_file.slots;
}
