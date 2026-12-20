/* Host-side block-device model for object-store compaction and selector safety. */
#include "open400i.h"
#include "open400i_abi.h"
#include <stdio.h>
#include <string.h>

#define TEST_DISK_SECTORS 24576U
#define TEST_SECTOR_BYTES 512U
#define OBJECT_CAPACITY OPEN400I_OBJECT_LIST_MAX_BYTES
#define OBJECT_SELECTOR_FIRST 16380U

static uint8_t test_disk[TEST_DISK_SECTORS][TEST_SECTOR_BYTES];
static uint32_t write_count;
static uint32_t fail_write_number;
static uint32_t tear_write_number;
static int fail_all_writes; /* a device that refuses every write */
static uint32_t crash_from; /* power lost: this write and all later ones fail */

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
        write_count == fail_write_number || fail_all_writes ||
        (crash_from != 0U && write_count >= crash_from)) return -1;
    if (write_count == tear_write_number) {
        /* Commit metadata extends past the first 8-byte magic field. */
        memcpy(test_disk[lba], buffer, 8U);
        return -1;
    }
    memcpy(test_disk[lba], buffer, TEST_SECTOR_BYTES);
    return 0;
}

/* Multi-block calls (2026-12-06; "commands" below count calls, each up to
 * VSCSI_STORE_MAX_BLOCKS sectors). Writes still count per sector, so a
 * failure or tear can land in the middle of one command: the sectors before
 * it reach the disk, the rest do not. */
static uint32_t read_commands, read_sectors, write_commands, write_sectors;
static uint32_t oversized_commands;

int vscsi_store_read_blocks(uint32_t lba, uint32_t count, void *buffer)
{
    if (count == 0 || count > VSCSI_STORE_MAX_BLOCKS) { ++oversized_commands; return -1; }
    ++read_commands;
    read_sectors += count;
    for (uint32_t i = 0; i < count; ++i)
        if (vscsi_store_read(lba + i, (uint8_t *)buffer + i * TEST_SECTOR_BYTES) != 0)
            return -1;
    return 0;
}

int vscsi_store_write_blocks(uint32_t lba, uint32_t count, const void *buffer)
{
    if (count == 0 || count > VSCSI_STORE_MAX_BLOCKS) { ++oversized_commands; return -1; }
    ++write_commands;
    write_sectors += count;
    for (uint32_t i = 0; i < count; ++i)
        if (vscsi_store_write(lba + i, (const uint8_t *)buffer + i * TEST_SECTOR_BYTES) != 0)
            return -1;
    return 0;
}

static void reset_counts(void)
{
    read_commands = read_sectors = write_commands = write_sectors = 0;
}

static void encode_value(uint32_t value, uint8_t bytes[4])
{
    bytes[0] = (uint8_t)(value >> 24);
    bytes[1] = (uint8_t)(value >> 16);
    bytes[2] = (uint8_t)(value >> 8);
    bytes[3] = (uint8_t)value;
}

/* Rewrites a selector as format 1 (as written before 2026-12-06). */
static void make_selector_format1(uint32_t slot)
{
    uint8_t *selector = test_disk[OBJECT_SELECTOR_FIRST + slot];
    selector[19] = 1U;
    memset(selector + 20, 0, 4);
    uint32_t hash = 2166136261U;
    for (uint32_t i = 0; i < TEST_SECTOR_BYTES; ++i) { hash ^= selector[i]; hash *= 16777619U; }
    selector[20] = (uint8_t)(hash >> 24);
    selector[21] = (uint8_t)(hash >> 16);
    selector[22] = (uint8_t)(hash >> 8);
    selector[23] = (uint8_t)hash;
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

static void put_test_be32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

/* Builds a SYSTEM/PRVAUT table by hand; returns its size. */
static uint32_t build_private_table(uint8_t *out, const char *const *names,
                                    const uint32_t *users, const uint32_t *levels,
                                    uint32_t count)
{
    memset(out, 0, 12U + count * 40U + 4U);
    memcpy(out, "O4PA0001", 8);
    put_test_be32(out + 8, count);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *e = out + 12U + i * 40U;
        memcpy(e, names[i], strlen(names[i]));
        put_test_be32(e + 32, users[i]);
        e[36] = (uint8_t)levels[i];
    }
    uint32_t body = 12U + count * 40U, hash = 2166136261U;
    for (uint32_t i = 0; i < body; ++i) { hash ^= out[i]; hash *= 16777619U; }
    put_test_be32(out + body, hash);
    return body + 4U;
}

