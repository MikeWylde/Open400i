/* Host model for persistent profile creation, loading, and corruption checks. */
#include "open400i.h"
#include "open400i_abi.h"
#include <stdio.h>
#include <string.h>

#define TEST_PROFILE_BYTES 512U

static uint8_t persistent_profile[TEST_PROFILE_BYTES];
static uint32_t persistent_length;

int object_store_get(const char *name, uint32_t name_length,
                     void *data, uint32_t capacity)
{
    static const char expected_name[] = "SYSTEM/PROFILES";
    if (name_length != sizeof(expected_name) - 1U ||
        memcmp(name, expected_name, name_length) != 0) return -22;
    if (persistent_length == 0) return -2;
    if (persistent_length > capacity) return -28;
    memcpy(data, persistent_profile, persistent_length);
    return (int)persistent_length;
}

int object_store_put(const char *name, uint32_t name_length,
                     const void *data, uint32_t data_length)
{
    static const char expected_name[] = "SYSTEM/PROFILES";
    if (name_length != sizeof(expected_name) - 1U ||
        memcmp(name, expected_name, name_length) != 0 ||
        data_length > sizeof(persistent_profile)) return -22;
    memcpy(persistent_profile, data, data_length);
    persistent_length = data_length;
    return 0;
}

int main(void)
{
    if (profile_store_init() != 1 || profile_store_count() != 2) {
        fputs("default profiles were not seeded\n", stderr);
        return 1;
    }
    const struct open400i_user_profile *student = profile_store_get(0);
    const struct open400i_user_profile *guest = profile_store_get(1);
    if (student == NULL || guest == NULL ||
        strcmp(student->name, "STUDENT") != 0 || student->user_id != 1000U ||
        student->group_id != 10U || strcmp(guest->name, "GUEST") != 0 ||
        guest->user_id != 2000U || guest->group_id != 10U) {
        fputs("default profile identities or groups are incorrect\n", stderr);
        return 2;
    }
    if (profile_store_init() != 0 || profile_store_count() != 2) {
        fputs("profiles did not reload from persistent data\n", stderr);
        return 3;
    }
    if (profile_store_set_password(0, "alpha-password", 14U, 0x123456789abcdef0ULL) != 0 ||
        !profile_store_has_password(0) ||
        !profile_store_authenticate(0, "alpha-password", 14U) ||
        profile_store_authenticate(0, "wrong-password", 14U) ||
        profile_store_init() != 0 ||
        !profile_store_authenticate(0, "alpha-password", 14U)) {
        fputs("password enrollment or authentication failed\n", stderr);
        return 4;
    }
    persistent_profile[persistent_length - 1U] ^= 0x01U;
    if (profile_store_init() >= 0) {
        fputs("corrupt profile checksum was accepted\n", stderr);
        return 5;
    }
    puts("Profile seed, reload, password, group, and checksum checks OK");
    return 0;
}
