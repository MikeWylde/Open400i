/* Persistent local-training profiles and salted password verifiers. */
#include "open400i.h"
#include "open400i_abi.h"

#define PROFILE_MAGIC "O4PROF02"
#define LEGACY_PROFILE_MAGIC "O4PROF01"
#define PROFILE_VERSION 2U
#define PROFILE_HEADER_BYTES 16U
#define PROFILE_ENTRY_BYTES 64U
#define PROFILE_CHECKSUM_BYTES 4U
#define PROFILE_RECORD_BYTES \
    (PROFILE_HEADER_BYTES + OPEN400I_MAX_USER_PROFILES * PROFILE_ENTRY_BYTES + \
     PROFILE_CHECKSUM_BYTES)
#define PROFILE_KDF_ROUNDS 10000U

static struct open400i_user_profile profiles[OPEN400I_MAX_USER_PROFILES];
static uint32_t profiles_count;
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

static void serialize_profiles(void)
{
    for (uint32_t i = 0; i < sizeof(profile_record); ++i) profile_record[i] = 0;
    for (uint32_t i = 0; i < 8U; ++i) profile_record[i] = PROFILE_MAGIC[i];
    put_be32(profile_record + 8, PROFILE_VERSION);
    put_be32(profile_record + 12, profiles_count);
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
    }
    uint32_t length = PROFILE_HEADER_BYTES + profiles_count * PROFILE_ENTRY_BYTES;
    put_be32(profile_record + length, checksum(profile_record, length));
}

static int save_profiles(void)
{
    static const char name[] = "SYSTEM/PROFILES";
    serialize_profiles();
    uint32_t length = PROFILE_HEADER_BYTES + profiles_count * PROFILE_ENTRY_BYTES + 4U;
    return object_store_put(name, sizeof(name) - 1U, profile_record, length);
}

static int parse_v2_profiles(uint32_t length)
{
    if (profile_record[0] != 'O' || profile_record[1] != '4' ||
        profile_record[2] != 'P' || profile_record[3] != 'R' ||
        profile_record[4] != 'O' || profile_record[5] != 'F' ||
        profile_record[6] != '0' || profile_record[7] != '2' ||
        get_be32(profile_record + 8) != PROFILE_VERSION) return 0;
    uint32_t count = get_be32(profile_record + 12);
    uint32_t body = PROFILE_HEADER_BYTES + count * PROFILE_ENTRY_BYTES;
    if (count == 0 || count > OPEN400I_MAX_USER_PROFILES || length != body + 4U ||
        get_be32(profile_record + body) != checksum(profile_record, body)) return 0;
    profiles_count = count;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = PROFILE_HEADER_BYTES + i * PROFILE_ENTRY_BYTES;
        profiles[i].user_id = get_be32(profile_record + offset);
        profiles[i].group_id = get_be32(profile_record + offset + 4U);
        uint32_t name_length = 0;
        while (name_length < 8U && profile_record[offset + 8U + name_length] != 0)
            ++name_length;
        if (profiles[i].user_id == 0 || profiles[i].user_id > UINT16_MAX ||
            profiles[i].group_id == 0 || profiles[i].group_id > UINT16_MAX ||
            name_length == 0 || name_length >= sizeof(profiles[i].name)) return 0;
        for (uint32_t n = 0; n < name_length; ++n) {
            uint8_t c = profile_record[offset + 8U + n];
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
                return 0;
            profiles[i].name[n] = (char)c;
        }
        profiles[i].name[name_length] = '\0';
        for (uint32_t n = 0; n < 16U; ++n)
            profiles[i].password_salt[n] = profile_record[offset + 16U + n];
        for (uint32_t n = 0; n < 32U; ++n)
            profiles[i].password_verifier[n] = profile_record[offset + 32U + n];
        for (uint32_t previous = 0; previous < i; ++previous)
            if (profiles[previous].user_id == profiles[i].user_id) return 0;
    }
    return 1;
}