/* Private authorities (2026-12-06): grants, limits, delete, remount, damage. */
static int verify_private_authority(void)
{
    memset(test_disk, 0, sizeof(test_disk));
    write_count = 0;
    fail_write_number = 0;
    tear_write_number = 0;
    uint8_t bytes[8] = {0};
    uint8_t listing[OBJECT_CAPACITY];
    int damaged = 0;
    if (object_store_init() != 0) return 0;
    object_store_set_job_group(0U);
    if (object_store_put_as(1000U, "A/NOTE", 6, "note", 4) != 0 ||
        object_store_set_private("A/NOTE", 6, 2000U, 1U) != 0 ||
        object_store_get_as(2000U, "A/NOTE", 6, bytes, sizeof(bytes)) != 4 ||
        object_store_get_as(3000U, "A/NOTE", 6, bytes, sizeof(bytes)) != -13 ||
        object_store_list_as(2000U, listing, sizeof(listing)) != 1 ||
        object_store_list_as(3000U, listing, sizeof(listing)) != 0 ||
        object_store_put_as(2000U, "A/NOTE", 6, "edit", 4) != -13 ||
        object_store_set_private("A/NOTE", 6, 2000U, 2U) != 0 ||
        object_store_put_as(2000U, "A/NOTE", 6, "edit", 4) != 0 ||
        object_store_delete_as(2000U, "A/NOTE", 6) != -13 ||
        object_store_get_owner("A/NOTE", 6, &(uint32_t){0}) != 0 ||
        object_store_private_count(&damaged) != 1U || damaged) {
        fputs("private *USE/*CHANGE grants were not enforced\n", stderr);
        return 0;
    }
    uint32_t user = 0, level = 0;
    if (object_store_set_private("A/MISSING", 9, 2000U, 1U) != -2 ||
        object_store_set_private("SYSTEM/X", 8, 2000U, 1U) != -13 ||
        object_store_set_private("A/NOTE", 6, 0U, 1U) != -22 ||
        object_store_set_private("A/NOTE", 6, 2000U, 3U) != -22 ||
        object_store_set_private("A/NOTE", 6, 3000U, 0U) != -61 ||
        object_store_get_private("a/note", 6, 0U, &user, &level) != 0 ||
        user != 2000U || level != 2U ||
        object_store_get_private("A/NOTE", 6, 1U, &user, &level) != -2) {
        fputs("private grant input checks failed\n", stderr);
        return 0;
    }
    /* Survives a remount; the table is the kernel object SYSTEM/PRVAUT. */
    if (object_store_init() != 0 ||
        object_store_put_as(2000U, "A/NOTE", 6, "edit", 4) != 0 ||
        object_store_get("SYSTEM/PRVAUT", 13, NULL, 0) != -28 ||
        object_store_get_as(2000U, "SYSTEM/PRVAUT", 13, listing, sizeof(listing)) != -13) {
        fputs("private grant did not survive remount\n", stderr);
        return 0;
    }
    /* Deleting the object drops its grants; a new object of that name has none. */
    if (object_store_delete_as(1000U, "A/NOTE", 6) != 0 ||
        object_store_private_count(&damaged) != 0U ||
        object_store_get("SYSTEM/PRVAUT", 13, listing, sizeof(listing)) != -2 ||
        object_store_put_as(1000U, "A/NOTE", 6, "new", 3) != 0 ||
        object_store_get_as(2000U, "A/NOTE", 6, bytes, sizeof(bytes)) != -13) {
        fputs("a deleted object's grant carried over\n", stderr);
        return 0;
    }
    /* A failed table write leaves the grant unchanged in memory. */
    if (object_store_set_private("A/NOTE", 6, 2000U, 1U) != 0) return 0;
    fail_write_number = write_count + 1U;
    if (object_store_set_private("A/NOTE", 6, 2000U, 2U) == 0 ||
        object_store_put_as(2000U, "A/NOTE", 6, "edit", 4) != -13) {
        fputs("failed table write changed the grant\n", stderr);
        return 0;
    }
    fail_write_number = 0;
    if (object_store_init() < 0 ||
        object_store_get_as(2000U, "A/NOTE", 6, bytes, sizeof(bytes)) != 3) return 0;
    /* Table capacity: 64 entries. */
    for (uint32_t i = 1; i < 64U; ++i)
        if (object_store_set_private("A/NOTE", 6, 4000U + i, 1U) != 0) {
            fputs("private table fill failed\n", stderr);
            return 0;
        }
    if (object_store_set_private("A/NOTE", 6, 5000U, 1U) != -28 ||
        object_store_set_private("A/NOTE", 6, 4001U, 2U) != 0 ||
        object_store_revoke_user(4001U) != 0 ||
        object_store_private_count(&damaged) != 63U ||
        object_store_set_private("A/NOTE", 6, 5000U, 1U) != 0) {
        fputs("private table limit or revoke_user failed\n", stderr);
        return 0;
    }
    /* Mounting drops entries whose object is gone and rewrites the table. */
    static uint8_t table[12U + 64U * 40U + 4U];
    const char *names[2] = {"A/NOTE", "A/GONE"};
    const uint32_t users[2] = {2000U, 2000U};
    const uint32_t levels[2] = {1U, 2U};
    uint32_t size = build_private_table(table, names, users, levels, 2U);
    if (object_store_put("SYSTEM/PRVAUT", 13, table, size) != 0 ||
        object_store_init() != 0 ||
        object_store_private_count(&damaged) != 1U || damaged ||
        object_store_get("SYSTEM/PRVAUT", 13, listing, sizeof(listing)) != 12 + 40 + 4 ||
        object_store_get_as(2000U, "A/NOTE", 6, bytes, sizeof(bytes)) != 3 ||
        object_store_put_as(1000U, "A/GONE", 6, "x", 1) != 0 ||
        object_store_get_as(2000U, "A/GONE", 6, bytes, sizeof(bytes)) != -13) {
        fputs("mount did not drop grants for missing objects\n", stderr);
        return 0;
    }
    /* A damaged table grants nothing; the next change replaces it. */
    table[20] ^= 1U;
    if (object_store_put("SYSTEM/PRVAUT", 13, table, size) != 0 ||
        object_store_init() != 0 ||
        object_store_private_count(&damaged) != 0U || !damaged ||
        object_store_get_as(2000U, "A/NOTE", 6, bytes, sizeof(bytes)) != -13 ||
        object_store_set_private("A/NOTE", 6, 2000U, 1U) != 0 ||
        object_store_private_count(&damaged) != 1U || damaged ||
        object_store_init() != 0 ||
        object_store_get_as(2000U, "A/NOTE", 6, bytes, sizeof(bytes)) != 3) {
        fputs("damaged private table was trusted or not replaced\n", stderr);
        return 0;
    }
    return 1;
}

