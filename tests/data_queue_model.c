/*
 * Host model test for kernel/data_queue.c against a one-object fake store:
 * FIFO order, empty and short-buffer results, MAXLEN and capacity limits,
 * a failed write leaving the stored queue unchanged, and damage detection;
 * keyed queues (2026-12-06): key orders, padding, -61, and format checks.
 */
#include <stdio.h>
#include <string.h>

#include "open400i.h"
#include "open400i_abi.h"

static uint8_t stored[OPEN400I_OBJECT_MAX_BYTES];
static uint32_t stored_length;
static int stored_present;
static int fail_next_put;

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

static const char q[] = "DEMO/Q";
#define QN q, (uint32_t)(sizeof(q) - 1U)

int main(void)
{
    char out[OPEN400I_DATA_QUEUE_MAX_ENTRY];
    CHECK(data_queue_load_as(1000U, QN) == -2, 1, "missing queue was not reported");
    CHECK(data_queue_create_as(1000U, QN, 0U) == -22 &&
          data_queue_create_as(1000U, QN, 129U) == -22, 2, "bad MAXLEN was accepted");
    CHECK(data_queue_create_as(1000U, QN, 8U) == 0 && stored_length == 20U, 3,
          "empty queue has the wrong size");
    CHECK(data_queue_receive_as(1000U, QN, out, sizeof(out)) == -11, 4,
          "empty queue did not return -11");
    CHECK(data_queue_send_as(1000U, QN, "one", 3U) == 1 &&
          data_queue_send_as(1000U, QN, "two22", 5U) == 2 &&
          data_queue_send_as(1000U, QN, "", 0U) == 3, 5, "sends failed");
    CHECK(data_queue_send_as(1000U, QN, "123456789", 9U) == -90, 6,
          "entry longer than MAXLEN was accepted");
    CHECK(data_queue_receive_as(1000U, QN, out, 2U) == -75 &&
          data_queue_load_as(1000U, QN) == 0 && data_queue_count() == 3, 7,
          "short buffer removed the entry");
    CHECK(data_queue_receive_as(1000U, QN, out, sizeof(out)) == 3 &&
          memcmp(out, "one", 3) == 0, 8, "first entry was not received first");
    fail_next_put = 1;
    CHECK(data_queue_receive_as(1000U, QN, out, sizeof(out)) == -5 &&
          data_queue_failed_saving() &&
          data_queue_load_as(1000U, QN) == 0 && data_queue_count() == 2, 9,
          "failed write changed the stored queue");
    uint32_t length = 0;
    CHECK(memcmp(data_queue_entry(0, &length), "two22", 5) == 0 && length == 5U, 10,
          "entry accessor is wrong");
    CHECK(data_queue_receive_as(1000U, QN, out, sizeof(out)) == 5 &&
          data_queue_receive_as(1000U, QN, out, sizeof(out)) == 0 &&
          data_queue_receive_as(1000U, QN, out, sizeof(out)) == -11, 11,
          "remaining entries were not received in order");
    uint32_t capacity = data_queue_capacity(8U);
    for (uint32_t i = 0; i < capacity; ++i)
        CHECK(data_queue_send_as(1000U, QN, "x", 1U) == (int)(i + 1U), 12, "fill failed");
    CHECK(data_queue_send_as(1000U, QN, "x", 1U) == -28 && capacity == 1636U, 13,
          "full queue accepted another entry");
    CHECK(data_queue_clear_as(1000U, QN) == 0 && data_queue_load_as(1000U, QN) == 0 &&
          data_queue_count() == 0, 14, "clear failed");
    stored[stored_length - 1U] ^= 1U;
    CHECK(data_queue_load_as(1000U, QN) == -74 &&
          data_queue_send_as(1000U, QN, "x", 1U) == -74, 15, "damaged queue was accepted");
    stored[stored_length - 1U] ^= 1U;
    stored[0] = 'X';
    CHECK(data_queue_load_as(1000U, QN) == -74, 16, "wrong magic was accepted");
    stored[0] = 'O';
    /* Keyed queues (2026-12-06). */
    CHECK(data_queue_create_keyed_as(1000U, QN, 8U, 9U) == -22 &&
          data_queue_create_keyed_as(1000U, QN, 64U, 33U) == -22, 17,
          "bad KEYLEN was accepted");
    CHECK(data_queue_create_keyed_as(1000U, QN, 10U, 3U) == 0 && stored[7] == '2' &&
          data_queue_load_as(1000U, QN) == 0 && data_queue_keylen() == 3U &&
          data_queue_maxlen() == 10U, 18, "keyed queue header is wrong");
    CHECK(data_queue_send_as(1000U, QN, "BBBone", 6U) == 1 &&
          data_queue_send_as(1000U, QN, "AAAtwo", 6U) == 2 &&
          data_queue_send_as(1000U, QN, "BBBthree", 8U) == 3 &&
          data_queue_send_as(1000U, QN, "C", 1U) == 4, 19, "keyed sends failed");
    CHECK(data_queue_receive_key_as(1000U, QN, "BBB", 3U, OPEN400I_DTAQ_KEY_EQ,
                                    out, sizeof(out)) == 6 &&
          memcmp(out, "BBBone", 6) == 0, 20, "EQ did not take the oldest match");
    CHECK(data_queue_receive_key_as(1000U, QN, "ZZZ", 3U, OPEN400I_DTAQ_KEY_EQ,
                                    out, sizeof(out)) == -61 &&
          data_queue_load_as(1000U, QN) == 0 && data_queue_count() == 3, 21,
          "a missing key was not -61 or changed the queue");
    /* "C" is blank-padded to "C  ", which sorts after "BBB". */
    CHECK(data_queue_receive_key_as(1000U, QN, "BBB", 3U, OPEN400I_DTAQ_KEY_GT,
                                    out, sizeof(out)) == 1 && out[0] == 'C', 22,
          "GT or key padding is wrong");
    CHECK(data_queue_receive_key_as(1000U, QN, "B", 1U, OPEN400I_DTAQ_KEY_LT,
                                    out, sizeof(out)) == 6 &&
          memcmp(out, "AAAtwo", 6) == 0, 23, "LT with a short key is wrong");
    CHECK(data_queue_receive_key_as(1000U, QN, "BBB", 3U, OPEN400I_DTAQ_KEY_EQ, out, 2U) == -75 &&
          data_queue_receive_key_as(1000U, QN, "BBBB", 4U, OPEN400I_DTAQ_KEY_EQ, out, 9U) == -22 &&
          data_queue_receive_key_as(1000U, QN, "BBB", 3U, 6U, out, 9U) == -22, 24,
          "short buffer, long key or bad order was not refused");
    CHECK(data_queue_receive_key_as(1000U, QN, "AAA", 3U, OPEN400I_DTAQ_KEY_NE,
                                    out, sizeof(out)) == 8 &&
          data_queue_receive_key_as(1000U, QN, "AAA", 3U, OPEN400I_DTAQ_KEY_GE,
                                    out, sizeof(out)) == -11, 25,
          "NE or the empty keyed queue is wrong");
    CHECK(data_queue_send_as(1000U, QN, "xy", 2U) == 1 &&
          data_queue_receive_as(1000U, QN, out, sizeof(out)) == 2, 26,
          "plain receive on a keyed queue failed");
    CHECK(data_queue_create_as(1000U, QN, 8U) == 0 && stored[7] == '1' &&
          data_queue_send_as(1000U, QN, "abc", 3U) == 1 &&
          data_queue_receive_key_as(1000U, QN, "a", 1U, OPEN400I_DTAQ_KEY_EQ,
                                    out, sizeof(out)) == -22, 27,
          "a key was accepted on an unkeyed queue");
    stored[9] = 3U; /* key length 3 in an unkeyed (0001) header, valid checksum */
    {
        uint32_t body = stored_length - 4U, hash = 2166136261U;
        for (uint32_t i = 0; i < body; ++i) { hash ^= stored[i]; hash *= 16777619U; }
        for (uint32_t i = 0; i < 4U; ++i) stored[body + i] = (uint8_t)(hash >> (24U - 8U * i));
    }
    CHECK(data_queue_load_as(1000U, QN) == -74, 28, "key length in a 0001 queue was accepted");
    puts("Data queue order, limits, rollback, keys, and damage checks OK");
    return 0;
}
