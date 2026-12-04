/* Host-side block-device model for object-store compaction and selector safety. */
#include "open400i.h"
#include "open400i_abi.h"
#include <stdio.h>
#include <string.h>

#define TEST_DISK_SECTORS 24576U
#define TEST_SECTOR_BYTES 512U
#define OBJECT_CAPACITY (32U * OPEN400I_OBJECT_LIST_ENTRY_BYTES)
#define OBJECT_SELECTOR_FIRST 16380U

static uint8_t test_disk[TEST_DISK_SECTORS][TEST_SECTOR_BYTES];
static uint32_t write_count;
static uint32_t fail_write_number;
static uint32_t tear_write_number;

int vscsi_store_read(uint32_t lba, void *buffer)
{
    if (lba >= TEST_DISK_SECTORS || buffer == NULL) return -1;
    memcpy(buffer, test_disk[lba], TEST_SECTOR_BYTES);
    return 0;
}

int vscsi_store_write(uint32_t lba, const void *buffer)
{
    ++write_count;
    if (lba >= TEST_DISK_SECTORS || buffer == NULL ||
        write_count == fail_write_number) return -1;
    if (write_count == tear_write_number) {
        /* Commit metadata extends past the first 8-byte magic field. */
        memcpy(test_disk[lba], buffer, 8U);
        return -1;
    }
    memcpy(test_disk[lba], buffer, TEST_SECTOR_BYTES);
    return 0;
}

static void encode_value(uint32_t value, uint8_t bytes[4])
{
    bytes[0] = (uint8_t)(value >> 24);
    bytes[1] = (uint8_t)(value >> 16);
    bytes[2] = (uint8_t)(value >> 8);
    bytes[3] = (uint8_t)value;
}

static uint64_t selector_generation(uint32_t slot)
{
    const uint8_t *selector = test_disk[OBJECT_SELECTOR_FIRST + slot];
    uint64_t generation = 0;
    for (uint32_t i = 8; i < 16; ++i)
        generation = (generation << 8) | selector[i];
    return generation;
}

static int expect_value(uint32_t expected)
{
    uint8_t actual[4] = {0};
    uint8_t expected_bytes[4];
    encode_value(expected, expected_bytes);
    int result = object_store_get("DEMO/COUNTER", 12, actual, sizeof(actual));
    if (result != 4 || memcmp(actual, expected_bytes, sizeof(actual)) != 0) {
        fprintf(stderr, "value check expected=%u result=%d actual=%02x%02x%02x%02x\n",
                expected, result, actual[0], actual[1], actual[2], actual[3]);
    }
    return result == 4 && memcmp(actual, expected_bytes, sizeof(actual)) == 0;
}

static int put_value(uint32_t value)
{
    uint8_t bytes[4];
    encode_value(value, bytes);
    return object_store_put("DEMO/COUNTER", 12, bytes, sizeof(bytes));
}

static int verify_interrupted_write(uint32_t offset, const char *description)
{
    memset(test_disk, 0, sizeof(test_disk));
    write_count = 0;
    fail_write_number = 0;
    tear_write_number = 0;
    if (object_store_init() != 0 ||
        object_store_put("BASE/KEEP", 9, "safe", 4) != 0) {
        fprintf(stderr, "%s setup failed\n", description);
        return 0;
    }

    /* A sector can be partly changed before the device reports an I/O error. */
    tear_write_number = write_count + offset;
    int result = object_store_put("BASE/LOST", 9, "torn", 4);
    tear_write_number = 0;
    if (result != -5 || object_store_init() < 0 ||
        object_store_get("BASE/KEEP", 9, (uint8_t[4]){0}, 4) != 4 ||
        object_store_get("BASE/LOST", 9, (uint8_t[4]){0}, 4) != -2) {
        fprintf(stderr, "%s was not safely ignored during recovery\n", description);
        return 0;
    }
    return 1;
}