/* Authorization lists (2026-12-06). */
static int verify_authorization_lists(void)
{
    memset(test_disk, 0, sizeof(test_disk));
    write_count = 0;
    fail_write_number = 0;
    tear_write_number = 0;
    uint8_t bytes[8] = {0};
    uint8_t listing[OBJECT_CAPACITY];
    int damaged = 0;
    const char *list_name = 0;
    uint32_t owner = 0, count = 0, user = 0, level = 0;
    if (object_store_init() != 0) return 0;
    object_store_set_job_group(0U);
    if (object_store_put_as(1000U, "A/DOC", 5, "doc", 3) != 0 ||
        object_store_put_as(1000U, "A/LOG", 5, "log", 3) != 0 ||
        object_store_autl_create("staff", 5, 1000U) != 0 ||
        object_store_autl_create("STAFF", 5, 1000U) != -17 ||
        object_store_autl_create("1BAD", 4, 1000U) != -22 ||
        object_store_autl_create("TOOLONGNAME", 11, 1000U) != -22 ||
        object_store_autl_set("STAFF", 5, 2000U, 1U) != 0 ||
        object_store_autl_set("STAFF", 5, 3000U, 2U) != 0 ||
        object_store_autl_set("STAFF", 5, 4000U, 0U) != -61 ||
        object_store_autl_set("NOLIST", 6, 2000U, 1U) != -2 ||
        object_store_get_as(2000U, "A/DOC", 5, bytes, sizeof(bytes)) != -13 ||
        object_store_set_autl("A/DOC", 5, "staff", 5) != 0 ||
        object_store_set_autl("A/LOG", 5, "STAFF", 5) != 0 ||
        object_store_set_autl("A/DOC", 5, "NOLIST", 6) != -2 ||
        object_store_get_as(2000U, "A/DOC", 5, bytes, sizeof(bytes)) != 3 ||
        object_store_put_as(2000U, "A/DOC", 5, "x", 1) != -13 ||
        object_store_put_as(3000U, "A/DOC", 5, "by3", 3) != 0 ||
        object_store_get_as(4000U, "A/DOC", 5, bytes, sizeof(bytes)) != -13 ||
        object_store_list_as(2000U, listing, sizeof(listing)) != 2 ||
        object_store_get_autl("A/DOC", 5, &list_name) != 0 ||
        memcmp(list_name, "STAFF     ", 10) != 0 ||
        object_store_get_private("A/DOC", 5, 0U, &user, &level) != -2) {
        fputs("authorization list grants were not enforced\n", stderr);
        return 0;
    }
    /* A list change applies at once to every object it secures. */
    if (object_store_autl_set("STAFF", 5, 2000U, 2U) != 0 ||
        object_store_put_as(2000U, "A/LOG", 5, "by2", 3) != 0 ||
        object_store_autl_set("STAFF", 5, 2000U, 0U) != 0 ||
        object_store_get_as(2000U, "A/LOG", 5, bytes, sizeof(bytes)) != -13) {
        fputs("authorization list change did not apply\n", stderr);
        return 0;
    }
    /* A private grant and a list combine; the higher level wins. */
    if (object_store_set_private("A/DOC", 5, 3000U, 1U) != 0 ||
        object_store_put_as(3000U, "A/DOC", 5, "again", 5) != 0 ||
        object_store_set_private("A/DOC", 5, 3000U, 0U) != 0 ||
        object_store_get_autl("A/DOC", 5, &list_name) != 0) {
        fputs("private grant and list did not combine\n", stderr);
        return 0;
    }
    /* Survives a remount; a list in use cannot be deleted. */
    if (object_store_init() != 0 ||
        object_store_put_as(3000U, "A/DOC", 5, "after", 5) != 0 ||
        object_store_autl_delete("STAFF", 5) != -16 ||
        object_store_autl_get(0U, &list_name, &owner, &count) != 0 ||
        owner != 1000U || count != 1U ||
        object_store_autl_entry(0U, 0U, &user, &level) != 0 || user != 3000U || level != 2U ||
        object_store_autl_index("staff", 5) != 0) {
        fputs("authorization list did not survive remount\n", stderr);
        return 0;
    }
    /* Deleting a secured object drops its link; unlinking frees the list. */
    if (object_store_delete_as(1000U, "A/LOG", 5) != 0 ||
        object_store_set_autl("A/DOC", 5, 0, 0U) != 0 ||
        object_store_set_autl("A/DOC", 5, 0, 0U) != -61 ||
        object_store_get_as(3000U, "A/DOC", 5, bytes, sizeof(bytes)) != -13 ||
        object_store_private_count(&damaged) != 0U ||
        object_store_autl_delete("STAFF", 5) != 0 ||
        object_store_autl_count(&damaged) != 0U || damaged ||
        object_store_get("SYSTEM/AUTL", 11, listing, sizeof(listing)) != -2) {
        fputs("unlinking or deleting the list failed\n", stderr);
        return 0;
    }
    /* revoke_user removes a profile from lists; a damaged table grants nothing. */
    if (object_store_autl_create("OPS", 3, 1000U) != 0 ||
        object_store_autl_set("OPS", 3, 2000U, 1U) != 0 ||
        object_store_autl_set("OPS", 3, 3000U, 1U) != 0 ||
        object_store_set_autl("A/DOC", 5, "OPS", 3) != 0 ||
        object_store_revoke_user(2000U) != 0 ||
        object_store_get_as(2000U, "A/DOC", 5, bytes, sizeof(bytes)) != -13 ||
        object_store_get_as(3000U, "A/DOC", 5, bytes, sizeof(bytes)) != 5) {
        fputs("revoke_user did not clear list entries\n", stderr);
        return 0;
    }
    int size = object_store_get("SYSTEM/AUTL", 11, listing, sizeof(listing));
    if (size <= 0) return 0;
    listing[20] ^= 1U;
    if (object_store_put("SYSTEM/AUTL", 11, listing, (uint32_t)size) != 0 ||
        object_store_init() != 0 ||
        object_store_autl_count(&damaged) != 0U || !damaged ||
        object_store_get_as(3000U, "A/DOC", 5, bytes, sizeof(bytes)) != -13 ||
        object_store_private_count(&damaged) != 1U) {
        fputs("damaged list table was trusted, or its link was dropped\n", stderr);
        return 0;
    }
    /* Replacing the damaged table drops old links, so a new list ID 1 grants nothing. */
    if (object_store_autl_create("NEW", 3, 1000U) != 0 ||
        object_store_autl_set("NEW", 3, 3000U, 2U) != 0 ||
        object_store_private_count(&damaged) != 0U ||
        object_store_get_as(3000U, "A/DOC", 5, bytes, sizeof(bytes)) != -13) {
        fputs("an old list link reached a new list\n", stderr);
        return 0;
    }
    return 1;
}

/* 16 KiB values (2026-12-06) and a bank that cannot hold them all. */
static uint8_t big_value[OPEN400I_OBJECT_LARGE_MAX_BYTES + 1U];
static uint8_t big_read[OPEN400I_OBJECT_MAX_BYTES];

static int verify_large_values(void)
{
    memset(test_disk, 0, sizeof(test_disk));
    write_count = 0;
    fail_write_number = 0;
    tear_write_number = 0;
    for (uint32_t i = 0; i < sizeof(big_value); ++i) big_value[i] = (uint8_t)(i * 7U + 3U);
    if (OPEN400I_OBJECT_MAX_BYTES != 16384U || object_store_init() != 0 ||
        object_store_put("BIG/ONE", 7, big_value, OPEN400I_OBJECT_MAX_BYTES) != 0 ||
        object_store_put("BIG/TOO", 7, big_value, OPEN400I_OBJECT_LARGE_MAX_BYTES + 1U) != -7 ||
        object_store_init() != 0 ||
        object_store_get("BIG/ONE", 7, big_read, sizeof(big_read)) != (int)OPEN400I_OBJECT_MAX_BYTES ||
        memcmp(big_read, big_value, OPEN400I_OBJECT_MAX_BYTES) != 0 ||
        object_store_get("BIG/ONE", 7, big_read, 4096U) != -28) {
        fputs("16 KiB value did not round-trip\n", stderr);
        return 0;
    }
    /* Fill with 16 KiB values until the store refuses; what was kept stays. */
    char name[16];
    uint32_t stored = 0;
    int result = 0;
    for (uint32_t n = 0; n < 200U; ++n) {
        snprintf(name, sizeof(name), "BIG/V%u", n);
        big_value[0] = (uint8_t)n;
        result = object_store_put(name, (uint32_t)strlen(name), big_value,
                                  OPEN400I_OBJECT_MAX_BYTES);
        if (result != 0) break;
        ++stored;
    }
    if (result == 0 || stored < 100U || object_store_init() != 0) {
        fputs("a full bank of 16 KiB values was not refused cleanly\n", stderr);
        return 0;
    }
    for (uint32_t n = 0; n < stored; ++n) {
        snprintf(name, sizeof(name), "BIG/V%u", n);
        if (object_store_get(name, (uint32_t)strlen(name), big_read, sizeof(big_read)) !=
                (int)OPEN400I_OBJECT_MAX_BYTES || big_read[0] != (uint8_t)n ||
            memcmp(big_read + 1, big_value + 1, OPEN400I_OBJECT_MAX_BYTES - 1U) != 0) {
            fputs("a kept 16 KiB value changed after the store filled\n", stderr);
            return 0;
        }
    }
    /* Deleting frees room again (after compaction). */
    for (uint32_t n = 0; n < 20U; ++n) {
        snprintf(name, sizeof(name), "BIG/V%u", n);
        if (object_store_delete(name, (uint32_t)strlen(name)) != 0) return 0;
    }
    if (object_store_put("BIG/AGAIN", 9, big_value, OPEN400I_OBJECT_MAX_BYTES) != 0) {
        fputs("space was not reused after deletes\n", stderr);
        return 0;
    }
    printf("16 KiB values: %u fit in one bank (failure code %d)\n", stored, result);
    return 1;
}

/*
 * Storage-error recovery (2026-12-06): after a failed write the next call
 * mounts the store again by itself; nothing calls object_store_init here.
 */
