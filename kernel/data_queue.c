/*
 * Data queues (2026-12-06): a first-in, first-out list of short text
 * entries kept in one ordinary object, so object authority decides who may
 * read (display) or change (send, receive, clear) a queue.
 *
 * Layout: "O4DQ0001", maximum entry length (4, 1-128), entry count (4), then
 * the entries oldest first, each a length (2, at most the maximum) and
 * maximum-length bytes (unused bytes zero), then FNV-1a over everything
 * before it. Receiving moves the remaining entries forward.
 *
 * Keyed queues (2026-12-06) use the magic "O4DQ0002" and keep the key
 * length (1-32, at most the maximum) in the upper 16 bits of the
 * maximum-length word; the rest of the layout is the same, so unkeyed
 * queues are unchanged. An entry's key is its first KEYLEN characters
 * (blank-padded when the entry is shorter): unlike IBM i keyed data
 * queues, the key is part of the entry, not a separate value. A keyed
 * receive takes the oldest entry whose key compares to the given key as
 * asked (=, <>, >, >=, <, <=); -61 when none does.
 *
 * The console commands (kernel.c) and the program interface (user.c) both
 * use these functions. Results are 0 or a byte count, or a negative error:
 * an object-store error (-2 not found, -13 no authority, ...), -74 not a
 * valid queue, -90 entry longer than the maximum, -28 queue full, -11 queue
 * empty, -75 the caller's buffer is shorter than the entry, -22 bad input.
 * data_queue_failed_saving() says whether the last failure was the write.
 */
#include "open400i.h"
#include "open400i_abi.h"

#define DQ_HEADER_BYTES 16U

static uint8_t dq_buffer[OPEN400I_OBJECT_MAX_BYTES];
static uint32_t dq_maxlen;
static uint32_t dq_keylen; /* 0: not keyed */
static uint32_t dq_count;
static int dq_save_failed;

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

uint32_t data_queue_capacity(uint32_t maxlen)
{
    return (OPEN400I_OBJECT_MAX_BYTES - DQ_HEADER_BYTES - 4U) / (2U + maxlen);
}

static uint8_t *entry_at(uint32_t index)
{
    return dq_buffer + DQ_HEADER_BYTES + index * (2U + dq_maxlen);
}

uint32_t data_queue_maxlen(void) { return dq_maxlen; }
uint32_t data_queue_keylen(void) { return dq_keylen; }
uint32_t data_queue_count(void) { return dq_count; }
int data_queue_failed_saving(void) { return dq_save_failed; }

/* Entry `index` (from 0) of the last loaded queue, and its length. */
const char *data_queue_entry(uint32_t index, uint32_t *length)
{
    const uint8_t *entry = entry_at(index);
    *length = (uint32_t)entry[0] << 8 | entry[1];
    return (const char *)entry + 2;
}

int data_queue_load_as(uint32_t user_id, const char *name, uint32_t name_length)
{
    dq_save_failed = 0;
    int result = object_store_get_as(user_id, name, name_length, dq_buffer,
                                     sizeof(dq_buffer));
    if (result < 0) return result;
    static const char magic[] = "O4DQ000";
    int valid = result >= (int)(DQ_HEADER_BYTES + 4U);
    for (uint32_t i = 0; valid && i < 7U; ++i)
        if (dq_buffer[i] != (uint8_t)magic[i]) valid = 0;
    int keyed = valid && dq_buffer[7] == '2';
    if (valid && !keyed && dq_buffer[7] != '1') valid = 0;
    if (valid) {
        uint32_t word = get_be32(dq_buffer + 8);
        dq_maxlen = word & 0xFFFFU;
        dq_keylen = word >> 16;
        dq_count = get_be32(dq_buffer + 12);
        valid = dq_maxlen >= 1U && dq_maxlen <= OPEN400I_DATA_QUEUE_MAX_ENTRY &&
                dq_count <= data_queue_capacity(dq_maxlen) &&
                (keyed ? dq_keylen >= 1U && dq_keylen <= OPEN400I_DATA_QUEUE_MAX_KEY &&
                         dq_keylen <= dq_maxlen
                       : dq_keylen == 0U);
    }
    uint32_t body = valid ? DQ_HEADER_BYTES + dq_count * (2U + dq_maxlen) : 0U;
    if (valid && ((uint32_t)result != body + 4U ||
                  get_be32(dq_buffer + body) != fnv1a(dq_buffer, body))) valid = 0;
    for (uint32_t i = 0; valid && i < dq_count; ++i) {
        uint32_t length = 0;
        (void)data_queue_entry(i, &length);
        if (length > dq_maxlen) valid = 0;
    }
    if (!valid) {
        dq_count = 0;
        dq_keylen = 0;
        return -74;
    }
    return 0;
}

static int save_as(uint32_t user_id, const char *name, uint32_t name_length)
{
    uint32_t body = DQ_HEADER_BYTES + dq_count * (2U + dq_maxlen);
    put_be32(dq_buffer + 8, dq_keylen << 16 | dq_maxlen);
    put_be32(dq_buffer + 12, dq_count);
    put_be32(dq_buffer + body, fnv1a(dq_buffer, body));
    int result = object_store_put_as(user_id, name, name_length, dq_buffer, body + 4U);
    if (result != 0) {
        dq_save_failed = 1;
        return result < 0 ? result : -5;
    }
    return 0;
}