static int verify_object_authority(void)
{
    memset(test_disk, 0, sizeof(test_disk));
    write_count = 0;
    fail_write_number = 0;
    tear_write_number = 0;
    uint8_t bytes[8] = {0};
    uint8_t listing[OBJECT_CAPACITY];
    if (object_store_init() != 0) return 0;
    object_store_set_job_group(10U);
    if (object_store_put_as(1000U, "STUDENT/NOTE", 12, "owned", 5) != 0 ||
        object_store_get_as(2000U, "STUDENT/NOTE", 12, bytes, sizeof(bytes)) != -13 ||
        object_store_put_as(2000U, "STUDENT/NOTE", 12, "other", 5) != -13 ||
        object_store_delete_as(2000U, "STUDENT/NOTE", 12) != -13 ||
        object_store_list_as(2000U, listing, sizeof(listing)) != 0 ||
        object_store_list_as(1000U, listing, sizeof(listing)) != 1 ||
        object_store_set_public_read_as(2000U, "STUDENT/NOTE", 12, 1) != -13 ||
        object_store_set_public_read_as(1000U, "STUDENT/NOTE", 12, 1) != 0 ||
        object_store_get_as(2000U, "STUDENT/NOTE", 12, bytes, sizeof(bytes)) != 5 ||
        object_store_list_as(2000U, listing, sizeof(listing)) != 1 ||
        object_store_put_as(2000U, "STUDENT/NOTE", 12, "other", 5) != -13 ||
        object_store_delete_as(2000U, "STUDENT/NOTE", 12) != -13 ||
        object_store_set_public_read_as(1000U, "STUDENT/NOTE", 12, 0) != 0 ||
        object_store_set_group_read_as(1000U, "STUDENT/NOTE", 12, 1) != 0 ||
        object_store_get_as(2000U, "STUDENT/NOTE", 12, bytes, sizeof(bytes)) != 5 ||
        object_store_get_as(0U, "STUDENT/NOTE", 12, bytes, sizeof(bytes)) != 5 ||
        memcmp(bytes, "owned", 5) != 0) {
        fputs("owner/public authority checks failed before compaction\n", stderr);
        return 0;
    }
    /* Rotate the bank and verify compaction keeps the access flag. */
    for (uint32_t i = 0; i < 1022U; ++i) {
        if (object_store_put_as(1000U, "STUDENT/NOTE", 12, "owned", 5) != 0) {
            fputs("authority-preserving compaction setup failed\n", stderr);
            return 0;
        }
    }
    if (object_store_get_as(2000U, "STUDENT/NOTE", 12, bytes, sizeof(bytes)) != 5 ||
        object_store_list_as(2000U, listing, sizeof(listing)) != 1) {
        fputs("group read did not survive compaction\n", stderr);
        return 0;
    }
    object_store_set_job_group(20U);
    if (object_store_get_as(2000U, "STUDENT/NOTE", 12, bytes, sizeof(bytes)) != -13) {
        fputs("different group unexpectedly read group-protected object\n", stderr);
        return 0;
    }
    if (object_store_init() < 0) return 0;
    object_store_set_job_group(10U);
    if (
        object_store_get_as(1000U, "STUDENT/NOTE", 12, bytes, sizeof(bytes)) != 5 ||
        memcmp(bytes, "owned", 5) != 0 ||
        object_store_get_as(2000U, "STUDENT/NOTE", 12, bytes, sizeof(bytes)) != 5 ||
        object_store_set_group_read_as(1000U, "STUDENT/NOTE", 12, 0) != 0) {
        fputs("owner authority or persisted identity failed\n", stderr);
        return 0;
    }
    object_store_set_job_group(20U);
    if (object_store_get_as(2000U, "STUDENT/NOTE", 12, bytes, sizeof(bytes)) != -13) {
        fputs("revoked group access remained available\n", stderr);
        return 0;
    }
    return 1;
}

