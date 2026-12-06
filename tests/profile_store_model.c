/*
 * Host model for the persistent profile table: seeding, reload, passwords,
 * v2 and v3 migration, password history, administration, sign-on lockout, write-failure rollback, and
 * checksum rejection. The object store is replaced by one in-memory value.
 */
#include "open400i.h"
#include "open400i_abi.h"
#include <stdio.h>
#include <string.h>

#define TEST_PROFILE_BYTES 2048U

static uint8_t persistent_profile[TEST_PROFILE_BYTES];
static uint32_t persistent_length;
static int fail_next_put;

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
    if (fail_next_put) {
        fail_next_put = 0;
        return -5;
    }
    memcpy(persistent_profile, data, data_length);
    persistent_length = data_length;
    return 0;
}

#define CHECK(condition, code, message) \
    do { if (!(condition)) { fputs(message "\n", stderr); return code; } } while (0)

static void put_be32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24); p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);  p[3] = (uint8_t)value;
}

static uint32_t fnv(const uint8_t *bytes, uint32_t size)
{
    uint32_t hash = 2166136261U;
    for (uint32_t i = 0; i < size; ++i) { hash ^= bytes[i]; hash *= 16777619U; }
    return hash;
}

/* Builds an O4PROF02 table, the format written before profile administration. */
static void write_v2_table(void)
{
    static const char *names[2] = {"STUDENT", "GUEST"};
    static const uint32_t ids[2] = {1000U, 2000U};
    memset(persistent_profile, 0, sizeof(persistent_profile));
    memcpy(persistent_profile, "O4PROF02", 8);
    put_be32(persistent_profile + 8, 2U);
    put_be32(persistent_profile + 12, 2U);
    for (uint32_t i = 0; i < 2; ++i) {
        uint8_t *entry = persistent_profile + 16U + i * 64U;
        put_be32(entry, ids[i]);
        put_be32(entry + 4, 10U);
        memcpy(entry + 8, names[i], strlen(names[i]));
        memset(entry + 16, 0xA5, 16);   /* recognisable salt */
        memset(entry + 32, 0x5A, 32);   /* recognisable verifier */
    }
    put_be32(persistent_profile + 16U + 128U, fnv(persistent_profile, 144U));
    persistent_length = 148U;
}

/* Builds an O4PROF03 table with one administrator, as written before history. */
static void write_v3_table(void)
{
    memset(persistent_profile, 0, sizeof(persistent_profile));
    memcpy(persistent_profile, "O4PROF03", 8);
    put_be32(persistent_profile + 8, 3U);
    put_be32(persistent_profile + 12, 1U);
    put_be32(persistent_profile + 16, 3005U);
    uint8_t *entry = persistent_profile + 24U;
    put_be32(entry, 100U);
    put_be32(entry + 4, 1U);
    memcpy(entry + 8, "SECADM", 6);
    memset(entry + 16, 0xA5, 16);
    memset(entry + 32, 0x5A, 32);
    put_be32(entry + 64, OPEN400I_PROFILE_SECADM);
    put_be32(persistent_profile + 24U + 80U, fnv(persistent_profile, 104U));
    persistent_length = 108U;
}