/*
 * Writes a new, empty queue (the caller has checked the name is free);
 * keylen 0 makes an unkeyed queue in the original format.
 */
int data_queue_create_keyed_as(uint32_t user_id, const char *name,
                               uint32_t name_length, uint32_t maxlen,
                               uint32_t keylen)
{
    if (maxlen < 1U || maxlen > OPEN400I_DATA_QUEUE_MAX_ENTRY ||
        keylen > OPEN400I_DATA_QUEUE_MAX_KEY || keylen > maxlen) return -22;
    static const char magic[] = "O4DQ0001";
    for (uint32_t i = 0; i < 8U; ++i) dq_buffer[i] = (uint8_t)magic[i];
    if (keylen != 0) dq_buffer[7] = '2';
    dq_maxlen = maxlen;
    dq_keylen = keylen;
    dq_count = 0;
    dq_save_failed = 0;
    return save_as(user_id, name, name_length);
}

int data_queue_create_as(uint32_t user_id, const char *name, uint32_t name_length,
                         uint32_t maxlen)
{
    return data_queue_create_keyed_as(user_id, name, name_length, maxlen, 0U);
}

int data_queue_send_as(uint32_t user_id, const char *name, uint32_t name_length,
                       const char *data, uint32_t length)
{
    int result = data_queue_load_as(user_id, name, name_length);
    if (result != 0) return result;
    if (length > dq_maxlen) return -90;
    if (dq_count >= data_queue_capacity(dq_maxlen)) return -28;
    uint8_t *entry = entry_at(dq_count);
    entry[0] = (uint8_t)(length >> 8);
    entry[1] = (uint8_t)length;
    for (uint32_t n = 0; n < dq_maxlen; ++n)
        entry[2U + n] = n < length ? (uint8_t)data[n] : 0U;
    ++dq_count;
    result = save_as(user_id, name, name_length);
    return result != 0 ? result : (int)dq_count;
}

/* Compares entry `index`'s key with key (both blank-padded to KEYLEN). */
static int key_compare(uint32_t index, const char *key, uint32_t key_length)
{
    uint32_t length = 0;
    const char *text = data_queue_entry(index, &length);
    for (uint32_t n = 0; n < dq_keylen; ++n) {
        uint8_t a = n < length ? (uint8_t)text[n] : (uint8_t)' ';
        uint8_t b = n < key_length ? (uint8_t)key[n] : (uint8_t)' ';
        if (a != b) return a < b ? -1 : 1;
    }
    return 0;
}

static int key_matches(int compare, uint32_t order)
{
    switch (order) {
    case OPEN400I_DTAQ_KEY_EQ: return compare == 0;
    case OPEN400I_DTAQ_KEY_NE: return compare != 0;
    case OPEN400I_DTAQ_KEY_GT: return compare > 0;
    case OPEN400I_DTAQ_KEY_GE: return compare >= 0;
    case OPEN400I_DTAQ_KEY_LT: return compare < 0;
    default: return compare <= 0;
    }
}

/*
 * Copies an entry into out and removes it; returns its length. With
 * key_length 0 that is the oldest entry; otherwise (keyed queues only) the
 * oldest whose key compares to key as `order` (OPEN400I_DTAQ_KEY_*) asks,
 * or -61 when none does. -22 for a key on an unkeyed queue, a key longer
 * than KEYLEN, or an unknown order. The entry stays when out is too small
 * (-75) or the write fails.
 */
int data_queue_receive_key_as(uint32_t user_id, const char *name,
                              uint32_t name_length, const char *key,
                              uint32_t key_length, uint32_t order,
                              char *out, uint32_t capacity)
{
    int result = data_queue_load_as(user_id, name, name_length);
    if (result != 0) return result;
    if (key_length != 0 && (dq_keylen == 0 || key_length > dq_keylen ||
                            order > OPEN400I_DTAQ_KEY_LE)) return -22;
    if (dq_count == 0) return -11;
    uint32_t index = 0;
    if (key_length != 0) {
        while (index < dq_count &&
               !key_matches(key_compare(index, key, key_length), order)) ++index;
        if (index == dq_count) return -61;
    }
    uint32_t length = 0;
    const char *text = data_queue_entry(index, &length);
    if (length > capacity) return -75;
    for (uint32_t n = 0; n < length; ++n) out[n] = text[n];
    uint32_t entry_bytes = 2U + dq_maxlen;
    uint8_t *base = entry_at(index);
    for (uint32_t i = 0; i + entry_bytes < (dq_count - index) * entry_bytes; ++i)
        base[i] = base[i + entry_bytes];
    --dq_count;
    result = save_as(user_id, name, name_length);
    return result != 0 ? result : (int)length;
}

int data_queue_receive_as(uint32_t user_id, const char *name, uint32_t name_length,
                          char *out, uint32_t capacity)
{
    return data_queue_receive_key_as(user_id, name, name_length, 0, 0U, 0U,
                                     out, capacity);
}

int data_queue_clear_as(uint32_t user_id, const char *name, uint32_t name_length)
{
    int result = data_queue_load_as(user_id, name, name_length);
    if (result != 0) return result;
    dq_count = 0;
    return save_as(user_id, name, name_length);
}