static int parse_legacy_profiles(uint32_t length)
{
    if (length != 52U || profile_record[0] != 'O' || profile_record[1] != '4' ||
        profile_record[2] != 'P' || profile_record[3] != 'R' ||
        profile_record[4] != 'O' || profile_record[5] != 'F' ||
        profile_record[6] != '0' || profile_record[7] != '1' ||
        get_be32(profile_record + 8) != 1U || get_be32(profile_record + 12) != 2U ||
        get_be32(profile_record + 48) != checksum(profile_record, 48U)) return 0;
    profiles_count = 2;
    for (uint32_t i = 0; i < 2; ++i) {
        uint32_t offset = 16U + i * 16U;
        profiles[i].user_id = get_be32(profile_record + offset);
        profiles[i].group_id = get_be32(profile_record + offset + 4U);
        for (uint32_t n = 0; n < 8U; ++n)
            profiles[i].name[n] = (char)profile_record[offset + 8U + n];
        profiles[i].name[8] = '\0';
        for (uint32_t n = 0; n < 16U; ++n) profiles[i].password_salt[n] = 0;
        for (uint32_t n = 0; n < 32U; ++n) profiles[i].password_verifier[n] = 0;
    }
    return 1;
}

int profile_store_init(void)
{
    static const char name[] = "SYSTEM/PROFILES";
    int result = object_store_get(name, sizeof(name) - 1U,
                                  profile_record, sizeof(profile_record));
    if (result == -2) {
        profiles_count = 2;
        for (uint32_t i = 0; i < OPEN400I_MAX_USER_PROFILES; ++i) {
            for (uint32_t n = 0; n < sizeof(profiles[i].name); ++n)
                profiles[i].name[n] = 0;
            for (uint32_t n = 0; n < sizeof(profiles[i].password_salt); ++n)
                profiles[i].password_salt[n] = 0;
            for (uint32_t n = 0; n < sizeof(profiles[i].password_verifier); ++n)
                profiles[i].password_verifier[n] = 0;
            profiles[i].user_id = 0;
            profiles[i].group_id = 0;
        }
        profiles[0].user_id = OPEN400I_DEFAULT_USER_ID;
        profiles[0].group_id = 10U;
        profiles[0].name[0]='S'; profiles[0].name[1]='T'; profiles[0].name[2]='U';
        profiles[0].name[3]='D'; profiles[0].name[4]='E'; profiles[0].name[5]='N';
        profiles[0].name[6]='T'; profiles[0].name[7]='\0';
        profiles[1].user_id = OPEN400I_GUEST_USER_ID;
        profiles[1].group_id = 10U;
        profiles[1].name[0]='G'; profiles[1].name[1]='U'; profiles[1].name[2]='E';
        profiles[1].name[3]='S'; profiles[1].name[4]='T'; profiles[1].name[5]='\0';
        return save_profiles() == 0 ? 1 : -1;
    }
    if (result < 0) return -1;
    if (parse_v2_profiles((uint32_t)result)) return 0;
    if (parse_legacy_profiles((uint32_t)result)) {
        return save_profiles() == 0 ? 1 : -1;
    }
    return -1;
}

uint32_t profile_store_count(void) { return profiles_count; }

const struct open400i_user_profile *profile_store_get(uint32_t index)
{
    return index < profiles_count ? &profiles[index] : 0;
}

int profile_store_has_password(uint32_t index)
{
    if (index >= profiles_count) return -1;
    uint8_t present = 0;
    for (uint32_t i = 0; i < 16U; ++i) present |= profiles[index].password_salt[i];
    return present != 0;
}

int profile_store_set_password(uint32_t index, const char *password,
                               uint32_t password_length, uint64_t salt_nonce)
{
    if (index >= profiles_count || password == 0 || password_length < 4U ||
        password_length > 64U) return -22;
    uint8_t salt_input[32] = {0};
    put_be32(salt_input, profiles[index].user_id);
    put_be32(salt_input + 4U, profiles[index].group_id);
    for (uint32_t i = 0; i < 8U; ++i)
        salt_input[8U + i] = (uint8_t)(salt_nonce >> ((7U - i) * 8U));
    for (uint32_t i = 0; i < 8U; ++i) salt_input[16U + i] = (uint8_t)profiles[index].name[i];
    uint8_t salt_hash[32];
    sha256(salt_input, sizeof(salt_input), salt_hash);
    for (uint32_t i = 0; i < 16U; ++i) profiles[index].password_salt[i] = salt_hash[i];
    derive_verifier(password, password_length, profiles[index].password_salt,
                    profiles[index].password_verifier);
    return save_profiles();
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
