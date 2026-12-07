/*
 * Fixed-point decimal arithmetic for script *DEC variables with decimal
 * places (2026-12-06), in the spirit of CL's packed decimal: values have up
 * to OPEN400I_DECIMAL_MAX_DIGITS digits in all, a fixed number of them after
 * the decimal point, and every result is cut to the target's decimal places
 * (truncated toward zero, never rounded) and must fit its total digits.
 *
 * Values travel as text ("-12.50"); the arithmetic is exact. A value is a
 * sign and a magnitude scaled by 10^scale. Intermediate results use 128-bit
 * unsigned magnitudes; the kernel links without libgcc, so division of a
 * 128-bit number is done here bit by bit rather than with the / operator.
 * Unlike IBM i the value is not kept as packed BCD bytes: only the decimal
 * semantics (digits, decimal places, truncation, overflow) are modelled.
 */
#include "open400i.h"

typedef open400i_u128 u128;

static u128 power_of_ten(uint32_t exponent)
{
    u128 value = 1;
    for (uint32_t i = 0; i < exponent; ++i) value *= 10U;
    return value;
}

/* Quotient and remainder of n / d (d != 0), without a libgcc call. */
static u128 divide_u128(u128 n, u128 d, u128 *remainder)
{
    u128 quotient = 0, rest = 0;
    for (int bit = 127; bit >= 0; --bit) {
        rest = (rest << 1) | ((n >> bit) & 1U);
        if (rest >= d) {
            rest -= d;
            quotient |= (u128)1 << bit;
        }
    }
    if (remainder != 0) *remainder = rest;
    return quotient;
}

/* "[-+]digits[.digits]" with at most 30 digits; 1 if valid. */
int open400i_decimal_parse(const char *text, struct open400i_decimal *out)
{
    uint32_t i = 0, digits = 0, scale = 0;
    int point = 0;
    out->negative = 0;
    out->magnitude = 0;
    if (text[i] == '-' || text[i] == '+') out->negative = text[i++] == '-';
    for (;; ++i) {
        char c = text[i];
        if (c == '.' && !point) {
            if (digits == 0) return 0; /* a digit must come before the point */
            point = 1;
            continue;
        }
        if (c < '0' || c > '9') break;
        if (++digits > 30U) return 0;
        out->magnitude = out->magnitude * 10U + (uint64_t)(c - '0');
        if (point) ++scale;
    }
    if (text[i] != '\0' || digits == 0 || (point && scale == 0)) return 0;
    out->scale = scale;
    if (out->magnitude == 0) out->negative = 0;
    return 1;
}

/* Number of decimal digits in the integer part of the value. */
static uint32_t integer_digits(const struct open400i_decimal *value)
{
    u128 whole = divide_u128(value->magnitude, power_of_ten(value->scale), 0);
    uint32_t count = 0;
    while (whole != 0) {
        whole = divide_u128(whole, 10U, 0);
        ++count;
    }
    return count;
}

/*
 * Brings value to `scale` decimal places (cutting extra places) and checks
 * it fits `digits` digits in all. 1, or 0 if it does not fit.
 */
int open400i_decimal_fit(struct open400i_decimal *value, uint32_t digits, uint32_t scale)
{
    if (scale > digits || digits > OPEN400I_DECIMAL_MAX_DIGITS) return 0;
    if (value->scale > scale) {
        value->magnitude = divide_u128(value->magnitude,
                                       power_of_ten(value->scale - scale), 0);
    } else if (value->scale < scale) {
        if (value->magnitude > divide_u128(~(u128)0, power_of_ten(scale - value->scale), 0))
            return 0;
        value->magnitude *= power_of_ten(scale - value->scale);
    }
    value->scale = scale;
    if (value->magnitude == 0) value->negative = 0;
    return integer_digits(value) <= digits - scale;
}

