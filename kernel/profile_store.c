/*
 * Persistent local-training profiles and salted password verifiers.
 *
 * The table is one kernel-owned object, SYSTEM/PROFILES. Format version 3
 * adds per-profile flags (security administrator, disabled, password expired),
 * a consecutive failed sign-on counter, and a persistent next-user-ID counter
 * so that a deleted profile's numeric ID is never handed to a new profile.
 * Reusing an ID would silently give the new profile ownership of every object
 * the deleted one left behind. Format version 4 (2026-12-06) appends the
 * salts and verifiers of the last OPEN400I_PASSWORD_HISTORY passwords to each
 * entry, so an owner cannot cycle back to a recent one. Versions 1-3 are
 * migrated on load (version 3 entries start with an empty history).
 * Since 2026-12-06 format 4 entries also keep the UTC date the password was
 * set (YYYYMMDD) at entry offset 72, which earlier format 4 tables left zero
 * ("not known"); no format change was needed.
 *
 * Every mutating call snapshots the table first and restores it if the object
 * store rejects the write, so memory never runs ahead of what is on disk.
 */
#include "open400i.h"
#include "open400i_abi.h"

#define PROFILE_MAGIC "O4PROF04"
#define PROFILE_VERSION 4U
#define PROFILE_HEADER_BYTES 24U
#define PROFILE_HISTORY_OFFSET 80U
#define PROFILE_ENTRY_BYTES (PROFILE_HISTORY_OFFSET + OPEN400I_PASSWORD_HISTORY * 48U)
#define V3_ENTRY_BYTES 80U
#define PROFILE_CHECKSUM_BYTES 4U
#define PROFILE_RECORD_BYTES \
    (PROFILE_HEADER_BYTES + OPEN400I_MAX_USER_PROFILES * PROFILE_ENTRY_BYTES + \
     PROFILE_CHECKSUM_BYTES)
#define V2_HEADER_BYTES 16U
#define V2_ENTRY_BYTES 64U
#define V2_MAX_PROFILES 4U
#define PROFILE_KDF_ROUNDS 10000U

static struct open400i_user_profile profiles[OPEN400I_MAX_USER_PROFILES];
static uint32_t profiles_count;
static uint32_t next_user_id;
static struct open400i_user_profile saved_profiles[OPEN400I_MAX_USER_PROFILES];
static uint32_t saved_count;
static uint32_t saved_next_user_id;
static uint8_t profile_record[PROFILE_RECORD_BYTES];

struct sha256_context {
    uint32_t state[8];
    uint64_t bit_count;
    uint8_t block[64];
    uint32_t block_used;
};

static const uint32_t sha256_round_constants[64] = {
    0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
    0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
    0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
    0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
    0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
    0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
    0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
    0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
};