int main(void)
{
    /* Fresh install: two training profiles plus the SECADM bootstrap admin. */
    CHECK(profile_store_init() == 1 && profile_store_count() == 3, 1,
          "default profiles were not seeded");
    const struct open400i_user_profile *student = profile_store_get(0);
    const struct open400i_user_profile *guest = profile_store_get(1);
    const struct open400i_user_profile *admin = profile_store_get(2);
    CHECK(student && guest && admin &&
          strcmp(student->name, "STUDENT") == 0 && student->user_id == 1000U &&
          student->group_id == 10U && strcmp(guest->name, "GUEST") == 0 &&
          guest->user_id == 2000U && guest->group_id == 10U &&
          strcmp(admin->name, "SECADM") == 0 &&
          admin->user_id == OPEN400I_SECADM_USER_ID &&
          admin->flags == OPEN400I_PROFILE_SECADM &&
          profile_store_is_admin(OPEN400I_SECADM_USER_ID) &&
          !profile_store_is_admin(1000U) &&
          profile_store_next_user_id() == OPEN400I_FIRST_CREATED_USER_ID, 2,
          "default profile identities, groups, or classes are incorrect");
    CHECK(profile_store_init() == 0 && profile_store_count() == 3, 3,
          "profiles did not reload from persistent data");

    CHECK(profile_store_set_password(0, "alpha-password", 14U, 0x123456789abcdef0ULL) == 0 &&
          profile_store_has_password(0) &&
          profile_store_authenticate(0, "alpha-password", 14U) &&
          !profile_store_authenticate(0, "wrong-password", 14U) &&
          profile_store_init() == 0 &&
          profile_store_authenticate(0, "alpha-password", 14U), 4,
          "password enrollment or authentication failed");

    /* Creation: unique names, upper-casing, expired initial password, fresh IDs. */
    int clerk = profile_store_create("clerk", 20U, 0, "temp-pass", 9U, 1U);
    CHECK(clerk == 3 && strcmp(profile_store_get(3)->name, "CLERK") == 0 &&
          profile_store_get(3)->user_id == 3000U &&
          profile_store_get(3)->group_id == 20U &&
          (profile_store_get(3)->flags & OPEN400I_PROFILE_PWDEXP) != 0U &&
          profile_store_authenticate(3, "temp-pass", 9U), 5,
          "profile creation failed");
    CHECK(profile_store_create("CLERK", 10U, 0, "abcd", 4U, 2U) == -17 &&
          profile_store_create("9LIVES", 10U, 0, "abcd", 4U, 2U) == -22 &&
          profile_store_create("autl", 10U, 0, "abcd", 4U, 2U) == -22 &&
          profile_store_create("TOOLONGNAME", 10U, 0, "abcd", 4U, 2U) == -22 &&
          profile_store_create("SHORT", 10U, 0, "abc", 3U, 2U) == -22 &&
          profile_store_create("BADFLAG", 10U, OPEN400I_PROFILE_DISABLED,
                               "abcd", 4U, 2U) == -22, 6,
          "invalid profile creation was accepted");

    /* Owner replaces the expired password; that clears the expired flag. */
    CHECK(profile_store_set_password(3, "clerk-own", 9U, 3U) == 0 &&
          (profile_store_get(3)->flags & OPEN400I_PROFILE_PWDEXP) == 0U, 7,
          "owner password change did not clear expiry");

    /* Password rules: not the profile name (any case), and a change must change it. */
    uint32_t count_before_rules = profile_store_count();
    uint32_t next_id_before_rules = profile_store_next_user_id();
    CHECK(profile_store_set_password(3, "clerk-own", 9U, 12U) ==
              OPEN400I_PASSWORD_UNCHANGED &&
          profile_store_set_password(3, "clerk", 5U, 12U) ==
              OPEN400I_PASSWORD_MATCHES_NAME &&
          profile_store_set_password(3, "CLERK", 5U, 12U) ==
              OPEN400I_PASSWORD_MATCHES_NAME &&
          profile_store_reset_password(3, "Clerk", 5U, 12U) ==
              OPEN400I_PASSWORD_MATCHES_NAME &&
          profile_store_set_password(3, "clerk1", 6U, 12U) == 0 &&
          profile_store_set_password(3, "clerk-own", 9U, 13U) ==
              OPEN400I_PASSWORD_REUSED &&
          profile_store_create("NAMEPW", 10U, 0, "namepw", 6U, 12U) ==
              OPEN400I_PASSWORD_MATCHES_NAME &&
          profile_store_count() == count_before_rules &&
          profile_store_next_user_id() == next_id_before_rules &&
          profile_store_init() == 0 &&
          profile_store_authenticate(3, "clerk1", 6U), 22,
          "password rules were not enforced or left a partial change");

    /* Lockout after three consecutive failures; success resets the count. */
    CHECK(profile_store_record_signon(3, 0) == 0 &&
          profile_store_record_signon(3, 1) == 0 &&
          profile_store_get(3)->failed_signons == 0 &&
          profile_store_record_signon(3, 0) == 0 &&
          profile_store_record_signon(3, 0) == 0 &&
          profile_store_record_signon(3, 0) == 1 &&
          (profile_store_get(3)->flags & OPEN400I_PROFILE_DISABLED) != 0U, 8,
          "failed sign-on lockout did not disable the profile");
    CHECK(profile_store_init() == 0 &&
          (profile_store_get(3)->flags & OPEN400I_PROFILE_DISABLED) != 0U, 9,
          "disabled state did not persist");
    /* Administrators are counted but never locked out. */
    for (int i = 0; i < 5; ++i) (void)profile_store_record_signon(2, 0);
    CHECK((profile_store_get(2)->flags & OPEN400I_PROFILE_DISABLED) == 0U &&
          profile_store_get(2)->failed_signons == 5U, 10,
          "security administrator was locked out");

    /* Administrator recovery: reset expires the password, enable clears lockout. */
    CHECK(profile_store_reset_password(3, "reset-pass", 10U, 4U) == 0 &&
          (profile_store_get(3)->flags & OPEN400I_PROFILE_PWDEXP) != 0U &&
          profile_store_get(3)->failed_signons == 0 &&
          profile_store_set_enabled(3, 1) == 0 &&
          (profile_store_get(3)->flags & OPEN400I_PROFILE_DISABLED) == 0U &&
          profile_store_authenticate(3, "reset-pass", 10U) &&
          !profile_store_authenticate(3, "clerk-own", 9U), 11,
          "administrator reset or enable failed");

    /*
     * History: the last 3 replaced passwords (clerk1, clerk-own, temp-pass;
     * the reset pushed clerk1) are refused, survive a reload, and the oldest
     * becomes usable again once pushed out.
     */
    CHECK(profile_store_set_password(3, "clerk1", 6U, 20U) == OPEN400I_PASSWORD_REUSED &&
          profile_store_set_password(3, "clerk-own", 9U, 20U) == OPEN400I_PASSWORD_REUSED &&
          profile_store_set_password(3, "temp-pass", 9U, 20U) == OPEN400I_PASSWORD_REUSED &&
          profile_store_authenticate(3, "reset-pass", 10U) &&
          profile_store_set_password(3, "fresh-1", 7U, 21U) == 0 &&
          profile_store_set_password(3, "temp-pass", 9U, 22U) == 0 &&
          profile_store_init() == 0 &&
          profile_store_set_password(3, "fresh-1", 7U, 23U) == OPEN400I_PASSWORD_REUSED &&
          profile_store_set_password(3, "reset-pass", 10U, 23U) == OPEN400I_PASSWORD_REUSED &&
          profile_store_authenticate(3, "temp-pass", 9U), 23,
          "password history was not enforced or not persisted");

    /* The last enabled administrator can be neither disabled nor deleted. */
    CHECK(profile_store_set_enabled(2, 0) == -16 && profile_store_delete(2) == -16, 12,
          "last security administrator was removable");
    int second_admin = profile_store_create("OPS", 1U, OPEN400I_PROFILE_SECADM,
                                            "ops-pass", 8U, 5U);
    CHECK(second_admin == 4 && profile_store_is_admin(3001U) &&
          profile_store_set_enabled(2, 0) == 0 && !profile_store_is_admin(100U) &&
          profile_store_set_enabled(4, 0) == -16 &&
          profile_store_set_enabled(2, 1) == 0, 13,
          "second administrator handling failed");

    /* Deletion retires the ID: a later profile gets a new one. */
    CHECK(profile_store_delete(1) == 0 && profile_store_find("GUEST") == -2 &&
          profile_store_count() == 4 && profile_store_find("CLERK") == 2, 14,
          "profile deletion failed");
    int trainee = profile_store_create("TRAINEE", 10U, 0, "train-me", 8U, 6U);
    CHECK(trainee >= 0 && profile_store_get((uint32_t)trainee)->user_id == 3002U &&
          profile_store_find_user(2000U) == -2, 15,
          "deleted user ID was reused");
    CHECK(profile_store_init() == 0 && profile_store_count() == 5 &&
          profile_store_next_user_id() == 3003U, 16,
          "administration changes did not persist");

    /* A failed write leaves memory matching disk. */
    fail_next_put = 1;
    CHECK(profile_store_create("LOST", 10U, 0, "lost-pass", 9U, 7U) == -5 &&
          profile_store_find("LOST") == -2 && profile_store_count() == 5 &&
          profile_store_next_user_id() == 3003U, 17,
          "failed create was not rolled back");
    fail_next_put = 1;
    CHECK(profile_store_delete(0) == -5 && profile_store_find("STUDENT") == 0, 18,
          "failed delete was not rolled back");

    /* Fill the table, then confirm the limit. */
    CHECK(profile_store_create("P6", 10U, 0, "pass", 4U, 8U) >= 0 &&
          profile_store_create("P7", 10U, 0, "pass", 4U, 9U) >= 0 &&
          profile_store_create("P8", 10U, 0, "pass", 4U, 10U) >= 0 &&
          profile_store_count() == OPEN400I_MAX_USER_PROFILES &&
          profile_store_create("P9", 10U, 0, "pass", 4U, 11U) == -28, 19,
          "profile table limit was not enforced");

    /* Boot recovery: SECADM re-enabled with no password; a failed write rolls back. */
    uint32_t sa = (uint32_t)profile_store_find("SECADM");
    CHECK(profile_store_set_password(sa, "admin-one", 9U, 30U) == 0 &&
          profile_store_set_enabled(sa, 0) == 0 &&
          profile_store_recover_admin() == 0 &&
          profile_store_has_password(sa) == 0 &&
          profile_store_get(sa)->flags == OPEN400I_PROFILE_SECADM &&
          profile_store_init() == 0 && profile_store_has_password(sa) == 0 &&
          profile_store_set_password(sa, "admin-one", 9U, 31U) == OPEN400I_PASSWORD_REUSED &&
          profile_store_set_password(sa, "admin-two", 9U, 31U) == 0, 25,
          "SECADM recovery did not clear the password or keep the history");
    fail_next_put = 1;
    CHECK(profile_store_recover_admin() == -5 && profile_store_has_password(sa) == 1, 26,
          "failed SECADM recovery was not rolled back");

    /* Configurable rules: minimum length and a required digit, for every path. */
    profile_store_set_rules(8U, 1);
    CHECK(profile_store_set_password(sa, "ab12", 4U, 33U) == OPEN400I_PASSWORD_TOO_SHORT &&
          profile_store_set_password(sa, "adminpass", 9U, 33U) == OPEN400I_PASSWORD_NO_DIGIT &&
          profile_store_authenticate(sa, "admin-two", 9U) &&
          profile_store_reset_password(sa, "x1y2", 4U, 33U) == OPEN400I_PASSWORD_TOO_SHORT &&
          profile_store_delete((uint32_t)profile_store_find("P8")) == 0 &&
          profile_store_create("SHORTY", 10U, 0U, "abcdefgh", 8U, 33U) ==
              OPEN400I_PASSWORD_NO_DIGIT &&
          profile_store_find("SHORTY") < 0 &&
          profile_store_create("SHORTY", 10U, 0U, "abcdefg1", 8U, 33U) >= 0 &&
          profile_store_set_password(sa, "adminpw9", 8U, 33U) == 0, 27,
          "password length/digit rules were not enforced");
    profile_store_set_rules(0U, 0);
    CHECK(profile_store_set_password(sa, "abcd", 4U, 34U) == 0, 28,
          "default password rules were not restored");

    /* Password dates: stamped when set, kept on reload, started at sign-on. */
    profile_store_set_today(20260115U);
    CHECK(profile_store_get(sa)->password_date == 0 &&
          profile_store_record_signon(sa, 1) == 0 &&
          profile_store_get(sa)->password_date == 20260115U &&
          profile_store_init() == 0 && profile_store_get(sa)->password_date == 20260115U &&
          profile_store_set_password(sa, "efgh", 4U, 35U) == 0 &&
          profile_store_get(sa)->password_date == 20260115U, 29,
          "password date was not stamped or kept");
    profile_store_set_today(20260301U);
    CHECK(profile_store_reset_password(sa, "ijkl", 4U, 36U) == 0 &&
          profile_store_get(sa)->password_date == 20260301U, 30,
          "reset did not stamp the password date");
    profile_store_set_today(0U);

    /* Version 2 tables migrate: credentials kept, SECADM appended, IDs above 2000. */
    write_v2_table();
    CHECK(profile_store_init() == 2 && profile_store_count() == 3 &&
          profile_store_find("SECADM") == 2 &&
          profile_store_is_admin(OPEN400I_SECADM_USER_ID) &&
          profile_store_get(0)->password_salt[0] == 0xA5 &&
          profile_store_get(1)->password_verifier[31] == 0x5A &&
          profile_store_get(0)->flags == 0 &&
          profile_store_next_user_id() == OPEN400I_FIRST_CREATED_USER_ID &&
          profile_store_init() == 0, 20,
          "version 2 profile table did not migrate");

    /* Version 3 tables upgrade to version 4 with an empty history. */
    write_v3_table();
    CHECK(profile_store_init() == 3 && profile_store_count() == 1 &&
          profile_store_get(0)->password_salt[0] == 0xA5 &&
          profile_store_get(0)->flags == OPEN400I_PROFILE_SECADM &&
          profile_store_get(0)->history_salt[0][0] == 0 &&
          profile_store_next_user_id() == 3005U &&
          persistent_length == 24U + 224U + 4U &&
          profile_store_init() == 0, 24,
          "version 3 profile table did not upgrade");

    persistent_profile[persistent_length - 1U] ^= 0x01U;
    CHECK(profile_store_init() < 0, 21, "corrupt profile checksum was accepted");
    puts("Profile seed, reload, password, history, admin, lockout, rollback, migration, and checksum checks OK");
    return 0;
}
