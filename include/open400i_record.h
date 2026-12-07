/*
 * Field helpers for MI programs (2026-12-06), header-only. A program asks
 * the kernel for a file's layout with open400i_record_describe() (MI call
 * 20) and then reads or changes fields inside a record buffer it got from
 * the record calls. Nothing here calls the kernel except the describe call;
 * an update still goes through open400i_record_update(), which checks number
 * fields again.
 *
 * Description buffer (OPEN400I_RECORD_DESCRIBE_MAX_BYTES at most), all
 * integers big-endian: record length (2), key length (2), field count (2),
 * slot count (2: records ever added, deleted ones included; since
 * 2026-12-07, zero before), then per field 16 bytes: name (10, blank-padded), type
 * ('A' text, 'S' signed number, 'L' date YYYY-MM-DD, 'T' time HH:MM:SS,
 * 'Z' timestamp YYYY-MM-DD-HH.MM.SS), length (1), offset in the record (2), two
 * zero bytes.
 */
#ifndef OPEN400I_RECORD_H
#define OPEN400I_RECORD_H

#include "open400i_abi.h"

#define OPEN400I_RECORD_DESCRIBE_HEADER 8U
#define OPEN400I_RECORD_DESCRIBE_FIELD 16U

static inline uint32_t open400i_desc_u16(const unsigned char *p)
{
    return ((uint32_t)p[0] << 8) | (uint32_t)p[1];
}

static inline uint32_t open400i_record_desc_length(const unsigned char *desc)
{
    return open400i_desc_u16(desc);
}

static inline uint32_t open400i_record_desc_count(const unsigned char *desc)
{
    return desc[5]; /* desc[4] holds flags since 2026-12-07 */
}

static inline const unsigned char *open400i_record_desc_field(const unsigned char *desc,
                                                              uint32_t index)
{
    return desc + OPEN400I_RECORD_DESCRIBE_HEADER + index * OPEN400I_RECORD_DESCRIBE_FIELD;
}

/* Index of the field called `name` (any case, up to 10 characters), or -1. */
static inline int open400i_record_field_find(const unsigned char *desc, const char *name)
{
    uint32_t length = 0;
    while (name[length] != '\0') ++length;
    for (uint32_t i = 0; i < open400i_record_desc_count(desc) && length <= 10U; ++i) {
        const unsigned char *field = open400i_record_desc_field(desc, i);
        uint32_t n = 0;
        for (; n < 10U; ++n) {
            char want = n < length ? name[n] : ' ';
            if (want >= 'a' && want <= 'z') want = (char)(want - 'a' + 'A');
            if ((char)field[n] != want) break;
        }
        if (n == 10U) return (int)i;
    }
    return -1;
}

/* The number in S field `index` of `record`: 0, or -22 if it is not one. */
static inline int open400i_record_get_number(const char *record, const unsigned char *desc,
                                             uint32_t index, long *value)
{
    const unsigned char *field = open400i_record_desc_field(desc, index);
    if (field[10] != 'S') return -22;
    const char *text = record + open400i_desc_u16(field + 12);
    uint32_t length = field[11];
    uint32_t n = 0;
    int negative = text[0] == '-';
    long result = 0;
    if (negative) ++n;
    if (n == length) return -22;
    for (; n < length; ++n) {
        if (text[n] < '0' || text[n] > '9') return -22;
        result = result * 10 + (text[n] - '0');
    }
    *value = negative ? -result : result;
    return 0;
}

/* Stores `value` in S field `index`, zero-filled: 0, or -90 if it does not fit. */
static inline int open400i_record_set_number(char *record, const unsigned char *desc,
                                             uint32_t index, long value)
{
    const unsigned char *field = open400i_record_desc_field(desc, index);
    if (field[10] != 'S') return -22;
    uint32_t length = field[11];
    char digits[12];
    uint32_t count = 0;
    unsigned long magnitude = value < 0 ? 0UL - (unsigned long)value : (unsigned long)value;
    do {
        digits[count++] = (char)('0' + magnitude % 10U);
        magnitude /= 10U;
    } while (magnitude != 0 && count < sizeof(digits));
    if (count + (value < 0 ? 1U : 0U) > length) return -90;
    char *text = record + open400i_desc_u16(field + 12);
    uint32_t at = 0;
    if (value < 0) text[at++] = '-';
    while (at + count < length) text[at++] = '0';
    while (count != 0) text[at++] = digits[--count];
    return 0;
}

/* Copies A or S field `index` (blank-padded as stored) to out; returns its length. */
static inline uint32_t open400i_record_get_text(const char *record, const unsigned char *desc,
                                                uint32_t index, char *out)
{
    const unsigned char *field = open400i_record_desc_field(desc, index);
    const char *text = record + open400i_desc_u16(field + 12);
    for (uint32_t n = 0; n < field[11]; ++n) out[n] = text[n];
    return field[11];
}

/* Stores text in A field `index`, padded with blanks: 0, or -90 if too long.
 * Also takes an L (date), T (time) or Z (timestamp) field; the kernel refuses a record whose date is
 * not a real YYYY-MM-DD day when it is written (-22). */
static inline int open400i_record_set_text(char *record, const unsigned char *desc,
                                           uint32_t index, const char *text, uint32_t length)
{
    const unsigned char *field = open400i_record_desc_field(desc, index);
    if (field[10] != 'A' && field[10] != 'L' && field[10] != 'T' && field[10] != 'Z')
        return -22;
    if (length > field[11]) return -90;
    char *target = record + open400i_desc_u16(field + 12);
    for (uint32_t n = 0; n < field[11]; ++n) target[n] = n < length ? text[n] : ' ';
    return 0;
}

#endif
