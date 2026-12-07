/*
 * QR codes (2026-12-07): a small encoder written for Open400i from the
 * public description of the symbol (ISO/IEC 18004). It makes symbols of
 * versions 1 to 6 (21 x 21 to 41 x 41 modules), byte mode, error
 * correction level L (about 7 % of the symbol may be damaged), so up to
 * 134 bytes of text. It needs no C library: kernel and host tests share it.
 */
#include "open400i_qr.h"

/* Data and error-correction codewords per block, and blocks, at level L. */
static const uint8_t qr_data_per_block[7] = {0, 19, 34, 55, 80, 108, 68};
static const uint8_t qr_ecc_per_block[7] = {0, 7, 10, 15, 20, 26, 18};
static const uint8_t qr_blocks[7] = {0, 1, 1, 1, 1, 1, 2};

static uint8_t gf_mul(uint8_t a, uint8_t b)
{
    uint8_t product = 0;
    while (b != 0) {
        if (b & 1U) product ^= a;
        a = (uint8_t)((a << 1) ^ ((a & 0x80U) ? 0x1DU : 0U)); /* x^8 = x^4+x^3+x^2+1 */
        b >>= 1;
    }
    return product;
}

/* Reed-Solomon remainder of data (length n) for `ecc` check codewords. */
static void rs_remainder(const uint8_t *data, uint32_t n, uint32_t ecc, uint8_t *out)
{
    uint8_t generator[32];
    for (uint32_t i = 0; i < ecc; ++i) generator[i] = 0;
    generator[ecc - 1U] = 1;
    uint8_t root = 1;
    for (uint32_t i = 0; i < ecc; ++i) {
        for (uint32_t j = 0; j < ecc; ++j) {
            generator[j] = gf_mul(generator[j], root);
            if (j + 1U < ecc) generator[j] ^= generator[j + 1U];
        }
        root = gf_mul(root, 2);
    }
    for (uint32_t i = 0; i < ecc; ++i) out[i] = 0;
    for (uint32_t k = 0; k < n; ++k) {
        uint8_t factor = (uint8_t)(data[k] ^ out[0]);
        for (uint32_t i = 0; i + 1U < ecc; ++i) out[i] = out[i + 1U];
        out[ecc - 1U] = 0;
        for (uint32_t i = 0; i < ecc; ++i) out[i] ^= gf_mul(generator[i], factor);
    }
}

struct qr_work {
    uint32_t size;
    uint8_t dark[QR_MAX_MODULES][QR_MAX_MODULES];
    uint8_t function[QR_MAX_MODULES][QR_MAX_MODULES];
};

static void set_function(struct qr_work *w, int x, int y, int dark)
{
    w->dark[y][x] = (uint8_t)(dark != 0);
    w->function[y][x] = 1;
}

static void finder(struct qr_work *w, int cx, int cy)
{
    for (int dy = -4; dy <= 4; ++dy)
        for (int dx = -4; dx <= 4; ++dx) {
            int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= (int)w->size || y >= (int)w->size) continue;
            int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
            int d = ax > ay ? ax : ay;
            set_function(w, x, y, d != 2 && d != 4);
        }
}

static void format_bits(struct qr_work *w, uint32_t mask)
{
    uint32_t data = (1U << 3) | mask; /* level L is 01 */
    uint32_t rem = data;
    for (int i = 0; i < 10; ++i) rem = (rem << 1) ^ ((rem >> 9) * 0x537U);
    uint32_t bits = ((data << 10) | rem) ^ 0x5412U;
    int n = (int)w->size;
    for (int i = 0; i <= 5; ++i) set_function(w, 8, i, (bits >> i) & 1U);
    set_function(w, 8, 7, (bits >> 6) & 1U);
    set_function(w, 8, 8, (bits >> 7) & 1U);
    set_function(w, 7, 8, (bits >> 8) & 1U);
    for (int i = 9; i < 15; ++i) set_function(w, 14 - i, 8, (bits >> i) & 1U);
    for (int i = 0; i < 8; ++i) set_function(w, n - 1 - i, 8, (bits >> i) & 1U);
    for (int i = 8; i < 15; ++i) set_function(w, 8, n - 15 + i, (bits >> i) & 1U);
    set_function(w, 8, n - 8, 1);
}

static int mask_bit(uint32_t mask, int x, int y)
{
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

static void apply_mask(struct qr_work *w, uint32_t mask)
{
    for (int y = 0; y < (int)w->size; ++y)
        for (int x = 0; x < (int)w->size; ++x)
            if (!w->function[y][x] && mask_bit(mask, x, y)) w->dark[y][x] ^= 1U;
}

static int module_at(const struct qr_work *w, int x, int y, int vertical)
{
    int n = (int)w->size;
    int cx = vertical ? y : x, cy = vertical ? x : y;
    if (cx < 0 || cy < 0 || cx >= n || cy >= n) return 0;
    return w->dark[cy][cx];
}

/* The usual penalty score: runs, 2 x 2 blocks, finder-like rows, balance. */
static uint32_t penalty(const struct qr_work *w)
{
    static const uint8_t pattern[2][11] = {{1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0},
                                           {0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1}};
    int n = (int)w->size;
    uint32_t score = 0;
    for (int vertical = 0; vertical < 2; ++vertical)
        for (int a = 0; a < n; ++a) {
            int run = 1;
            for (int b = 1; b <= n; ++b) {
                if (b < n && module_at(w, b, a, vertical) == module_at(w, b - 1, a, vertical)) {
                    ++run;
                    continue;
                }
                if (run >= 5) score += 3U + (uint32_t)(run - 5);
                run = 1;
            }
            for (int b = -4; b < n; ++b)
                for (int p = 0; p < 2; ++p) {
                    int k = 0;
                    while (k < 11 && module_at(w, b + k, a, vertical) == pattern[p][k]) ++k;
                    if (k == 11) score += 40U;
                }
        }
    uint32_t dark = 0;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            dark += w->dark[y][x];
            if (x + 1 < n && y + 1 < n) {
                int c = w->dark[y][x];
                if (w->dark[y][x + 1] == c && w->dark[y + 1][x] == c && w->dark[y + 1][x + 1] == c)
                    score += 3U;
            }
        }
    uint32_t total = (uint32_t)(n * n);
    uint32_t twenty = dark * 20U, ten = total * 10U;
    uint32_t diff = twenty > ten ? twenty - ten : ten - twenty;
    uint32_t k = (diff + total - 1U) / total;
    if (k > 0) score += (k - 1U) * 10U;
    return score;
}