static int verify_block_batches(void)
{
    memset(test_disk, 0, sizeof(test_disk));
    write_count = 0;
    fail_write_number = 0;
    tear_write_number = 0;
    oversized_commands = 0;
    for (uint32_t i = 0; i < sizeof(big_value); ++i) big_value[i] = (uint8_t)(i * 13U + 1U);
    if (object_store_init() != 0) return 0;
    /* 16 KiB = 32 data sectors: one block call (4 queued disk commands in
     * the kernel driver since the queued-I/O step; 4 calls before), then the header, the end
     * marker (this put is right after a mount) and the commit as
     * single-sector writes (35 sectors written in all). */
    reset_counts();
    uint32_t writes_before = write_count;
    if (object_store_put("BAT/BIG", 7, big_value, 16384U) != 0 ||
        write_commands != 1U || write_sectors != 32U ||
        write_count - writes_before != 35U) {
        fprintf(stderr, "16 KiB put used %u commands for %u sectors\n",
                write_commands, write_sectors);
        return 0;
    }
    reset_counts();
    memset(big_read, 0, sizeof(big_read));
    if (object_store_get("BAT/BIG", 7, big_read, sizeof(big_read)) != 16384 ||
        read_commands != 1U || read_sectors != 32U ||
        memcmp(big_read, big_value, 16384U) != 0) {
        fprintf(stderr, "16 KiB get used %u commands for %u sectors\n",
                read_commands, read_sectors);
        return 0;
    }
    /* Sizes around the batch edges: the partial last sector and the bytes
     * after the value in the batch must not leak into the result. */
    static const uint32_t sizes[] = {1U, 511U, 512U, 513U, 4095U, 4096U, 4097U, 8191U, 12289U};
    char name[16];
    for (uint32_t n = 0; n < sizeof(sizes) / sizeof(sizes[0]); ++n) {
        snprintf(name, sizeof(name), "BAT/S%u", n);
        big_value[0] = (uint8_t)(n + 1U);
        if (object_store_put(name, (uint32_t)strlen(name), big_value, sizes[n]) != 0) return 0;
    }
    if (object_store_init() != 0) return 0;
    for (uint32_t n = 0; n < sizeof(sizes) / sizeof(sizes[0]); ++n) {
        snprintf(name, sizeof(name), "BAT/S%u", n);
        memset(big_read, 0xEE, sizeof(big_read));
        big_value[0] = (uint8_t)(n + 1U);
        if (object_store_get(name, (uint32_t)strlen(name), big_read, sizeof(big_read)) !=
                (int)sizes[n] || memcmp(big_read, big_value, sizes[n]) != 0 ||
            big_read[sizes[n]] != 0xEE) {
            fprintf(stderr, "value of %u bytes did not round-trip\n", sizes[n]);
            return 0;
        }
    }
    /* A write that fails in the middle of the third data command: the old
     * value stays, and the next put after the remount lands cleanly. */
    big_value[0] = 0x55;
    fail_write_number = write_count + 19U;
    if (object_store_put("BAT/BIG", 7, big_value, 16384U) != -5) {
        fputs("failed multi-block write was not reported\n", stderr);
        return 0;
    }
    fail_write_number = 0;
    big_value[0] = (uint8_t)1U;
    memset(big_read, 0, sizeof(big_read));
    if (object_store_get("BAT/BIG", 7, big_read, sizeof(big_read)) != 16384 ||
        big_read[0] != (uint8_t)1U || memcmp(big_read + 1, big_value + 1, 16383U) != 0) {
        fputs("old value lost after a failed multi-block write\n", stderr);
        return 0;
    }
    big_value[0] = 0x66;
    if (object_store_put("BAT/BIG", 7, big_value, 16384U) != 0 || object_store_init() != 0 ||
        object_store_get("BAT/BIG", 7, big_read, sizeof(big_read)) != 16384 ||
        big_read[0] != 0x66) {
        fputs("put after a failed multi-block write did not land\n", stderr);
        return 0;
    }
    if (oversized_commands != 0U) {
        fputs("the store issued a command larger than the limit\n", stderr);
        return 0;
    }
    return 1;
}

/*
 * Crash-point enumeration (2026-12-06): a short workload of puts, deletes
 * and a compaction is cut off by a power loss after every single write in
 * turn (the write either lands whole or is torn), then the disk is mounted
 * again. Every object must show the state after the last operation that
 * reported success, or after the one in flight, and the store must accept
 * new writes. This checks the write ordering, not just a few chosen points.
 */
#define CRASH_OBJECTS 4U
#define CRASH_OPS 14U
static const char *const crash_names[CRASH_OBJECTS] = {"CR/BIG", "CR/SMALL", "CR/MID", "CR/NEW"};
static uint8_t crash_snapshot[TEST_DISK_SECTORS - OBJECT_SELECTOR_FIRST][TEST_SECTOR_BYTES];
static uint8_t crash_value[OPEN400I_OBJECT_LARGE_MAX_BYTES];
static uint8_t crash_read[OPEN400I_OBJECT_LARGE_MAX_BYTES];
/* With large values, CR/BIG alternates between 3 parts and 1 (so parts are
 * written and deleted in groups) and CR/NEW grows past one part. */
static int crash_large;

static uint32_t crash_size(uint32_t object, int version)
{
    static const uint32_t sizes[CRASH_OBJECTS] = {16384U, 100U, 5000U, 600U};
    if (crash_large && object == 0U) return (version & 1) != 0 ? 9000U : 40000U;
    if (crash_large && object == 3U) return 15000U + (uint32_t)version * 3000U;
    return object == 3U ? sizes[3] + (uint32_t)version * 700U : sizes[object];
}

static void crash_fill(uint32_t object, int version)
{
    uint32_t size = crash_size(object, version);
    for (uint32_t i = 0; i < size; ++i)
        crash_value[i] = (uint8_t)(i * 31U + object * 7U + (uint32_t)version * 13U + 1U);
}

static int crash_put(uint32_t object, int version)
{
    crash_fill(object, version);
    return object_store_put(crash_names[object], (uint32_t)strlen(crash_names[object]),
                            crash_value, crash_size(object, version));
}

static int crash_matches(const int state[CRASH_OBJECTS])
{
    for (uint32_t o = 0; o < CRASH_OBJECTS; ++o) {
        int got = object_store_get(crash_names[o], (uint32_t)strlen(crash_names[o]),
                                   crash_read, sizeof(crash_read));
        if (state[o] < 0) {
            if (got != -2) return 0;
            continue;
        }
        crash_fill(o, state[o]);
        if (got != (int)crash_size(o, state[o]) ||
            memcmp(crash_read, crash_value, (size_t)got) != 0) return 0;
    }
    return 1;
}

/*
 * Runs the crash workload, in transactions of crash_tx operations when that
 * is not 0 (2026-12-14). Returns the operations that succeeded; *committed
 * is how many belong to transactions that ended without an error. With
 * record_splits, marks crash_split[i] when the store closed a group during
 * operation i of a transaction (to compact), so the state before it is
 * durable too.
 */
static uint32_t crash_tx;
static int crash_split[CRASH_OPS + 1U];

static uint32_t crash_run(const uint32_t *op_object, const int *op_version,
                          uint32_t *committed, int record_splits)
{
    uint32_t done = 0;
    *committed = 0;
    uint32_t step = crash_tx != 0U ? crash_tx : 1U;
    for (uint32_t start = 0; start < CRASH_OPS; start += step) {
        uint32_t end = start + step < CRASH_OPS ? start + step : CRASH_OPS;
        if (crash_tx != 0U) object_store_transaction_begin();
        int failed = 0;
        for (uint32_t i = start; i < end && !failed; ++i) {
            uint32_t before = object_store_transactions();
            int r = op_version[i] < 0
                ? object_store_delete(crash_names[op_object[i]],
                                      (uint32_t)strlen(crash_names[op_object[i]]))
                : crash_put(op_object[i], op_version[i]);
            if (record_splits && crash_tx != 0U && i != start &&
                object_store_transactions() != before) crash_split[i] = 1;
            if (r != 0) failed = 1;
            else ++done;
        }
        if (crash_tx != 0U && object_store_transaction_end() != 0) failed = 1;
        if (failed) break;
        *committed = end;
    }
    return done;
}

