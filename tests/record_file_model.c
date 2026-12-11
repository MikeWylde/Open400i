/*
 * Host model test for kernel/record_file.c against a one-object fake store:
 * create, add, read by RRN and key, duplicate keys, limits, a failed write,
 * damage detection, and that an O4PF0001 file stays version 1; field
 * definitions (O4PF0003): checks, lookup, numeric fields, and damage.
 */
#include <stdio.h>
#include <string.h>

#include "open400i.h"
#include "open400i_abi.h"

static uint8_t stored[OPEN400I_OBJECT_LARGE_MAX_BYTES];
static uint32_t stored_length;
static int stored_present;
static int fail_next_put;

/* Record locks (2026-12-10): no script job runs here. */
uint32_t open400i_job_now(void) { return 0; }

int object_store_get_as(uint32_t user_id, const char *name, uint32_t name_length,
                        void *data, uint32_t capacity)
{
    (void)user_id;
    (void)name;
    (void)name_length;
    if (!stored_present) return -2;
    if (stored_length > capacity) return -7;
    memcpy(data, stored, stored_length);
    return (int)stored_length;
}

int object_store_put_as(uint32_t user_id, const char *name, uint32_t name_length,
                        const void *data, uint32_t data_length)
{
    (void)user_id;
    (void)name;
    (void)name_length;
    if (fail_next_put) {
        fail_next_put = 0;
        return -5;
    }
    memcpy(stored, data, data_length);
    stored_length = data_length;
    stored_present = 1;
    return 0;
}

#define CHECK(condition, code, message)  \
    do {                                 \
        if (!(condition)) {              \
            puts(message);               \
            return code;                 \
        }                                \
    } while (0)

static const char f[] = "DEMO/F";
#define FN f, (uint32_t)(sizeof(f) - 1U)