/*
 * result = a op b (op one of + - * /), at the target's scale; the caller
 * checks the digits with open400i_decimal_fit. Returns 1, 0 for an
 * unknown op or a result too large to compute, -1 for division by zero.
 */
int open400i_decimal_operate(const struct open400i_decimal *a, char op,
                             const struct open400i_decimal *b, uint32_t scale,
                             struct open400i_decimal *result)
{
    if (a->scale > 30U || b->scale > 30U || scale > 30U) return 0;
    if (op == '+' || op == '-') {
        uint32_t common = a->scale > b->scale ? a->scale : b->scale;
        u128 x = a->magnitude * power_of_ten(common - a->scale);
        u128 y = b->magnitude * power_of_ten(common - b->scale);
        int x_negative = a->negative;
        int y_negative = op == '-' ? !b->negative : b->negative;
        if (x_negative == y_negative) {
            result->magnitude = x + y;
            result->negative = x_negative;
        } else if (x >= y) {
            result->magnitude = x - y;
            result->negative = x_negative;
        } else {
            result->magnitude = y - x;
            result->negative = y_negative;
        }
        result->scale = common;
    } else if (op == '*') {
        /* Operands come from parse (at most 30 digits each); keep the
         * product within 38 digits so it fits 128 bits. */
        if (a->magnitude != 0 && b->magnitude > divide_u128(~(u128)0, a->magnitude, 0))
            return 0;
        result->magnitude = a->magnitude * b->magnitude;
        result->negative = a->negative != b->negative;
        result->scale = a->scale + b->scale;
    } else if (op == '/') {
        if (b->magnitude == 0) return -1;
        /* q = a * 10^(scale + b.scale - a.scale) / b, truncated. */
        int32_t exponent = (int32_t)scale + (int32_t)b->scale - (int32_t)a->scale;
        u128 numerator = a->magnitude;
        u128 denominator = b->magnitude;
        if (exponent >= 0) {
            if (exponent > 38 ||
                numerator > divide_u128(~(u128)0, power_of_ten((uint32_t)exponent), 0))
                return 0;
            numerator *= power_of_ten((uint32_t)exponent);
        } else {
            if (-exponent > 38) return 0;
            u128 scaled = power_of_ten((uint32_t)-exponent);
            if (denominator > divide_u128(~(u128)0, scaled, 0)) {
                numerator = 0;
                denominator = 1;
            } else {
                denominator *= scaled;
            }
        }
        result->magnitude = divide_u128(numerator, denominator, 0);
        result->negative = a->negative != b->negative;
        result->scale = scale;
    } else {
        return 0;
    }
    if (result->magnitude == 0) result->negative = 0;
    return 1;
}

/* Writes the value with exactly value->scale decimal places; returns its
 * length (out needs 2 + 39 + 1 bytes at most). */
uint32_t open400i_decimal_format(const struct open400i_decimal *value, char *out)
{
    char digits[48];
    uint32_t count = 0;
    u128 rest = value->magnitude;
    do {
        u128 remainder = 0;
        rest = divide_u128(rest, 10U, &remainder);
        digits[count++] = (char)('0' + (uint32_t)remainder);
    } while (rest != 0 && count < sizeof(digits));
    while (count <= value->scale) digits[count++] = '0';
    uint32_t length = 0;
    if (value->negative && value->magnitude != 0) out[length++] = '-';
    while (count != 0) {
        if (count == value->scale) out[length++] = '.';
        out[length++] = digits[--count];
    }
    out[length] = '\0';
    return length;
}

/* -1, 0 or 1 as a is less than, equal to or greater than b. */
int open400i_decimal_compare(const struct open400i_decimal *a, const struct open400i_decimal *b)
{
    struct open400i_decimal difference;
    if (open400i_decimal_operate(a, '-', b, a->scale > b->scale ? a->scale : b->scale,
                                 &difference) != 1)
        return 0;
    if (difference.magnitude == 0) return 0;
    return difference.negative ? -1 : 1;
}