int main(void)
{
    if (object_store_init() != 0) {
        fputs("mount of blank model disk failed\n", stderr);
        return 1;
    }
    for (uint32_t value = 0; value < 1024; ++value) {
        if (put_value(value) != 0) {
            fputs("initial object log fill failed\n", stderr);
            return 2;
        }
    }

    /* Fail the final bank selector write: the old selector must still win. */
    fail_write_number = write_count + 6U;
    if (put_value(1024) != -5) {
        fputs("injected selector failure was not reported\n", stderr);
        return 3;
    }
    fail_write_number = 0;
    if (object_store_init() < 0 || !expect_value(1023)) {
        fputs("old bank was not recoverable after failed compaction\n", stderr);
        return 4;
    }

    /* Compact into bank 1, fill it, then rotate back into bank 0. */
    if (put_value(1024) != 0) {
        fputs("first compaction failed\n", stderr);
        return 5;
    }
    if (object_store_init() < 0 || !expect_value(1024)) {
        fputs("first compacted bank failed its remount check\n", stderr);
        return 6;
    }
    for (uint32_t value = 1025; value <= 2046; ++value) {
        if (put_value(value) != 0) {
            fputs("post-compaction log fill failed\n", stderr);
            return 7;
        }
    }
    if (!expect_value(2046)) {
        fputs("latest update before second compaction was missing\n", stderr);
        return 8;
    }
    if (put_value(2047) != 0) {
        fputs("second compaction attempt failed\n", stderr);
        return 8;
    }
    if (!expect_value(2047)) {
        fputs("second compaction result was missing before remount\n", stderr);
        return 9;
    }
    int remount = object_store_init();
    if (remount < 0) {
        fputs("second-bank remount failed\n", stderr);
        return 10;
    }
    if (!expect_value(2047)) {
        fputs("latest value missing after second bank rotation\n", stderr);
        return 11;
    }

    /* A damaged newest selector must fall back to the prior committed bank. */
    uint8_t newest_selector[TEST_SECTOR_BYTES];
    uint32_t newest_slot = selector_generation(1U) > selector_generation(0U)
        ? 1U : 0U;
    memcpy(newest_selector, test_disk[OBJECT_SELECTOR_FIRST + newest_slot],
           sizeof(newest_selector));
    test_disk[OBJECT_SELECTOR_FIRST + newest_slot][20] ^= 0x80U;
    if (object_store_init() < 0 || !expect_value(2046)) {
        fputs("corrupt newest selector did not fall back to prior bank\n", stderr);
        return 16;
    }
    memcpy(test_disk[OBJECT_SELECTOR_FIRST + newest_slot], newest_selector,
           sizeof(newest_selector));
    if (object_store_init() < 0 || !expect_value(2047)) {
        fputs("restored selector did not remount latest bank\n", stderr);
        return 17;
    }

    uint8_t large_value[OPEN400I_OBJECT_MAX_BYTES];
    uint8_t large_readback[OPEN400I_OBJECT_MAX_BYTES];
    uint8_t too_large[OPEN400I_OBJECT_MAX_BYTES + 1U] = {0};
    for (uint32_t i = 0; i < sizeof(large_value); ++i)
        large_value[i] = (uint8_t)(i ^ 0xA7U);
    if (object_store_put("DEMO/EMPTY", 10, NULL, 0) != 0 ||
        object_store_get("DEMO/EMPTY", 10, NULL, 0) != 0 ||
        object_store_delete("DEMO/EMPTY", 10) != 0 ||
        object_store_put("DEMO/BIG", 8, large_value, sizeof(large_value)) != 0 ||
        object_store_get("DEMO/BIG", 8, large_readback, sizeof(large_readback)) !=
            (int)sizeof(large_value) ||
        memcmp(large_value, large_readback, sizeof(large_value)) != 0 ||
        object_store_delete("DEMO/BIG", 8) != 0 ||
        object_store_put("BAD//NAME", 9, large_value, 1) != -22 ||
        object_store_put("DEMO/COUNTER", 12, too_large, sizeof(too_large)) != -7 ||
        object_store_get("DEMO/MISSING", 12, large_readback,
                         sizeof(large_readback)) != -2 ||
        object_store_get("DEMO/COUNTER", 12, large_readback, 3) != -28) {
        fputs("object name, size, empty-value, or lookup edge case failed\n", stderr);
        return 12;
    }

    char extra_name[] = "DEMO/O00";
    uint8_t tiny_value = 0x5A;
    for (uint32_t i = 0; i < 31; ++i) {
        extra_name[6] = (char)('0' + i / 10U);
        extra_name[7] = (char)('0' + i % 10U);
        if (object_store_put(extra_name, 8, &tiny_value, 1) != 0) {
            fputs("object capacity fill failed\n", stderr);
            return 13;
        }
    }
    if (object_store_put("DEMO/OVER", 9, &tiny_value, 1) != -28) {
        fputs("object count limit was not enforced\n", stderr);
        return 14;
    }
    uint8_t list_buffer[OBJECT_CAPACITY];
    if (object_store_list(list_buffer, sizeof(list_buffer)) != 32 ||
        object_store_list(list_buffer, OPEN400I_OBJECT_LIST_ENTRY_BYTES) != -28 ||
        object_store_init() < 0 ||
        object_store_list(list_buffer, sizeof(list_buffer)) != 32 ||
        !expect_value(2047)) {
        fputs("full object list did not survive remount\n", stderr);
        return 15;
    }

    /* For a one-sector value, writes are payload, record header, then commit. */
    if (!verify_interrupted_write(1U, "interrupted payload") ||
        !verify_interrupted_write(3U, "interrupted commit"))
        return 18;
    if (!verify_object_authority()) return 19;

    puts("Object-store compaction, recovery, limits, and remount OK");
    return 0;
}