static int verify_crash_points(int large, uint32_t tx)
{
    crash_large = large;
    crash_tx = tx;
    memset(crash_split, 0, sizeof(crash_split));
    memset(test_disk, 0, sizeof(test_disk));
    write_count = 0;
    fail_write_number = 0;
    tear_write_number = 0;
    crash_from = 0;
    /* Before: SMALL v0, MID v0, then BIG rewritten until the bank is nearly
     * full, so the workload below has to compact. */
    int big_version = 0;
    uint32_t objects = 0, capacity = 0, used = 0, log_capacity = 0, bank = 0;
    if (object_store_init() != 0 || crash_put(1, 0) != 0 || crash_put(2, 0) != 0)
        return 0;
    for (;;) {
        if (object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) != 0)
            return 0;
        if (used + (large ? 90U : 34U) * 4U > log_capacity) break;
        if (crash_put(0, big_version++) != 0) return 0;
    }
    uint32_t start_bank = bank;
    memcpy(crash_snapshot, test_disk[OBJECT_SELECTOR_FIRST], sizeof(crash_snapshot));

    /* The workload and the state after each operation. */
    uint32_t op_object[CRASH_OPS];
    int op_version[CRASH_OPS]; /* -1: delete */
    int states[CRASH_OPS + 1U][CRASH_OBJECTS];
    int state[CRASH_OBJECTS] = {big_version - 1, 0, 0, -1};
    int next_version[CRASH_OBJECTS] = {big_version, 1, 1, 0};
    memcpy(states[0], state, sizeof(state));
    for (uint32_t i = 0; i < CRASH_OPS; ++i) {
        uint32_t o = i % CRASH_OBJECTS;
        op_object[i] = o;
        if (o == 2U && state[2] >= 0) op_version[i] = -1;
        else op_version[i] = next_version[o]++;
        state[o] = op_version[i];
        memcpy(states[i + 1U], state, sizeof(state));
    }

    /* Uninterrupted run: how many writes, and that it compacted. */
    if (object_store_init() != 0) return 0;
    uint32_t base = write_count;
    uint32_t committed = 0;
    if (crash_run(op_object, op_version, &committed, 1) != CRASH_OPS ||
        committed != CRASH_OPS) {
        fputs("crash workload failed\n", stderr);
        return 0;
    }
    uint32_t total = write_count - base;
    if (object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) != 0 ||
        bank == start_bank || !crash_matches(states[CRASH_OPS])) {
        fputs("crash workload did not compact or did not round-trip\n", stderr);
        return 0;
    }

    uint32_t cases = 0;
    for (uint32_t mode = 0; mode < 2U; ++mode) {
        for (uint32_t k = 1; k <= total; ++k) {
            memcpy(test_disk[OBJECT_SELECTOR_FIRST], crash_snapshot, sizeof(crash_snapshot));
            if (object_store_init() != 0) return 0;
            base = write_count;
            if (mode == 0U) {
                crash_from = base + k + 1U;      /* write k lands, then power off */
            } else {
                tear_write_number = base + k;   /* write k is torn */
                crash_from = base + k + 1U;
            }
            uint32_t done = crash_run(op_object, op_version, &committed, 0);
            crash_from = 0;
            tear_write_number = 0;
            if (object_store_init() < 0) {
                fprintf(stderr, "remount failed after crash at write %u (mode %u)\n", k, mode);
                return 0;
            }
            int ok;
            if (tx == 0U) {
                ok = crash_matches(states[done]) ||
                     (done < CRASH_OPS && crash_matches(states[done + 1U]));
            } else {
                /* Whole transactions only, or up to a group the store closed. */
                uint32_t next = committed + tx < CRASH_OPS ? committed + tx : CRASH_OPS;
                ok = crash_matches(states[committed]) || crash_matches(states[next]);
                for (uint32_t j = committed + 1U; !ok && j < next; ++j)
                    if (crash_split[j]) ok = crash_matches(states[j]);
            }
            /* The store takes a new write and keeps it over a remount, and
             * that mount finds a clean tail (no leftovers of the crash). */
            if (ok) {
                crash_fill(3, 9);
                ok = object_store_put("CR/AFTER", 8, crash_value, 777U) == 0 &&
                     object_store_init() == 0 &&
                     object_store_get("CR/AFTER", 8, crash_read, sizeof(crash_read)) == 777 &&
                     memcmp(crash_read, crash_value, 777U) == 0;
            }
            if (!ok) {
                fprintf(stderr, "crash at write %u of %u (mode %u, %u ops done) left a wrong state\n",
                        k, total, mode, done);
                return 0;
            }
            ++cases;
        }
    }
    uint32_t splits = 0;
    for (uint32_t j = 0; j <= CRASH_OPS; ++j) splits += crash_split[j] != 0;
    if (tx != 0U)
        printf("Crash points in transactions of %u%s: %u writes, %u cases, %u split(s), all whole\n",
               tx, large ? " (values in parts)" : "", total, cases, splits);
    else
        printf("Crash points%s: %u writes, %u cases, all recovered\n",
               large ? " (values in parts)" : "", total, cases);
    crash_tx = 0;
    return 1;
}

/*
 * A transaction of 100 puts is closed into groups of at most 96 records:
 * after a crash at any write, the objects present are a prefix ending at
 * 0, at a closed group, or at 100. A write error inside a transaction keeps
 * the store from mounting again until it ends, then drops the unfinished
 * group (2026-12-14).
 */
#define TX_LONG 100U
static int tx_long_names(uint32_t i, char name[16])
{
    return snprintf(name, 16, "TX/O%u", i);
}