static uint32_t rotate_right(uint32_t value, uint32_t count)
{
    return (value >> count) | (value << (32U - count));
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void put_be32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static void sha256_transform(struct sha256_context *ctx, const uint8_t block[64])
{
    uint32_t w[64];
    for (uint32_t i = 0; i < 16; ++i) w[i] = get_be32(block + i * 4U);
    for (uint32_t i = 16; i < 64; ++i) {
        uint32_t s0 = rotate_right(w[i - 15], 7) ^ rotate_right(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotate_right(w[i - 2], 17) ^ rotate_right(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a=ctx->state[0], b=ctx->state[1], c=ctx->state[2], d=ctx->state[3];
    uint32_t e=ctx->state[4], f=ctx->state[5], g=ctx->state[6], h=ctx->state[7];
    for (uint32_t i = 0; i < 64; ++i) {
        uint32_t s1 = rotate_right(e,6) ^ rotate_right(e,11) ^ rotate_right(e,25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + sha256_round_constants[i] + w[i];
        uint32_t s0 = rotate_right(a,2) ^ rotate_right(a,13) ^ rotate_right(a,22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    ctx->state[0]+=a; ctx->state[1]+=b; ctx->state[2]+=c; ctx->state[3]+=d;
    ctx->state[4]+=e; ctx->state[5]+=f; ctx->state[6]+=g; ctx->state[7]+=h;
}

static void sha256_init(struct sha256_context *ctx)
{
    static const uint32_t initial[8] = {
        0x6a09e667U,0xbb67ae85U,0x3c6ef372U,0xa54ff53aU,
        0x510e527fU,0x9b05688cU,0x1f83d9abU,0x5be0cd19U
    };
    for (uint32_t i = 0; i < 8; ++i) ctx->state[i] = initial[i];
    ctx->bit_count = 0;
    ctx->block_used = 0;
}

static void sha256_update(struct sha256_context *ctx, const uint8_t *data,
                          uint32_t length)
{
    for (uint32_t i = 0; i < length; ++i) {
        ctx->block[ctx->block_used++] = data[i];
        if (ctx->block_used == 64U) {
            sha256_transform(ctx, ctx->block);
            ctx->bit_count += 512U;
            ctx->block_used = 0;
        }
    }
}

static void sha256_final(struct sha256_context *ctx, uint8_t digest[32])
{
    uint64_t total_bits = ctx->bit_count + (uint64_t)ctx->block_used * 8U;
    ctx->block[ctx->block_used++] = 0x80U;
    if (ctx->block_used > 56U) {
        while (ctx->block_used < 64U) ctx->block[ctx->block_used++] = 0;
        sha256_transform(ctx, ctx->block);
        ctx->block_used = 0;
    }
    while (ctx->block_used < 56U) ctx->block[ctx->block_used++] = 0;
    for (uint32_t i = 0; i < 8; ++i)
        ctx->block[63U - i] = (uint8_t)(total_bits >> (i * 8U));
    sha256_transform(ctx, ctx->block);
    for (uint32_t i = 0; i < 8; ++i) put_be32(digest + i * 4U, ctx->state[i]);
}

static void sha256(const uint8_t *data, uint32_t length, uint8_t digest[32])
{
    struct sha256_context ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, length);
    sha256_final(&ctx, digest);
}

static void hmac_sha256(const uint8_t *key, uint32_t key_length,
                        const uint8_t *data, uint32_t data_length,
                        uint8_t digest[32])
{
    uint8_t key_block[64] = {0};
    uint8_t inner_digest[32];
    if (key_length > sizeof(key_block)) {
        sha256(key, key_length, key_block);
        key_length = 32U;
    } else {
        for (uint32_t i = 0; i < key_length; ++i) key_block[i] = key[i];
    }
    struct sha256_context ctx;
    sha256_init(&ctx);
    for (uint32_t i = 0; i < 64U; ++i) key_block[i] ^= 0x36U;
    sha256_update(&ctx, key_block, 64U);
    sha256_update(&ctx, data, data_length);
    sha256_final(&ctx, inner_digest);
    sha256_init(&ctx);
    for (uint32_t i = 0; i < 64U; ++i) key_block[i] ^= 0x36U ^ 0x5cU;
    sha256_update(&ctx, key_block, 64U);
    sha256_update(&ctx, inner_digest, sizeof(inner_digest));
    sha256_final(&ctx, digest);
}

static void derive_verifier(const char *password, uint32_t password_length,
                            const uint8_t salt[16], uint8_t verifier[32])
{
    uint8_t first[20];
    for (uint32_t i = 0; i < 16U; ++i) first[i] = salt[i];
    first[16] = first[17] = first[18] = 0;
    first[19] = 1U;
    hmac_sha256((const uint8_t *)password, password_length,
                first, sizeof(first), verifier);
    uint8_t current[32];
    uint8_t accumulated[32];
    for (uint32_t i = 0; i < 32U; ++i) current[i] = accumulated[i] = verifier[i];
    for (uint32_t round = 1; round < PROFILE_KDF_ROUNDS; ++round) {
        hmac_sha256((const uint8_t *)password, password_length,
                    current, 32U, verifier);
        for (uint32_t i = 0; i < 32U; ++i) {
            current[i] = verifier[i];
            accumulated[i] ^= verifier[i];
        }
    }
    for (uint32_t i = 0; i < 32U; ++i) verifier[i] = accumulated[i];
}

static uint32_t checksum(const uint8_t *bytes, uint32_t size)
{
    uint32_t hash = 2166136261U;
    for (uint32_t i = 0; i < size; ++i) { hash ^= bytes[i]; hash *= 16777619U; }
    return hash;
}

static void clear_profile(struct open400i_user_profile *profile)
{
    uint8_t *bytes = (uint8_t *)profile;
    for (uint32_t i = 0; i < sizeof(*profile); ++i) bytes[i] = 0;
}

/*
 * Struct assignment would make GCC emit memcpy, which this freestanding kernel
 * does not provide; the volatile byte copy cannot be turned back into a call.
 */
static void copy_profile(struct open400i_user_profile *target,
                         const struct open400i_user_profile *source)
{
    volatile uint8_t *out = (volatile uint8_t *)target;
    const volatile uint8_t *in = (const volatile uint8_t *)source;
    for (uint32_t i = 0; i < sizeof(*target); ++i) out[i] = in[i];
}

static void copy_name(struct open400i_user_profile *profile, const char *name)
{
    uint32_t i = 0;
    for (; i < 8U && name[i] != '\0'; ++i) profile->name[i] = name[i];
    for (; i < sizeof(profile->name); ++i) profile->name[i] = '\0';
}

static void snapshot(void)
{
    for (uint32_t i = 0; i < OPEN400I_MAX_USER_PROFILES; ++i)
        copy_profile(&saved_profiles[i], &profiles[i]);
    saved_count = profiles_count;
    saved_next_user_id = next_user_id;
}

static void restore(void)
{
    for (uint32_t i = 0; i < OPEN400I_MAX_USER_PROFILES; ++i)
        copy_profile(&profiles[i], &saved_profiles[i]);
    profiles_count = saved_count;
    next_user_id = saved_next_user_id;
}

static uint32_t record_length(void)
{
    return PROFILE_HEADER_BYTES + profiles_count * PROFILE_ENTRY_BYTES +
           PROFILE_CHECKSUM_BYTES;
}

static void serialize_profiles(void)
{
    for (uint32_t i = 0; i < sizeof(profile_record); ++i) profile_record[i] = 0;
    for (uint32_t i = 0; i < 8U; ++i) profile_record[i] = (uint8_t)PROFILE_MAGIC[i];
    put_be32(profile_record + 8, PROFILE_VERSION);
    put_be32(profile_record + 12, profiles_count);
    put_be32(profile_record + 16, next_user_id);
    for (uint32_t i = 0; i < profiles_count; ++i) {
        uint32_t offset = PROFILE_HEADER_BYTES + i * PROFILE_ENTRY_BYTES;
        put_be32(profile_record + offset, profiles[i].user_id);
        put_be32(profile_record + offset + 4U, profiles[i].group_id);
        for (uint32_t n = 0; n < 8U; ++n)
            profile_record[offset + 8U + n] = (uint8_t)profiles[i].name[n];
        for (uint32_t n = 0; n < 16U; ++n)
            profile_record[offset + 16U + n] = profiles[i].password_salt[n];
        for (uint32_t n = 0; n < 32U; ++n)
            profile_record[offset + 32U + n] = profiles[i].password_verifier[n];
        put_be32(profile_record + offset + 64U, profiles[i].flags);
        put_be32(profile_record + offset + 68U, profiles[i].failed_signons);
        put_be32(profile_record + offset + 72U, profiles[i].password_date);
        for (uint32_t h = 0; h < OPEN400I_PASSWORD_HISTORY; ++h) {
            uint32_t slot = offset + PROFILE_HISTORY_OFFSET + h * 48U;
            for (uint32_t n = 0; n < 16U; ++n)
                profile_record[slot + n] = profiles[i].history_salt[h][n];
            for (uint32_t n = 0; n < 32U; ++n)
                profile_record[slot + 16U + n] = profiles[i].history_verifier[h][n];
        }
    }
    uint32_t length = record_length() - PROFILE_CHECKSUM_BYTES;
    put_be32(profile_record + length, checksum(profile_record, length));
}

static int save_profiles(void)
{
    static const char name[] = "SYSTEM/PROFILES";
    serialize_profiles();
    return object_store_put(name, sizeof(name) - 1U, profile_record,
                            record_length());
}

/* Persists the current table, or rolls memory back to the last snapshot. */
static int commit(void)
{
    int result = save_profiles();
    if (result != 0) restore();
    return result;
}

static int magic_is(const char *magic)
{
    for (uint32_t i = 0; i < 8U; ++i)
        if (profile_record[i] != (uint8_t)magic[i]) return 0;
    return 1;
}

static int valid_name_byte(uint8_t c, int first)
{
    if (c >= 'A' && c <= 'Z') return 1;
    if (first) return 0;
    return (c >= '0' && c <= '9') || c == '_';
}

/* Decodes the common 64-byte identity/credential prefix of v2 and v3 entries. */
static int parse_entry(uint32_t offset, struct open400i_user_profile *profile)
{
    clear_profile(profile);
    profile->user_id = get_be32(profile_record + offset);
    profile->group_id = get_be32(profile_record + offset + 4U);
    uint32_t name_length = 0;
    while (name_length < 8U && profile_record[offset + 8U + name_length] != 0)
        ++name_length;
    if (profile->user_id == 0 || profile->user_id > UINT16_MAX ||
        profile->group_id == 0 || profile->group_id > UINT16_MAX ||
        name_length == 0) return 0;
    for (uint32_t n = 0; n < name_length; ++n) {
        uint8_t c = profile_record[offset + 8U + n];
        /* Older tables accepted a leading digit or underscore; keep loading them. */
        if (!valid_name_byte(c, 0)) return 0;
        profile->name[n] = (char)c;
    }
    for (uint32_t n = 0; n < 16U; ++n)
        profile->password_salt[n] = profile_record[offset + 16U + n];
    for (uint32_t n = 0; n < 32U; ++n)
        profile->password_verifier[n] = profile_record[offset + 32U + n];
    return 1;
}

static int names_equal(const char *left, const char *right)
{
    for (uint32_t i = 0; i < 9U; ++i) {
        char a = left[i], b = right[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return 0;
        if (a == '\0') return 1;
    }
    return 1;
}

static int table_is_consistent(void)
{
    for (uint32_t i = 0; i < profiles_count; ++i)
        for (uint32_t previous = 0; previous < i; ++previous)
            if (profiles[previous].user_id == profiles[i].user_id ||
                names_equal(profiles[previous].name, profiles[i].name)) return 0;
    return 1;
}

static uint32_t highest_user_id(void)
{
    uint32_t highest = 0;
    for (uint32_t i = 0; i < profiles_count; ++i)
        if (profiles[i].user_id > highest) highest = profiles[i].user_id;
    return highest;
}

/* Version 4, or version 3 when `version` is 3 (no history, 80-byte entries). */
static int parse_v3_profiles(uint32_t length, uint32_t version)
{
    const char *magic = version == 3U ? "O4PROF03" : PROFILE_MAGIC;
    uint32_t entry_bytes = version == 3U ? V3_ENTRY_BYTES : PROFILE_ENTRY_BYTES;
    if (length < PROFILE_HEADER_BYTES + PROFILE_CHECKSUM_BYTES ||
        !magic_is(magic) || get_be32(profile_record + 8) != version)
        return 0;
    uint32_t count = get_be32(profile_record + 12);
    if (count == 0 || count > OPEN400I_MAX_USER_PROFILES) return 0;
    uint32_t body = PROFILE_HEADER_BYTES + count * entry_bytes;
    if (length != body + 4U ||
        get_be32(profile_record + body) != checksum(profile_record, body)) return 0;
    profiles_count = count;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = PROFILE_HEADER_BYTES + i * entry_bytes;
        if (!parse_entry(offset, &profiles[i])) return 0;
        profiles[i].flags = get_be32(profile_record + offset + 64U);
        profiles[i].failed_signons = get_be32(profile_record + offset + 68U);
        if ((profiles[i].flags & ~OPEN400I_PROFILE_FLAG_MASK) != 0U) return 0;
        if (version == 3U) continue;
        profiles[i].password_date = get_be32(profile_record + offset + 72U);
        for (uint32_t h = 0; h < OPEN400I_PASSWORD_HISTORY; ++h) {
            uint32_t slot = offset + PROFILE_HISTORY_OFFSET + h * 48U;
            for (uint32_t n = 0; n < 16U; ++n)
                profiles[i].history_salt[h][n] = profile_record[slot + n];
            for (uint32_t n = 0; n < 32U; ++n)
                profiles[i].history_verifier[h][n] = profile_record[slot + 16U + n];
        }
    }
    next_user_id = get_be32(profile_record + 16);
    if (!table_is_consistent() || next_user_id <= highest_user_id() ||
        next_user_id > UINT16_MAX + 1U) return 0;
    return 1;
}

static int parse_v2_profiles(uint32_t length)
{
    if (length < V2_HEADER_BYTES + 4U || !magic_is("O4PROF02") ||
        get_be32(profile_record + 8) != 2U) return 0;
    uint32_t count = get_be32(profile_record + 12);
    uint32_t body = V2_HEADER_BYTES + count * V2_ENTRY_BYTES;
    if (count == 0 || count > V2_MAX_PROFILES || length != body + 4U ||
        get_be32(profile_record + body) != checksum(profile_record, body)) return 0;
    profiles_count = count;
    for (uint32_t i = 0; i < count; ++i)
        if (!parse_entry(V2_HEADER_BYTES + i * V2_ENTRY_BYTES, &profiles[i]))
            return 0;
    return table_is_consistent();
}

static int parse_legacy_profiles(uint32_t length)
{
    if (length != 52U || !magic_is("O4PROF01") ||
        get_be32(profile_record + 8) != 1U || get_be32(profile_record + 12) != 2U ||
        get_be32(profile_record + 48) != checksum(profile_record, 48U)) return 0;
    profiles_count = 2;
    for (uint32_t i = 0; i < 2; ++i) {
        uint32_t offset = 16U + i * 16U;
        clear_profile(&profiles[i]);
        profiles[i].user_id = get_be32(profile_record + offset);
        profiles[i].group_id = get_be32(profile_record + offset + 4U);
        for (uint32_t n = 0; n < 8U; ++n)
            profiles[i].name[n] = (char)profile_record[offset + 8U + n];
        profiles[i].name[8] = '\0';
    }
    return 1;
}

/*
 * Older tables have no administrator. Append the SECADM bootstrap profile with
 * no password; like the seeded training profiles, its password is chosen at
 * the first sign-on from the console. The ID counter starts above every
 * existing ID so new profiles never collide with migrated ones.
 */
static int add_bootstrap_admin(void)
{
    uint32_t next = highest_user_id() + 1U;
    if (next < OPEN400I_FIRST_CREATED_USER_ID) next = OPEN400I_FIRST_CREATED_USER_ID;
    next_user_id = next;
    if (profile_store_find("SECADM") >= 0) {
        profiles[profile_store_find("SECADM")].flags |= OPEN400I_PROFILE_SECADM;
        return 1;
    }
    if (profiles_count >= OPEN400I_MAX_USER_PROFILES ||
        profile_store_find_user(OPEN400I_SECADM_USER_ID) >= 0) return 0;
    struct open400i_user_profile *admin = &profiles[profiles_count++];
    clear_profile(admin);
    copy_name(admin, "SECADM");
    admin->user_id = OPEN400I_SECADM_USER_ID;
    admin->group_id = OPEN400I_SECADM_GROUP_ID;
    admin->flags = OPEN400I_PROFILE_SECADM;
    return 1;
}

/*
 * Returns 1 when created, 2 when migrated from version 1 or 2 (SECADM added),
 * 3 when upgraded from version 3, 0 when loaded, and -1 on failure.
 */
int profile_store_init(void)
{
    static const char name[] = "SYSTEM/PROFILES";
    int result = object_store_get(name, sizeof(name) - 1U,
                                  profile_record, sizeof(profile_record));
    for (uint32_t i = 0; i < OPEN400I_MAX_USER_PROFILES; ++i)
        clear_profile(&profiles[i]);
    profiles_count = 0;
    next_user_id = 0;
    if (result == -2) {
        profiles_count = 2;
        copy_name(&profiles[0], "STUDENT");
        profiles[0].user_id = OPEN400I_DEFAULT_USER_ID;
        profiles[0].group_id = OPEN400I_DEFAULT_GROUP_ID;
        copy_name(&profiles[1], "GUEST");
        profiles[1].user_id = OPEN400I_GUEST_USER_ID;
        profiles[1].group_id = OPEN400I_DEFAULT_GROUP_ID;
        if (!add_bootstrap_admin()) return -1;
        return save_profiles() == 0 ? 1 : -1;
    }
    if (result < 0) return -1;
    if (parse_v3_profiles((uint32_t)result, PROFILE_VERSION)) return 0;
    if (parse_v3_profiles((uint32_t)result, 3U))
        return save_profiles() == 0 ? 3 : -1;
    if (parse_v2_profiles((uint32_t)result) ||
        parse_legacy_profiles((uint32_t)result)) {
        if (!add_bootstrap_admin()) return -1;
        return save_profiles() == 0 ? 2 : -1;
    }
    return -1;
}

uint32_t profile_store_count(void) { return profiles_count; }

uint32_t profile_store_next_user_id(void) { return next_user_id; }

const struct open400i_user_profile *profile_store_get(uint32_t index)
{
    return index < profiles_count ? &profiles[index] : 0;
}

int profile_store_find(const char *name)
{
    if (name == 0) return -22;
    for (uint32_t i = 0; i < profiles_count; ++i)
        if (names_equal(profiles[i].name, name)) return (int)i;
    return -2;
}

int profile_store_find_user(uint32_t user_id)
{
    for (uint32_t i = 0; i < profiles_count; ++i)
        if (profiles[i].user_id == user_id) return (int)i;
    return -2;
}

static int is_enabled_admin(uint32_t index)
{
    return (profiles[index].flags & OPEN400I_PROFILE_SECADM) != 0U &&
           (profiles[index].flags & OPEN400I_PROFILE_DISABLED) == 0U;
}

int profile_store_is_admin(uint32_t user_id)
{
    int index = profile_store_find_user(user_id);
    return index >= 0 && is_enabled_admin((uint32_t)index);
}

/* True when removing or disabling this entry would leave no usable admin. */
static int is_last_enabled_admin(uint32_t index)
{
    if (!is_enabled_admin(index)) return 0;
    for (uint32_t i = 0; i < profiles_count; ++i)
        if (i != index && is_enabled_admin(i)) return 0;
    return 1;
}

/* Lets callers refuse before doing side work that a delete would then undo. */
int profile_store_is_last_admin(uint32_t index)
{
    return index < profiles_count && is_last_enabled_admin(index);
}

int profile_store_has_password(uint32_t index)
{
    if (index >= profiles_count) return -1;
    uint8_t present = 0;
    for (uint32_t i = 0; i < 16U; ++i) present |= profiles[index].password_salt[i];
    return present != 0;
}

/* Password rule: not the profile name, ignoring case (GUEST/guest). */
static int password_matches_name(uint32_t index, const char *password,
                                 uint32_t password_length)
{
    const char *name = profiles[index].name;
    uint32_t i = 0;
    for (; i < password_length; ++i) {
        char c = password[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (i >= 8U || name[i] == '\0' || name[i] != c) return 0;
    }
    return i == 8U || name[i] == '\0';
}

/*
 * Configurable rules for every new password (owner- or administrator-chosen).
 * The kernel keeps them in SYSTEM/SETTINGS and passes them in at boot and on
 * CHGPWDRULE; this module only enforces them.
 */
static uint32_t rule_min_length = OPEN400I_PASSWORD_MIN_LENGTH;
static int rule_need_digit;
/* Today's UTC date (YYYYMMDD) as the kernel last read it; 0 = no clock. */
static uint32_t rule_today;

void profile_store_set_today(uint32_t yyyymmdd)
{
    rule_today = yyyymmdd;
}

void profile_store_set_rules(uint32_t min_length, int need_digit)
{
    if (min_length < OPEN400I_PASSWORD_MIN_LENGTH) min_length = OPEN400I_PASSWORD_MIN_LENGTH;
    if (min_length > OPEN400I_PASSWORD_MAX_MINLEN) min_length = OPEN400I_PASSWORD_MAX_MINLEN;
    rule_min_length = min_length;
    rule_need_digit = need_digit != 0;
}

static int store_password(uint32_t index, const char *password,
                          uint32_t password_length, uint64_t salt_nonce)
{
    if (index >= profiles_count || password == 0 || password_length < 4U ||
        password_length > 64U) return -22;
    if (password_matches_name(index, password, password_length))
        return OPEN400I_PASSWORD_MATCHES_NAME;
    if (password_length < rule_min_length) return OPEN400I_PASSWORD_TOO_SHORT;
    if (rule_need_digit) {
        int digit = 0;
        for (uint32_t i = 0; i < password_length; ++i)
            if (password[i] >= '0' && password[i] <= '9') digit = 1;
        if (!digit) return OPEN400I_PASSWORD_NO_DIGIT;
    }
    uint8_t salt_input[32] = {0};
    put_be32(salt_input, profiles[index].user_id);
    put_be32(salt_input + 4U, profiles[index].group_id);
    for (uint32_t i = 0; i < 8U; ++i)
        salt_input[8U + i] = (uint8_t)(salt_nonce >> ((7U - i) * 8U));
    for (uint32_t i = 0; i < 8U; ++i) salt_input[16U + i] = (uint8_t)profiles[index].name[i];
    uint8_t salt_hash[32];
    sha256(salt_input, sizeof(salt_input), salt_hash);
    for (uint32_t i = 0; i < 16U; ++i) profiles[index].password_salt[i] = salt_hash[i];
    /* An all-zero salt means "no password"; make sure a real one never is. */
    profiles[index].password_salt[0] |= 1U;
    derive_verifier(password, password_length, profiles[index].password_salt,
                    profiles[index].password_verifier);
    profiles[index].password_date = rule_today;
    return 0;
}

/* True when the password matches one kept in the profile's history. */
static int password_in_history(uint32_t index, const char *password,
                               uint32_t password_length)
{
    if (password_length == 0 || password_length > 64U) return 0;
    for (uint32_t h = 0; h < OPEN400I_PASSWORD_HISTORY; ++h) {
        uint8_t present = 0;
        for (uint32_t n = 0; n < 16U; ++n) present |= profiles[index].history_salt[h][n];
        if (present == 0) continue;
        uint8_t candidate[32];
        derive_verifier(password, password_length, profiles[index].history_salt[h],
                        candidate);
        uint8_t different = 0;
        for (uint32_t n = 0; n < 32U; ++n)
            different |= candidate[n] ^ profiles[index].history_verifier[h][n];
        if (different == 0) return 1;
    }
    return 0;
}

/* Moves the current password, if any, to the front of the history. */
static void push_history(uint32_t index)
{
    if (profile_store_has_password(index) != 1) return;
    struct open400i_user_profile *profile = &profiles[index];
    for (uint32_t h = OPEN400I_PASSWORD_HISTORY - 1U; h > 0; --h) {
        for (uint32_t n = 0; n < 16U; ++n)
            profile->history_salt[h][n] = profile->history_salt[h - 1U][n];
        for (uint32_t n = 0; n < 32U; ++n)
            profile->history_verifier[h][n] = profile->history_verifier[h - 1U][n];
    }
    for (uint32_t n = 0; n < 16U; ++n) profile->history_salt[0][n] = profile->password_salt[n];
    for (uint32_t n = 0; n < 32U; ++n)
        profile->history_verifier[0][n] = profile->password_verifier[n];
}

/* The owner chose this password, so it is current and the failure count resets. */
int profile_store_set_password(uint32_t index, const char *password,
                               uint32_t password_length, uint64_t salt_nonce)
{
    /* Password rule: an owner's change must actually change the password. */
    if (index < profiles_count && profile_store_has_password(index) &&
        profile_store_authenticate(index, password, password_length))
        return OPEN400I_PASSWORD_UNCHANGED;
    /* ...and may not go back to one of the last few. */
    if (index < profiles_count && password_in_history(index, password, password_length))
        return OPEN400I_PASSWORD_REUSED;
    snapshot();
    push_history(index);
    int result = store_password(index, password, password_length, salt_nonce);
    if (result != 0) {
        restore();
        return result;
    }
    profiles[index].flags &= ~OPEN400I_PROFILE_PWDEXP;
    profiles[index].failed_signons = 0;
    return commit();
}

/* An administrator chose this password, so the owner must replace it. */
int profile_store_reset_password(uint32_t index, const char *password,
                                 uint32_t password_length, uint64_t salt_nonce)
{
    if (index >= profiles_count) return -22;
    snapshot();
    /* The replaced password joins the history, so the owner cannot go back to it. */
    push_history(index);
    int result = store_password(index, password, password_length, salt_nonce);
    if (result != 0) {
        restore();
        return result;
    }
    profiles[index].flags |= OPEN400I_PROFILE_PWDEXP;
    profiles[index].failed_signons = 0;
    return commit();
}

/*
 * Creates a profile with an administrator-chosen, already-expired password.
 * Returns the new index, -22 for bad input, -17 for a duplicate name, -28 when
 * the table is full, -75 when user IDs are exhausted, or an object-store error.
 */
int profile_store_create(const char *name, uint32_t group_id, uint32_t flags,
                         const char *password, uint32_t password_length,
                         uint64_t salt_nonce)
{
    if (name == 0 || group_id == 0 || group_id > UINT16_MAX ||
        (flags & ~OPEN400I_PROFILE_SECADM) != 0U || password_length < 4U ||
        password_length > 64U) return -22;
    char upper[9] = {0};
    uint32_t length = 0;
    for (; name[length] != '\0'; ++length) {
        if (length >= 8U) return -22;
        char c = name[length];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (!valid_name_byte((uint8_t)c, length == 0)) return -22;
        upper[length] = c;
    }
    if (length == 0) return -22;
    /* RVKOBJAUT obj AUTL means the object's authorization list (2026-12-06). */
    if (names_equal(upper, "AUTL")) return -22;
    if (profile_store_find(upper) >= 0) return -17;
    if (profiles_count >= OPEN400I_MAX_USER_PROFILES) return -28;
    if (next_user_id == 0 || next_user_id > UINT16_MAX) return -75;
    snapshot();
    uint32_t index = profiles_count++;
    clear_profile(&profiles[index]);
    copy_name(&profiles[index], upper);
    profiles[index].user_id = next_user_id++;
    profiles[index].group_id = group_id;
    profiles[index].flags = flags | OPEN400I_PROFILE_PWDEXP;
    int stored = store_password(index, password, password_length, salt_nonce);
    if (stored != 0) {
        restore();
        return stored;
    }
    int result = commit();
    return result == 0 ? (int)index : result;
}

/* Removes the entry; the ID stays retired because next_user_id never decreases. */
int profile_store_delete(uint32_t index)
{
    if (index >= profiles_count) return -22;
    if (is_last_enabled_admin(index)) return -16;
    snapshot();
    for (uint32_t i = index; i + 1U < profiles_count; ++i)
        copy_profile(&profiles[i], &profiles[i + 1U]);
    clear_profile(&profiles[--profiles_count]);
    return commit();
}

int profile_store_set_enabled(uint32_t index, int enabled)
{
    if (index >= profiles_count) return -22;
    if (!enabled && is_last_enabled_admin(index)) return -16;
    snapshot();
    if (enabled) {
        profiles[index].flags &= ~OPEN400I_PROFILE_DISABLED;
        profiles[index].failed_signons = 0;
    } else {
        profiles[index].flags |= OPEN400I_PROFILE_DISABLED;
    }
    return commit();
}

/*
 * Tracks consecutive bad passwords. Returns 1 if this failure disabled the
 * profile, 0 otherwise, or a negative object-store error. Security
 * administrators are counted but never auto-disabled, because they are the
 * only recovery path for everyone else.
 */
int profile_store_record_signon(uint32_t index, int succeeded)
{
    if (index >= profiles_count) return -22;
    if (succeeded) {
        /* A password with no known date starts ageing at this sign-on. */
        int stamp = profiles[index].password_date == 0 && rule_today != 0 &&
                    profile_store_has_password(index) == 1;
        if (profiles[index].failed_signons == 0 && !stamp) return 0; /* no write */
        snapshot();
        profiles[index].failed_signons = 0;
        if (stamp) profiles[index].password_date = rule_today;
        return commit();
    }
    snapshot();
    if (profiles[index].failed_signons < UINT16_MAX)
        ++profiles[index].failed_signons;
    int disabled = 0;
    if ((profiles[index].flags & OPEN400I_PROFILE_SECADM) == 0U &&
        profiles[index].failed_signons >= OPEN400I_PROFILE_MAX_FAILED_SIGNONS) {
        profiles[index].flags |= OPEN400I_PROFILE_DISABLED;
        disabled = 1;
    }
    int result = commit();
    return result == 0 ? disabled : result;
}

/*
 * Boot-time recovery (open400.recover=secadm): the SECADM profile becomes an
 * enabled security administrator with no password, so whoever is at the
 * console sets one at sign-on, as on a fresh disk. If SECADM was deleted it
 * is re-created under a new user ID, because IDs are never reused. Returns 0
 * when SECADM existed, 1 when it was re-created, or a negative error.
 */
int profile_store_recover_admin(void)
{
    snapshot();
    int found = profile_store_find("SECADM");
    uint32_t index;
    int created = 0;
    if (found >= 0) {
        index = (uint32_t)found;
    } else {
        if (profiles_count >= OPEN400I_MAX_USER_PROFILES) return -28;
        if (next_user_id == 0 || next_user_id > UINT16_MAX) return -75;
        index = profiles_count++;
        clear_profile(&profiles[index]);
        copy_name(&profiles[index], "SECADM");
        profiles[index].user_id = next_user_id++;
        profiles[index].group_id = OPEN400I_SECADM_GROUP_ID;
        created = 1;
    }
    struct open400i_user_profile *admin = &profiles[index];
    admin->flags = OPEN400I_PROFILE_SECADM;
    admin->failed_signons = 0;
    /* The history stays, so the old password cannot simply be set again. */
    push_history(index);
    for (uint32_t n = 0; n < 16U; ++n) admin->password_salt[n] = 0;
    for (uint32_t n = 0; n < 32U; ++n) admin->password_verifier[n] = 0;
    int result = commit();
    return result == 0 ? created : result;
}

int profile_store_authenticate(uint32_t index, const char *password,
                               uint32_t password_length)
{
    if (index >= profiles_count || password == 0 || password_length == 0 ||
        password_length > 64U || !profile_store_has_password(index)) return 0;
    uint8_t candidate[32];
    derive_verifier(password, password_length, profiles[index].password_salt,
                    candidate);
    uint8_t different = 0;
    for (uint32_t i = 0; i < 32U; ++i)
        different |= candidate[i] ^ profiles[index].password_verifier[i];
    return different == 0;
}