static struct qr_work qr_best, qr_try;

int qr_encode(const char *text, uint32_t length, uint8_t modules[QR_MAX_MODULES][QR_MAX_MODULES],
              uint32_t *size)
{
    uint32_t version = 1;
    while (version <= 6U &&
           4U + 8U + 8U * length > 8U * qr_data_per_block[version] * qr_blocks[version])
        ++version;
    if (version > 6U) return 0;
    uint32_t data_total = qr_data_per_block[version] * qr_blocks[version];

    /* The bit stream: mode 0100 (bytes), an 8-bit count, the bytes, up to
     * four 0 bits, then the pad bytes EC and 11 in turn. */
    uint8_t data[136];
    for (uint32_t i = 0; i < data_total; ++i) data[i] = 0;
    uint32_t bit = 0;
#define PUT(value, count)                                                          \
    for (int b_ = (int)(count) - 1; b_ >= 0; --b_, ++bit)                          \
        if ((((uint32_t)(value)) >> b_) & 1U) data[bit >> 3] |= (uint8_t)(0x80U >> (bit & 7U));
    PUT(4U, 4);
    PUT(length, 8);
    for (uint32_t i = 0; i < length; ++i) PUT((uint8_t)text[i], 8);
    uint32_t room = data_total * 8U - bit;
    PUT(0U, room < 4U ? room : 4U);
#undef PUT
    uint32_t used = (bit + 7U) / 8U;
    for (uint32_t i = used, pad = 0; i < data_total; ++i, ++pad) data[i] = (pad & 1U) ? 0x11U : 0xECU;

    /* Blocks, their check codewords, and the interleaved sequence. */
    uint32_t blocks = qr_blocks[version], per = qr_data_per_block[version];
    uint32_t ecc = qr_ecc_per_block[version];
    uint8_t checks[2][32];
    for (uint32_t b = 0; b < blocks; ++b) rs_remainder(data + b * per, per, ecc, checks[b]);
    uint8_t codewords[172];
    uint32_t count = 0;
    for (uint32_t i = 0; i < per; ++i)
        for (uint32_t b = 0; b < blocks; ++b) codewords[count++] = data[b * per + i];
    for (uint32_t i = 0; i < ecc; ++i)
        for (uint32_t b = 0; b < blocks; ++b) codewords[count++] = checks[b][i];

    /* Function patterns. */
    struct qr_work *w = &qr_try;
    uint32_t n = 17U + 4U * version;
    w->size = n;
    for (uint32_t y = 0; y < n; ++y)
        for (uint32_t x = 0; x < n; ++x) w->dark[y][x] = w->function[y][x] = 0;
    for (uint32_t i = 0; i < n; ++i) {
        set_function(w, 6, (int)i, i % 2U == 0);
        set_function(w, (int)i, 6, i % 2U == 0);
    }
    finder(w, 3, 3);
    finder(w, (int)n - 4, 3);
    finder(w, 3, (int)n - 4);
    if (version >= 2U) {
        int c = (int)n - 7;
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) {
                int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
                set_function(w, c + dx, c + dy, (ax > ay ? ax : ay) != 1);
            }
    }
    format_bits(w, 0); /* reserves the format areas */

    /* Codewords in the zigzag order, two columns at a time from the right. */
    uint32_t i = 0;
    for (int right = (int)n - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < (int)n; ++vert)
            for (int j = 0; j < 2; ++j) {
                int x = right - j;
                int upward = ((right + 1) & 2) == 0;
                int y = upward ? (int)n - 1 - vert : vert;
                if (w->function[y][x] || i >= count * 8U) continue;
                w->dark[y][x] = (uint8_t)((codewords[i >> 3] >> (7U - (i & 7U))) & 1U);
                ++i;
            }
    }

    /* The mask with the lowest penalty. */
    uint32_t best_score = 0xFFFFFFFFU;
    for (uint32_t mask = 0; mask < 8U; ++mask) {
        apply_mask(w, mask);
        format_bits(w, mask);
        uint32_t score = penalty(w);
        if (score < best_score) {
            best_score = score;
            for (uint32_t y = 0; y < n; ++y)
                for (uint32_t x = 0; x < n; ++x) qr_best.dark[y][x] = w->dark[y][x];
        }
        apply_mask(w, mask); /* undo */
    }
    for (uint32_t y = 0; y < n; ++y)
        for (uint32_t x = 0; x < n; ++x) modules[y][x] = qr_best.dark[y][x];
    *size = n;
    return (int)version;
}