static int verify_transaction_groups(void)
{
    memset(test_disk, 0, sizeof(test_disk));
    write_count = 0;
    fail_write_number = 0;
    tear_write_number = 0;
    crash_from = 0;
    char name[16];
    uint8_t bytes[64];
    if (object_store_init() != 0) return 0;
    uint32_t base = write_count, before = object_store_transactions();
    object_store_transaction_begin();
    uint32_t split = 0;
    for (uint32_t i = 0; i < TX_LONG; ++i) {
        uint32_t groups = object_store_transactions();
        int length = tx_long_names(i, name);
        if (object_store_put(name, (uint32_t)length, name, (uint32_t)length) != 0) return 0;
        if (object_store_transactions() != groups) split = i;
    }
    if (object_store_transaction_end() != 0 || split == 0 ||
        object_store_transactions() != before + 2U) {
        fprintf(stderr, "long transaction: split %u, groups %u\n", split,
                object_store_transactions() - before);
        return 0;
    }
    uint32_t total = write_count - base;
    uint32_t cases = 0;
    for (uint32_t mode = 0; mode < 2U; ++mode) {
        for (uint32_t k = 1; k <= total; ++k) {
            memset(test_disk, 0, sizeof(test_disk));
            if (object_store_init() != 0) return 0;
            base = write_count;
            if (mode != 0U) tear_write_number = base + k;
            crash_from = base + k + 1U;
            object_store_transaction_begin();
            for (uint32_t i = 0; i < TX_LONG; ++i) {
                int length = tx_long_names(i, name);
                if (object_store_put(name, (uint32_t)length, name, (uint32_t)length) != 0) break;
            }
            (void)object_store_transaction_end();
            crash_from = 0;
            tear_write_number = 0;
            if (object_store_init() < 0) return 0;
            uint32_t present = 0;
            int prefix = 1;
            for (uint32_t i = 0; i < TX_LONG; ++i) {
                int length = tx_long_names(i, name);
                int got = object_store_get(name, (uint32_t)length, bytes, sizeof(bytes));
                if (got == length && memcmp(bytes, name, (size_t)length) == 0) {
                    if (present != i) prefix = 0;
                    ++present;
                } else if (got != -2) prefix = 0;
            }
            if (!prefix || (present != 0U && present != split && present != TX_LONG)) {
                fprintf(stderr, "long transaction crash at write %u (mode %u): %u present\n",
                        k, mode, present);
                return 0;
            }
            ++cases;
        }
    }
    /* A failed write inside a transaction. */
    memset(test_disk, 0, sizeof(test_disk));
    if (object_store_init() != 0 || object_store_put("TX/KEEP", 7, "k", 1) != 0) return 0;
    object_store_transaction_begin();
    if (object_store_put("TX/A", 4, "a", 1) != 0) return 0;
    fail_write_number = write_count + 2U; /* the header of TX/B */
    int failed = object_store_put("TX/B", 4, "b", 1);
    fail_write_number = 0;
    int later = object_store_put("TX/C", 4, "c", 1);
    int ended = object_store_transaction_end();
    if (failed != -5 || later != -5 || ended != -5 ||
        object_store_get("TX/KEEP", 7, bytes, sizeof(bytes)) != 1 ||
        object_store_get("TX/A", 4, bytes, sizeof(bytes)) != -2 ||
        object_store_get("TX/C", 4, bytes, sizeof(bytes)) != -2 ||
        object_store_put("TX/D", 4, "d", 1) != 0 || object_store_init() != 0 ||
        object_store_get("TX/D", 4, bytes, sizeof(bytes)) != 1 ||
        object_store_get("TX/A", 4, bytes, sizeof(bytes)) != -2) {
        fprintf(stderr, "failed write in a transaction: %d %d %d\n", failed, later, ended);
        return 0;
    }
    printf("Transaction groups: %u puts in 2 groups (split after %u), %u writes, %u crash cases, failed write dropped\n",
           TX_LONG, split, total, cases);
    return 1;
}

static int verify_storage_recovery(void)
{
    uint8_t bytes[OPEN400I_OBJECT_MAX_BYTES];
    for (uint32_t offset = 1; offset <= 3U; ++offset) {
        memset(test_disk, 0, sizeof(test_disk));
        write_count = 0;
        fail_write_number = 0;
        tear_write_number = 0;
        fail_all_writes = 0;
        if (object_store_init() != 0 || object_store_put("BASE/KEEP", 9, "safe", 4) != 0)
            return 0;
        uint32_t before = object_store_recoveries();
        /* 1: the data sector, 2: the header, 3: the commit is torn. */
        tear_write_number = write_count + offset;
        int result = object_store_put("BASE/LOST", 9, "torn", 4);
        tear_write_number = 0;
        if (result != -5 ||
            object_store_get("BASE/KEEP", 9, bytes, sizeof(bytes)) != 4 ||
            object_store_recoveries() != before + 1U ||
            object_store_get("BASE/LOST", 9, bytes, sizeof(bytes)) != -2 ||
            object_store_put("BASE/NEXT", 9, "next", 4) != 0 ||
            object_store_recoveries() != before + 1U ||
            object_store_init() != 0 ||
            object_store_get("BASE/NEXT", 9, bytes, sizeof(bytes)) != 4 ||
            object_store_get("BASE/KEEP", 9, bytes, sizeof(bytes)) != 4 ||
            memcmp(bytes, "safe", 4) != 0) {
            fprintf(stderr, "no recovery after a torn write (sector %u)\n", offset);
            return 0;
        }
    }
    /* A device that refuses every write: reads still work, writes keep failing. */
    fail_all_writes = 1;
    if (object_store_put("BASE/W1", 7, "x", 1) != -5 ||
        object_store_get("BASE/KEEP", 9, bytes, sizeof(bytes)) != 4 ||
        object_store_put("BASE/W2", 7, "x", 1) != -5 ||
        object_store_get("BASE/NEXT", 9, bytes, sizeof(bytes)) != 4) {
        fputs("reads failed while writes were refused\n", stderr);
        fail_all_writes = 0;
        return 0;
    }
    fail_all_writes = 0;
    if (object_store_put("BASE/W3", 7, "ok", 2) != 0 ||
        object_store_get("BASE/W1", 7, bytes, sizeof(bytes)) != -2) {
        fputs("writes did not resume after the device recovered\n", stderr);
        return 0;
    }
    /* A failure in the middle of compaction: the old bank stays selected. */
    uint32_t objects = 0, capacity = 0, used = 0, log_capacity = 0, bank = 0, start_bank = 0;
    memset(bytes, 'b', sizeof(bytes));
    if (object_store_usage(&objects, &capacity, &used, &log_capacity, &start_bank) != 0)
        return 0;
    int failed = 0;
    for (uint32_t n = 0; n < 200U && !failed; ++n) {
        if (object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) != 0)
            return 0;
        /* The next 16 KiB put does not fit: it compacts first. */
        if (log_capacity - used < OPEN400I_OBJECT_MAX_BYTES / 512U + 2U) {
            fail_write_number = write_count + 5U; /* inside the compaction copy */
            failed = object_store_put("BASE/BIG", 8, bytes, sizeof(bytes)) == -5;
            fail_write_number = 0;
            if (!failed) {
                fputs("compaction failure was not reported\n", stderr);
                return 0;
            }
        } else if (object_store_put("BASE/BIG", 8, bytes, sizeof(bytes)) != 0) {
            return 0;
        }
    }
    if (!failed ||
        object_store_get("BASE/KEEP", 9, bytes, sizeof(bytes)) != 4 ||
        object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) != 0 ||
        bank != start_bank ||
        object_store_get("BASE/BIG", 8, bytes, sizeof(bytes)) != (int)OPEN400I_OBJECT_MAX_BYTES ||
        bytes[100] != 'b' ||
        object_store_put("BASE/BIG", 8, bytes, sizeof(bytes)) != 0 ||
        object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) != 0 ||
        bank == start_bank) {
        fputs("a failed compaction was not recovered\n", stderr);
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
    /* Group change: members replace the value, nothing more; it persists. */
    uint32_t auth_owner = 0, auth_group = 0, auth_flags = 0;
    object_store_set_job_group(10U);
    if (object_store_set_group_change_as(2000U, "STUDENT/NOTE", 12, 1) != -13 ||
        object_store_set_group_change_as(1000U, "STUDENT/NOTE", 12, 1) != 0 ||
        object_store_get_authority("STUDENT/NOTE", 12, &auth_owner, &auth_group,
                                   &auth_flags) != 0 ||
        auth_owner != 1000U || auth_group != 10U || auth_flags != 6U ||
        object_store_put_as(2000U, "STUDENT/NOTE", 12, "group", 5) != 0 ||
        object_store_delete_as(2000U, "STUDENT/NOTE", 12) != -13 ||
        object_store_set_public_read_as(2000U, "STUDENT/NOTE", 12, 1) != -13 ||
        object_store_init() < 0 ||
        object_store_get_authority("STUDENT/NOTE", 12, &auth_owner, &auth_group,
                                   &auth_flags) != 0 ||
        auth_owner != 1000U || auth_flags != 6U ||
        object_store_get_as(1000U, "STUDENT/NOTE", 12, bytes, sizeof(bytes)) != 5 ||
        memcmp(bytes, "group", 5) != 0) {
        fputs("group change authority failed\n", stderr);
        return 0;
    }
    object_store_set_job_group(20U);
    if (object_store_put_as(2000U, "STUDENT/NOTE", 12, "other", 5) != -13) {
        fputs("another group replaced a group-change object\n", stderr);
        return 0;
    }
    object_store_set_job_group(10U);
    if (object_store_set_group_change_as(1000U, "STUDENT/NOTE", 12, 0) != 0 ||
        object_store_put_as(2000U, "STUDENT/NOTE", 12, "other", 5) != -13) {
        fputs("revoked group change remained available\n", stderr);
        return 0;
    }
    return 1;
}