int main(void)
{
    char out[OPEN400I_RECORD_MAX_LENGTH];
    CHECK(record_file_load_as(1000U, FN) == -2, 1, "missing file was not reported");
    record_file_start(8U, 3U);
    CHECK(record_file_save_as(1000U, FN) == 0 && stored_length == 24U &&
          memcmp(stored, "O4PF0002", 8) == 0, 2, "keyed file header is wrong");
    CHECK(record_file_add_as(1000U, FN, "BBBone", 6U) == 1 &&
          record_file_add_as(1000U, FN, "AAAtwo", 6U) == 2, 3, "adds failed");
    CHECK(record_file_add_as(1000U, FN, "AAAdup", 6U) == -17 &&
          record_file_add_as(1000U, FN, "123456789", 9U) == -90, 4,
          "duplicate key or long data was accepted");
    CHECK(record_file_read_as(1000U, FN, 1U, out, sizeof(out)) == 8 &&
          memcmp(out, "BBBone  ", 8) == 0, 5, "read by RRN is wrong");
    CHECK(record_file_read_key_as(1000U, FN, "AAA", 3U, out, sizeof(out)) == 2 &&
          memcmp(out, "AAAtwo  ", 8) == 0, 6, "read by key is wrong");
    CHECK(record_file_read_key_as(1000U, FN, "A", 1U, out, sizeof(out)) == -61 &&
          record_file_read_key_as(1000U, FN, "AAAA", 4U, out, sizeof(out)) == -22 &&
          record_file_read_as(1000U, FN, 3U, out, sizeof(out)) == -61 &&
          record_file_read_as(1000U, FN, 0U, out, sizeof(out)) == -61 &&
          record_file_read_as(1000U, FN, 1U, out, 7U) == -75, 7,
          "a missing record, long key or short buffer was not refused");
    fail_next_put = 1;
    CHECK(record_file_add_as(1000U, FN, "CCC", 3U) == -5 &&
          record_file_load_as(1000U, FN) == 0 && record_file.slots == 2U, 8,
          "failed write changed the stored file");
    uint32_t capacity = record_file_capacity(8U);
    for (uint32_t i = 2; i < capacity; ++i) {
        char key[3] = {(char)('C' + i / 676U), (char)('A' + i / 26U % 26U),
                       (char)('A' + i % 26U)};
        CHECK(record_file_add_as(1000U, FN, key, 3U) == (int)(i + 1U), 9, "fill failed");
    }
    CHECK(capacity == 14560U && record_file_add_as(1000U, FN, "ZZZ", 3U) == -28, 10,
          "full file accepted another record");
    /* Key order, update and delete (on a fresh keyed file). */
    record_file_start(8U, 3U);
    CHECK(record_file_save_as(1000U, FN) == 0 &&
          record_file_add_as(1000U, FN, "BBBb", 4U) == 1 &&
          record_file_add_as(1000U, FN, "AAAa", 4U) == 2 &&
          record_file_add_as(1000U, FN, "CCCc", 4U) == 3, 13, "second fill failed");
    CHECK(record_file_read_next_as(1000U, FN, "", 0U, out, sizeof(out)) == 2 &&
          record_file_read_next_as(1000U, FN, "AAA", 3U, out, sizeof(out)) == 1 &&
          record_file_read_next_as(1000U, FN, "B", 1U, out, sizeof(out)) == 1 &&
          record_file_read_next_as(1000U, FN, "BBB", 3U, out, sizeof(out)) == 3 &&
          record_file_read_next_as(1000U, FN, "CCC", 3U, out, sizeof(out)) == -61, 14,
          "key order is wrong");
    CHECK(record_file_update_as(1000U, FN, 1U, "BBBnew", 6U) == 0 &&
          record_file_read_as(1000U, FN, 1U, out, sizeof(out)) == 8 &&
          memcmp(out, "BBBnew  ", 8) == 0 &&
          record_file_update_as(1000U, FN, 1U, "AAAx", 4U) == -17 &&
          record_file_update_as(1000U, FN, 1U, "123456789", 9U) == -90 &&
          record_file_update_as(1000U, FN, 9U, "x", 1U) == -61 &&
          record_file_read_as(1000U, FN, 1U, out, sizeof(out)) == 8 &&
          memcmp(out, "BBBnew  ", 8) == 0, 15, "update is wrong");
    CHECK(record_file_delete_as(1000U, FN, 2U) == 0 &&
          record_file_delete_as(1000U, FN, 2U) == -61 &&
          record_file_read_next_as(1000U, FN, "", 0U, out, sizeof(out)) == 1 &&
          record_file_add_as(1000U, FN, "AAAa", 4U) == 4, 16,
          "delete is wrong (or its key was not freed, or its RRN was reused)");
    stored[30] ^= 1U;
    CHECK(record_file_load_as(1000U, FN) == -74, 11, "damaged file was accepted");
    record_file_start(5U, 0U);
    CHECK(record_file_save_as(1000U, FN) == 0 && stored_length == 20U &&
          memcmp(stored, "O4PF0001", 8) == 0 &&
          record_file_add_as(1000U, FN, "hello", 5U) == 1 &&
          stored[7] == '1' &&
          record_file_read_key_as(1000U, FN, "h", 1U, out, sizeof(out)) == -22, 12,
          "unkeyed file is wrong");
    /* Field definitions (O4PF0003, 2026-12-06). */
    static const char names[] = "ITEM      QTY       NOTE      ";
    static const char types[] = "ASA";
    static const uint8_t lengths[] = {4U, 3U, 5U};
    CHECK(!record_file_fields_ok(0U, names, types, lengths, 0U) &&
          !record_file_fields_ok(3U, names, "AXA", lengths, 0U) &&
          !record_file_fields_ok(3U, names, types, (const uint8_t[]){4U, 10U, 5U}, 0U) &&
          !record_file_fields_ok(3U, names, types, lengths, 4U) &&
          !record_file_fields_ok(2U, "ITEM      ITEM      ", "AA", lengths, 0U) &&
          !record_file_fields_ok(1U, "1BAD      ", "A", lengths, 0U) &&
          !record_file_fields_ok(1U, "A B       ", "A", lengths, 0U) &&
          !record_file_fields_ok(2U, "A         B         ", "AA",
                                 (const uint8_t[]){100U, 29U}, 0U) &&
          record_file_fields_ok(3U, names, types, lengths, 1U), 17,
          "field definition checks are wrong");
    record_file_start_fields(3U, names, types, lengths, 1U);
    CHECK(record_file.rcdlen == 12U && record_file.keylen == 4U &&
          record_file_save_as(1000U, FN) == 0 && memcmp(stored, "O4PF0003", 8) == 0 &&
          stored_length == 24U + 36U + 4U && record_file_load_as(1000U, FN) == 0 &&
          record_file_field_count() == 3U && record_file.header == 60U, 18,
          "field file header is wrong");
    const char *field_name = 0;
    char field_type = 0;
    uint32_t field_length = 0, field_offset = 0;
    record_file_field(2U, &field_name, &field_type, &field_length, &field_offset);
    CHECK(memcmp(field_name, "NOTE      ", 10) == 0 && field_type == 'A' &&
          field_length == 5U && field_offset == 7U &&
          record_file_find_field("qty", 3U) == 1 && record_file_find_field("QT", 2U) == -1 &&
          record_file_find_field("NOTEXXXXXXX", 11U) == -1, 19, "field lookup is wrong");
    CHECK(record_file_add_as(1000U, FN, "BOLT005nuts", 11U) == 1 &&
          record_file_add_as(1000U, FN, "NUT -12", 7U) == 2 &&
          record_file_add_as(1000U, FN, "PIN  12", 7U) == -22 &&
          record_file_add_as(1000U, FN, "PIN 1-2", 7U) == -22 &&
          record_file_add_as(1000U, FN, "PIN ---", 7U) == -22 &&
          record_file_add_as(1000U, FN, "BOLT999", 7U) == -17 &&
          record_file_update_as(1000U, FN, 1U, "BOLTabc", 7U) == -22 &&
          record_file_update_as(1000U, FN, 1U, "BOLT007", 7U) == 0 &&
          record_file_read_key_as(1000U, FN, "NUT", 3U, out, sizeof(out)) == 2, 20,
          "numeric field or key checks are wrong");
    stored[24U + 10U] = 'X'; /* field type X: damaged, even with a good checksum */
    {
        uint32_t body = stored_length - 4U, hash = 2166136261U;
        for (uint32_t i = 0; i < body; ++i) { hash ^= stored[i]; hash *= 16777619U; }
        for (uint32_t i = 0; i < 4U; ++i) stored[body + i] = (uint8_t)(hash >> (24U - 8U * i));
    }
    CHECK(record_file_load_as(1000U, FN) == -74, 21, "bad field type was accepted");
    stored[24U + 10U] = 'A';
    stored[19] = 5U; /* key length 5: not a run of whole fields */
    {
        uint32_t body = stored_length - 4U, hash = 2166136261U;
        for (uint32_t i = 0; i < body; ++i) { hash ^= stored[i]; hash *= 16777619U; }
        for (uint32_t i = 0; i < 4U; ++i) stored[body + i] = (uint8_t)(hash >> (24U - 8U * i));
    }
    CHECK(record_file_load_as(1000U, FN) == -74, 22, "key splitting a field was accepted");
    /* Dates (2026-12-06): every day of 0001-01-01..9999-12-31 round-trips. */
    {
        char text[11] = {0};
        int32_t back = -1, previous_year = 0;
        for (int32_t day = 0; day <= 3652058; ++day) {
            CHECK(open400i_date_format(day, text) && open400i_date_parse(text, &back) &&
                  back == day, 23, "a date did not round-trip");
            int32_t year = (text[0] - '0') * 1000 + (text[1] - '0') * 100 +
                           (text[2] - '0') * 10 + (text[3] - '0');
            CHECK(year == previous_year || year == previous_year + 1, 24, "years skip");
            previous_year = year;
        }
        CHECK(strcmp(text, "9999-12-31") == 0 && !open400i_date_format(3652059, text) &&
              !open400i_date_format(-1, text), 25, "date range ends are wrong");
        CHECK(open400i_date_parse("1970-01-01", &back) && back == 719162 &&
              open400i_date_parse("2000-02-29", &back) && open400i_date_parse("2024-02-29", &back) &&
              !open400i_date_parse("1900-02-29", &back) && !open400i_date_parse("2023-02-29", &back) &&
              !open400i_date_parse("2026-04-31", &back) && !open400i_date_parse("2026-13-01", &back) &&
              !open400i_date_parse("0000-01-01", &back) && !open400i_date_parse("2026-1-01x", &back) &&
              !open400i_date_parse("2026/12/06", &back) && !open400i_date_parse("2026-12-00", &back),
              26, "date validation is wrong");
    }
    {
        static const char names[] = "ITEM      DUE       ";
        static const char types[] = {'A', 'L'};
        static const uint8_t lengths[] = {4U, 10U};
        static const uint8_t bad_lengths[] = {4U, 8U};
        CHECK(record_file_fields_ok(2U, names, types, lengths, 1U) &&
              !record_file_fields_ok(2U, names, types, bad_lengths, 1U), 27,
              "an L field must be exactly 10 long");
        memset(stored, 0, sizeof(stored));
        stored_present = 0;
        record_file_start_fields(2U, names, types, lengths, 1U);
        CHECK(record_file_save_as(1000U, FN) == 0 && record_file_load_as(1000U, FN) == 0, 28,
              "file with a date field did not save and load");
        CHECK(record_file_add_as(1000U, FN, "BOLT2026-12-06", 14U) == 1 &&
              record_file_add_as(1000U, FN, "NUT 2026-02-30", 14U) == -22 &&
              record_file_add_as(1000U, FN, "WASH          ", 14U) == -22 &&
              record_file_read_key_as(1000U, FN, "BOLT", 4U, out, sizeof(out)) == 1 &&
              memcmp(out, "BOLT2026-12-06", 14U) == 0, 29, "date field checks are wrong");
    }
    /* Times (2026-12-06): every second of the day round-trips. */
    {
        char text[9] = {0};
        int32_t back = -1;
        for (int32_t second = 0; second < 86400; ++second)
            CHECK(open400i_time_format(second, text) && open400i_time_parse(text, &back) &&
                  back == second, 30, "a time did not round-trip");
        CHECK(strcmp(text, "23:59:59") == 0 && !open400i_time_format(86400, text) &&
              !open400i_time_format(-1, text) && !open400i_time_parse("24:00:00", &back) &&
              !open400i_time_parse("12:60:00", &back) && !open400i_time_parse("12:00:60", &back) &&
              !open400i_time_parse("12.00.00", &back) && !open400i_time_parse("1:00:000", &back),
              31, "time validation is wrong");
        static const char names[] = "ITEM      AT        ";
        static const char types[] = {'A', 'T'};
        static const uint8_t lengths[] = {4U, 8U};
        static const uint8_t bad_lengths[] = {4U, 10U};
        CHECK(record_file_fields_ok(2U, names, types, lengths, 1U) &&
              !record_file_fields_ok(2U, names, types, bad_lengths, 1U), 32,
              "a T field must be exactly 8 long");
        memset(stored, 0, sizeof(stored));
        stored_present = 0;
        record_file_start_fields(2U, names, types, lengths, 1U);
        CHECK(record_file_save_as(1000U, FN) == 0 && record_file_load_as(1000U, FN) == 0 &&
              record_file_add_as(1000U, FN, "BOLT23:59:59", 12U) == 1 &&
              record_file_add_as(1000U, FN, "NUT 24:00:00", 12U) == -22 &&
              record_file_add_as(1000U, FN, "WASH        ", 12U) == -22, 33,
              "time field checks are wrong");
    }
    /* Timestamps (2026-12-06). */
    {
        char text[20] = {0};
        int64_t back = -1;
        CHECK(open400i_timestamp_parse("2026-12-06-23.59.59", &back) &&
              open400i_timestamp_format(back + 1, text) &&
              strcmp(text, "2026-12-07-00.00.00") == 0 &&
              open400i_timestamp_parse("0001-01-01-00.00.00", &back) && back == 0 &&
              !open400i_timestamp_format(-1, text) &&
              open400i_timestamp_parse("9999-12-31-23.59.59", &back) &&
              !open400i_timestamp_format(back + 1, text) &&
              !open400i_timestamp_parse("2026-12-06 23.59.59", &back) &&
              !open400i_timestamp_parse("2026-12-06-23:59:59", &back) &&
              !open400i_timestamp_parse("2026-02-29-12.00.00", &back) &&
              !open400i_timestamp_parse("2026-12-06-24.00.00", &back), 34,
              "timestamp validation is wrong");
        for (int64_t s = 63900000000LL; s < 63900000000LL + 200000LL; s += 7)
            CHECK(open400i_timestamp_format(s, text) && open400i_timestamp_parse(text, &back) &&
                  back == s, 35, "a timestamp did not round-trip");
        static const char names[] = "ITEM      AT        ";
        static const char types[] = {'A', 'Z'};
        static const uint8_t lengths[] = {4U, 19U};
        static const uint8_t bad_lengths[] = {4U, 8U};
        CHECK(record_file_fields_ok(2U, names, types, lengths, 1U) &&
              !record_file_fields_ok(2U, names, types, bad_lengths, 1U), 36,
              "a Z field must be exactly 19 long");
        memset(stored, 0, sizeof(stored));
        stored_present = 0;
        record_file_start_fields(2U, names, types, lengths, 1U);
        CHECK(record_file_save_as(1000U, FN) == 0 && record_file_load_as(1000U, FN) == 0 &&
              record_file_add_as(1000U, FN, "BOLT2026-12-06-10.30.00", 23U) == 1 &&
              record_file_add_as(1000U, FN, "NUT 2026-12-06-10:30:00", 23U) == -22 &&
              record_file_add_as(1000U, FN, "WASH                   ", 23U) == -22, 37,
              "timestamp field checks are wrong");
    }
    puts("Record file add, read, key order, update, delete, limit, rollback, fields, and damage checks OK");
    return 0;
}