/*
 * Regression for rewrites that land exactly when the bank is full: the
 * authority change or owner transfer must keep its own value after the
 * compaction it triggers, and the new owner must survive a remount.
 */
static int verify_rewrite_during_compaction(void)
{
    uint8_t bytes[16] = {0};
    uint32_t owner = 0;
    for (int variant = 0; variant < 2; ++variant) {
        memset(test_disk, 0, sizeof(test_disk));
        write_count = 0;
        fail_write_number = 0;
        tear_write_number = 0;
        if (object_store_init() != 0 ||
            object_store_put_as(1000U, "LIB/ALPHA", 9, "alpha", 5) != 0)
            return 0;
        /* 1 + 1023 records fills the 1024-record bank exactly. */
        for (uint32_t i = 0; i < 1023U; ++i)
            if (object_store_put_as(1000U, "LIB/BRAVO", 9, "bravo-value", 11) != 0)
                return 0;
        int result = variant == 0
            ? object_store_set_public_read_as(1000U, "LIB/ALPHA", 9, 1)
            : object_store_reassign("LIB/ALPHA", 9, 3000U, 0, 0);
        memset(bytes, 0, sizeof(bytes));
        if (result != 0 ||
            object_store_get("LIB/ALPHA", 9, bytes, sizeof(bytes)) != 5 ||
            memcmp(bytes, "alpha", 5) != 0) {
            fprintf(stderr, "rewrite variant %d corrupted its value: result=%d value=%.11s\n",
                    variant, result, (const char *)bytes);
            return 0;
        }
    }
    /* Ownership moved: the new owner controls it, the old one does not. */
    if (object_store_init() < 0 ||
        object_store_get_owner("LIB/ALPHA", 9, &owner) != 0 || owner != 3000U ||
        object_store_delete_as(1000U, "LIB/ALPHA", 9) != -13 ||
        object_store_count_owned(3000U) != 1 || object_store_count_owned(1000U) != 1 ||
        object_store_reassign("LIB/BRAVO", 9, 3000U, "new", 3) != 0 ||
        object_store_get_as(3000U, "LIB/BRAVO", 9, bytes, sizeof(bytes)) != 3 ||
        memcmp(bytes, "new", 3) != 0 ||
        object_store_reassign("LIB/NONE", 8, 3000U, 0, 0) != -2 ||
        object_store_reassign("LIB/ALPHA", 9, 0U, 0, 0) != -22 ||
        object_store_delete_as(3000U, "LIB/ALPHA", 9) != 0 ||
        object_store_get_owner("LIB/ALPHA", 9, &owner) != -2) {
        fputs("ownership transfer checks failed\n", stderr);
        return 0;
    }
    /* SYSTEM/ is kernel-only: programs (non-zero IDs) get -13 and see nothing. */
    uint8_t listing[OBJECT_CAPACITY];
    if (object_store_put_as(1000U, "SYSTEM/QUEUE9", 13, "x", 1) != -13 ||
        object_store_put_owned(1000U, "system/queue1000", 16, "q", 1) != 0 ||
        object_store_get_owner("SYSTEM/QUEUE1000", 16, &owner) != 0 || owner != 1000U ||
        object_store_get_as(1000U, "SYSTEM/QUEUE1000", 16, bytes, sizeof(bytes)) != -13 ||
        object_store_delete_as(1000U, "SYSTEM/QUEUE1000", 16) != -13 ||
        object_store_set_public_read_as(1000U, "SYSTEM/QUEUE1000", 16, 1) != -13 ||
        object_store_put_as(1000U, "SYSTEM/QUEUE1000", 16, "y", 1) != -13 ||
        object_store_list_as(1000U, listing, sizeof(listing)) != 0 ||
        object_store_list_as(0U, listing, sizeof(listing)) != 2 ||
        object_store_get_as(0U, "SYSTEM/QUEUE1000", 16, bytes, sizeof(bytes)) != 1 ||
        object_store_put_owned(0U, "SYSTEM/BAD", 10, "z", 1) != -22 ||
        object_store_put_as(1000U, "SYSTEMS/OK", 10, "ok", 2) != 0) {
        fputs("SYSTEM namespace guard failed\n", stderr);
        return 0;
    }
    return 1;
}

/*
 * Selector format: stores written before 2026-12-06 (format 1) are upgraded
 * to format 4 (format 2 since 2026-12-06, 3 for 16 KiB values, 4 for
 * record groups and values in parts) at mount
 * with nothing else changed; a format this kernel does
 * not know is refused rather than replayed.
 */

/*
 * Values in parts (2026-12-06): up to 128 KiB (64 KiB before 2026-12-10) under one name, written as a
 * group of 16 KiB records; parts are hidden and follow their object.
 */
static uint8_t multi_list[OPEN400I_OBJECT_LIST_MAX_BYTES];

static int multi_check(const char *name, uint32_t size, uint8_t seed)
{
    for (uint32_t i = 0; i < size; ++i) crash_value[i] = (uint8_t)(i * 13U + seed);
    return object_store_get(name, (uint32_t)strlen(name), crash_read, sizeof(crash_read)) ==
               (int)size && memcmp(crash_read, crash_value, size) == 0;
}

static int multi_put(const char *name, uint32_t size, uint8_t seed)
{
    for (uint32_t i = 0; i < size; ++i) crash_value[i] = (uint8_t)(i * 13U + seed);
    return object_store_put(name, (uint32_t)strlen(name), crash_value, size);
}

static int verify_multipart_values(void)
{
    memset(test_disk, 0, sizeof(test_disk));
    write_count = 0;
    fail_write_number = 0;
    tear_write_number = 0;
    crash_from = 0;
    uint32_t objects = 0, capacity = 0, used = 0, log_capacity = 0, bank = 0;
    if (object_store_init() != 0 || multi_put("MP/A", 40000U, 1) != 0 ||
        !multi_check("MP/A", 40000U, 1) || object_store_init() != 0 ||
        !multi_check("MP/A", 40000U, 1) ||
        object_store_get("MP/A", 4, crash_read, 16384U) != -28 ||
        object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) != 0 ||
        objects != 3U) {
        fputs("a 40000-byte value did not round-trip in 3 parts\n", stderr);
        return 0;
    }
    int listed = object_store_list(multi_list, sizeof(multi_list));
    uint32_t size = ((uint32_t)multi_list[32] << 24) | ((uint32_t)multi_list[33] << 16) |
                    ((uint32_t)multi_list[34] << 8) | multi_list[35];
    if (listed != 1 || strcmp((const char *)multi_list, "MP/A") != 0 || size != 40000U ||
        object_store_get("MP/A#2", 6, crash_read, sizeof(crash_read)) != -22 ||
        object_store_put("MP/A#2", 6, "x", 1) != -22) {
        fputs("parts are visible or reachable on their own\n", stderr);
        return 0;
    }
    /* Shrinking deletes the parts in the same group; growing adds them. */
    if (multi_put("MP/A", 9000U, 2) != 0 || !multi_check("MP/A", 9000U, 2) ||
        object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) != 0 ||
        objects != 1U || object_store_init() != 0 || !multi_check("MP/A", 9000U, 2) ||
        multi_put("MP/A", OPEN400I_OBJECT_LARGE_MAX_BYTES, 3) != 0 ||
        object_store_init() != 0 || !multi_check("MP/A", OPEN400I_OBJECT_LARGE_MAX_BYTES, 3) ||
        object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) != 0 ||
        objects != 8U || object_store_delete("MP/A", 4) != 0 ||
        object_store_get("MP/A", 4, crash_read, sizeof(crash_read)) != -2 ||
        object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) != 0 ||
        objects != 0U || object_store_init() != 0 ||
        object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) != 0 ||
        objects != 0U) {
        fputs("parts were not replaced or deleted with their object\n", stderr);
        return 0;
    }
    /* A name that leaves no room for "#n" cannot hold a large value. */
    if (multi_put("ABCDEFGHIJKLMNO/ABCDEFGHIJKLMN", 20000U, 4) != -7 ||
        multi_put("ABCDEFGHIJKLMNO/ABCDEFGHIJKLM", 20000U, 4) != 0) {
        fputs("long names with parts were not handled\n", stderr);
        return 0;
    }
    /* Authority is the object's: parts need none of their own. */
    for (uint32_t i = 0; i < 30000U; ++i) crash_value[i] = (uint8_t)i;
    if (object_store_put_as(1000U, "U/BIG", 5, crash_value, 30000U) != 0 ||
        object_store_get_as(2000U, "U/BIG", 5, crash_read, sizeof(crash_read)) != -13 ||
        object_store_delete_as(2000U, "U/BIG", 5) != -13 ||
        object_store_put_as(2000U, "U/BIG", 5, crash_value, 20000U) != -13 ||
        object_store_set_public_read_as(1000U, "U/BIG", 5, 1) != 0 ||
        object_store_get_as(2000U, "U/BIG", 5, crash_read, sizeof(crash_read)) != 30000 ||
        memcmp(crash_read, crash_value, 30000U) != 0 ||
        object_store_count_owned(1000U) != 1) {
        fputs("authority of a value in parts is wrong\n", stderr);
        return 0;
    }
    /* A group cut off before its last record is dropped as a whole. */
    if (multi_put("MP/C", 20000U, 5) != 0) return 0;
    uint32_t before = write_count;
    crash_from = before + 40U; /* part 2 commits, part 3 is cut off */
    int r = multi_put("MP/C", 50000U, 6);
    crash_from = 0;
    if (r == 0 || object_store_init() != 1 || !multi_check("MP/C", 20000U, 5) ||
        multi_put("MP/D", 100U, 7) != 0 || object_store_init() != 0 ||
        !multi_check("MP/D", 100U, 7) || !multi_check("MP/C", 20000U, 5)) {
        fputs("a partial group was not dropped cleanly\n", stderr);
        return 0;
    }
    puts("Values in parts: grow, shrink, delete, hidden parts, authority, partial group OK");
    return 1;
}

static int verify_selector_upgrade(void)
{
    memset(test_disk, 0, sizeof(test_disk));
    write_count = 0;
    fail_write_number = 0;
    tear_write_number = 0;
    uint8_t bytes[8] = {0};
    if (object_store_init() != 0 ||
        object_store_put("DEMO/KEEP", 9, "kept", 4) != 0 ||
        test_disk[OBJECT_SELECTOR_FIRST][19] != 4U) {
        fputs("new selectors are not format 4\n", stderr);
        return 0;
    }
    make_selector_format1(0U);
    if (object_store_init() != 0 || test_disk[OBJECT_SELECTOR_FIRST][19] != 4U ||
        object_store_get("DEMO/KEEP", 9, bytes, sizeof(bytes)) != 4 ||
        memcmp(bytes, "kept", 4) != 0) {
        fputs("format 1 selector was not upgraded in place\n", stderr);
        return 0;
    }
    test_disk[OBJECT_SELECTOR_FIRST][19] = 5U;
    if (object_store_init() >= 0) {
        fputs("unknown selector format was mounted\n", stderr);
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
    static uint8_t too_large[OPEN400I_OBJECT_LARGE_MAX_BYTES + 1U];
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
    for (uint32_t i = 0; i + 1U < OPEN400I_OBJECT_MAX_COUNT; ++i) {
        extra_name[5] = (char)('A' + i / 100U);
        extra_name[6] = (char)('0' + i / 10U % 10U);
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
    if (object_store_list(list_buffer, sizeof(list_buffer)) != (int)OPEN400I_OBJECT_MAX_COUNT ||
        object_store_list(list_buffer, OPEN400I_OBJECT_LIST_ENTRY_BYTES) != -28 ||
        object_store_init() < 0 ||
        object_store_list(list_buffer, sizeof(list_buffer)) != (int)OPEN400I_OBJECT_MAX_COUNT ||
        !expect_value(2047)) {
        fputs("full object list did not survive remount\n", stderr);
        return 15;
    }

    /* For a one-sector value, writes are payload, record header, then commit. */
    if (!verify_interrupted_write(1U, "interrupted payload") ||
        !verify_interrupted_write(3U, "interrupted commit"))
        return 18;
    if (!verify_object_authority()) return 19;
    if (!verify_rewrite_during_compaction()) return 20;
    if (!verify_selector_upgrade()) return 21;
    if (!verify_private_authority()) return 22;
    if (!verify_authorization_lists()) return 23;
    if (!verify_large_values()) return 24;
    if (!verify_storage_recovery()) return 25;
    if (!verify_block_batches()) return 26;
    if (!verify_crash_points(0, 0)) return 27;
    if (!verify_multipart_values()) return 28;
    if (!verify_crash_points(1, 0)) return 29;
    if (!verify_crash_points(0, 3)) return 30;
    if (!verify_crash_points(1, 4)) return 31;
    if (!verify_crash_points(0, CRASH_OPS)) return 32;
    if (!verify_transaction_groups()) return 33;

    puts("Object-store compaction, recovery, limits, rewrite-during-compaction, ownership transfer, SYSTEM guard, private authorities, authorization lists, storage-error recovery, transactions, and remount OK");
    return 0;
}
