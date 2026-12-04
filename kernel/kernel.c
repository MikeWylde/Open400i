/*
 * ============================================================================
 * Open400i Operating System
 * ============================================================================
 *
 * File:        kernel.c
 * Description: Main kernel initialization.
 *
 * ============================================================================
 */

#include "open400i.h"
#include "open400i_abi.h"

/* Write one big-endian packed word to the pSeries virtual terminal. */
static void console_write_word(uint64_t packed_word, uint64_t length)
{
    register uint64_t r3 __asm__("r3") = 0x58; /* H_PUT_TERM_CHAR */
    register uint64_t r4 __asm__("r4") = OPEN400I_VTY_REG;
    register uint64_t r5 __asm__("r5") = length;
    register uint64_t r6 __asm__("r6") = packed_word;
    register uint64_t r7 __asm__("r7") = 0;

    __asm__ volatile("sc 1"
                     : "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7)
                     :
                     : "memory", "r0", "r8", "r9", "r10", "r11", "r12",
                       "cr0", "ctr", "xer", "lr");
}

/* Write an arbitrary byte string by packing up to eight bytes per hcall. */
void console_write_bytes(const char *bytes, uint64_t length)
{
    while (length != 0) {
        uint64_t packed = 0;
        uint64_t count = length < 8 ? length : 8;
        for (uint64_t i = 0; i < count; ++i)
            packed |= (uint64_t)(uint8_t)bytes[i] << (56U - 8U * i);
        console_write_word(packed, count);
        bytes += count;
        length -= count;
    }
}

/* Poll one character from the pSeries virtual terminal. */
static int console_read_char(uint8_t *character)
{
    register uint64_t r3 __asm__("r3") = 0x54; /* H_GET_TERM_CHAR */
    register uint64_t r4 __asm__("r4") = OPEN400I_VTY_REG;
    register uint64_t r5 __asm__("r5") = 0;
    register uint64_t r6 __asm__("r6") = 0;
    register uint64_t r7 __asm__("r7") = 0;
    __asm__ volatile("sc 1"
                     : "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7)
                     :
                     : "memory", "r0", "r8", "r9", "r10", "r11", "r12",
                       "cr0", "ctr", "xer", "lr");
    if ((long)r3 != 0 || r4 == 0) return 0;
    /* Read the first byte as the original one-key menu did. The host test
     * driver paces line input so the firmware exposes one byte per poll. */
    *character = (uint8_t)(r5 >> 56);
    return 1;
}

static uint32_t console_read_line(char *output, uint32_t capacity)
{
    if (capacity < 2U) return 0;
    uint32_t length = 0;
    for (;;) {
        uint8_t character = 0;
        if (!console_read_char(&character)) {
            __asm__ volatile("or 27,27,27" ::: "memory");
            continue;
        }
        if (character == '\r' || character == '\n') {
            if (length == 0) continue;
            output[length] = '\0';
            console_write_bytes("\n", 1);
            return length;
        }
        if (character == 8U || character == 127U) {
            if (length != 0) {
                --length;
                console_write_bytes("\b \b", 3);
            }
            continue;
        }
        if (character < 32U || character > 126U || length + 1U >= capacity)
            continue;
        output[length++] = (char)character;
        console_write_bytes("*", 1);
    }
}

/* Command input is visible; password input above remains masked. */
static uint32_t console_read_command(char *output, uint32_t capacity)
{
    if (capacity < 2U) return 0;
    uint32_t length = 0;
    for (;;) {
        uint8_t character = 0;
        if (!console_read_char(&character)) {
            __asm__ volatile("or 27,27,27" ::: "memory");
            continue;
        }
        if (character == '\r' || character == '\n') {
            if (length == 0) continue;
            output[length] = '\0';
            console_write_bytes("\n", 1);
            return length;
        }
        if (character == 8U || character == 127U) {
            if (length != 0) {
                --length;
                console_write_bytes("\b \b", 3);
            }
            continue;
        }
        if (character < 32U || character > 126U || length + 1U >= capacity)
            continue;
        output[length++] = (char)character;
        console_write_bytes((const char *)&output[length - 1U], 1);
    }
}

static uint64_t console_timebase(void)
{
    uint64_t value;
    __asm__ volatile("mftb %0" : "=r"(value));
    return value;
}

static void console_clear_bytes(char *buffer, uint32_t length)
{
    for (uint32_t i = 0; i < length; ++i) buffer[i] = 0;
}

static void console_write_hex32(uint32_t value);
static void console_write_u32(uint32_t value);
static int command_equals(const char *left, const char *right);

#define JOB_LOG_HEADER_BYTES 44U
#define JOB_LOG_OUTPUT_BYTES 2048U
static uint8_t job_log_record[JOB_LOG_HEADER_BYTES + JOB_LOG_OUTPUT_BYTES];
static uint8_t object_display_buffer[OPEN400I_OBJECT_MAX_BYTES];

#define JOB_QUEUE_MAX 4U
#define JOB_QUEUE_HEADER_BYTES 16U
#define JOB_QUEUE_ENTRY_BYTES 20U
struct queued_job_entry {
    uint32_t id;
    char program_name[OPEN400I_PROGRAM_NAME_BYTES];
};
static struct queued_job_entry queued_jobs[JOB_QUEUE_MAX];
static uint32_t queued_job_count;
static uint32_t queued_job_next_id;
static uint8_t job_queue_record[JOB_QUEUE_HEADER_BYTES +
    JOB_QUEUE_MAX * JOB_QUEUE_ENTRY_BYTES + 4U];
static uint32_t selected_queued_job_id;
static int selected_job_is_queued;

static void job_log_put_be32(uint8_t *buffer, uint32_t offset, uint32_t value)
{
    buffer[offset] = (uint8_t)(value >> 24);
    buffer[offset + 1U] = (uint8_t)(value >> 16);
    buffer[offset + 2U] = (uint8_t)(value >> 8);
    buffer[offset + 3U] = (uint8_t)value;
}

static uint32_t job_log_get_be32(const uint8_t *buffer, uint32_t offset)
{
    return ((uint32_t)buffer[offset] << 24) |
           ((uint32_t)buffer[offset + 1U] << 16) |
           ((uint32_t)buffer[offset + 2U] << 8) | buffer[offset + 3U];
}

static uint32_t job_queue_name(uint32_t user_id, char *name)
{
    static const char prefix[] = "SYSTEM/QUEUE";
    uint32_t length = sizeof(prefix) - 1U;
    for (uint32_t i = 0; i < length; ++i) name[i] = prefix[i];
    char digits[10];
    uint32_t digit_count = 0;
    do {
        digits[digit_count++] = (char)('0' + user_id % 10U);
        user_id /= 10U;
    } while (user_id != 0 && digit_count < sizeof(digits));
    while (digit_count != 0) name[length++] = digits[--digit_count];
    name[length] = '\0';
    return length;
}

static uint32_t job_queue_checksum(const uint8_t *data, uint32_t length)
{
    uint32_t hash = 2166136261U;
    for (uint32_t i = 0; i < length; ++i) {
        hash ^= data[i];
        hash *= 16777619U;
    }
    return hash;
}

static int job_queue_load(uint32_t user_id)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t name_length = job_queue_name(user_id, name);
    int result = object_store_get_as(user_id, name, name_length,
                                     job_queue_record,
                                     sizeof(job_queue_record));
    if (result == -2) {
        queued_job_count = 0;
        queued_job_next_id = 1;
        return 0;
    }
    if (result < (int)(JOB_QUEUE_HEADER_BYTES + 4U)) return -1;
    static const char magic[8] = {'O','4','Q','U','E','0','0','1'};
    for (uint32_t i = 0; i < sizeof(magic); ++i)
        if (job_queue_record[i] != (uint8_t)magic[i]) return -1;
    uint32_t count = job_log_get_be32(job_queue_record, 12);
    uint32_t next_id = job_log_get_be32(job_queue_record, 8);
    uint32_t expected_length = JOB_QUEUE_HEADER_BYTES +
        count * JOB_QUEUE_ENTRY_BYTES + 4U;
    if (count > JOB_QUEUE_MAX || next_id == 0 || result != (int)expected_length ||
        job_log_get_be32(job_queue_record, expected_length - 4U) !=
            job_queue_checksum(job_queue_record, expected_length - 4U))
        return -1;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = JOB_QUEUE_HEADER_BYTES + i * JOB_QUEUE_ENTRY_BYTES;
        queued_jobs[i].id = job_log_get_be32(job_queue_record, offset);
        if (queued_jobs[i].id == 0) return -1;
        uint32_t name_length = 0;
        while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
               job_queue_record[offset + 4U + name_length] != 0) {
            queued_jobs[i].program_name[name_length] =
                (char)job_queue_record[offset + 4U + name_length];
            ++name_length;
        }
        if (name_length == 0 || name_length >= OPEN400I_PROGRAM_NAME_BYTES)
            return -1;
        queued_jobs[i].program_name[name_length] = '\0';
    }
    queued_job_count = count;
    queued_job_next_id = next_id;
    return 0;
}

static int job_queue_save(uint32_t user_id)
{
    uint32_t length = JOB_QUEUE_HEADER_BYTES +
        queued_job_count * JOB_QUEUE_ENTRY_BYTES + 4U;
    for (uint32_t i = 0; i < length; ++i) job_queue_record[i] = 0;
    static const char magic[8] = {'O','4','Q','U','E','0','0','1'};
    for (uint32_t i = 0; i < sizeof(magic); ++i)
        job_queue_record[i] = (uint8_t)magic[i];
    job_log_put_be32(job_queue_record, 8, queued_job_next_id);
    job_log_put_be32(job_queue_record, 12, queued_job_count);
    for (uint32_t i = 0; i < queued_job_count; ++i) {
        uint32_t offset = JOB_QUEUE_HEADER_BYTES + i * JOB_QUEUE_ENTRY_BYTES;
        job_log_put_be32(job_queue_record, offset, queued_jobs[i].id);
        for (uint32_t n = 0; n < OPEN400I_PROGRAM_NAME_BYTES; ++n)
            job_queue_record[offset + 4U + n] =
                (uint8_t)queued_jobs[i].program_name[n];
    }
    job_log_put_be32(job_queue_record, length - 4U,
                     job_queue_checksum(job_queue_record, length - 4U));
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t name_length = job_queue_name(user_id, name);
    return object_store_put_as(user_id, name, name_length, job_queue_record,
                               length);
}

static int job_queue_enqueue(uint32_t user_id, const char *program_name,
                             uint32_t *job_id)
{
    if (job_queue_load(user_id) != 0) return -5;
    if (queued_job_count >= JOB_QUEUE_MAX || queued_job_next_id == UINT32_MAX)
        return -28;
    struct queued_job_entry *entry = &queued_jobs[queued_job_count];
    entry->id = queued_job_next_id++;
    for (uint32_t i = 0; i < OPEN400I_PROGRAM_NAME_BYTES; ++i)
        entry->program_name[i] = program_name[i];
    ++queued_job_count;
    int result = job_queue_save(user_id);
    if (result != 0) {
        --queued_job_count;
        --queued_job_next_id;
        return result;
    }
    *job_id = entry->id;
    return 0;
}

static void job_queue_remove_first(uint32_t user_id, uint32_t job_id)
{
    if (job_queue_load(user_id) != 0 || queued_job_count == 0 ||
        queued_jobs[0].id != job_id) return;
    for (uint32_t i = 1; i < queued_job_count; ++i)
        queued_jobs[i - 1U] = queued_jobs[i];
    --queued_job_count;
    if (job_queue_save(user_id) != 0)
        console_write_bytes("Job queue update failed; job may be retried.\n", 46);
}

static int job_queue_select(uint32_t user_id,
                            const struct open400i_program_entry *programs,
                            uint32_t program_count)
{
    if (job_queue_load(user_id) != 0) {
        console_write_bytes("Job queue data is invalid.\n", 27);
        return -1;
    }
    if (queued_job_count == 0) {
        console_write_bytes("No pending jobs.\n", 17);
        return -1;
    }
    for (uint32_t p = 0; p < program_count; ++p) {
        if (!command_equals(queued_jobs[0].program_name, programs[p].name))
            continue;
        selected_queued_job_id = queued_jobs[0].id;
        selected_job_is_queued = 1;
        console_write_bytes("Running queued job ", 19);
        console_write_u32(selected_queued_job_id);
        console_write_bytes("\n", 1);
        return (int)p + 1;
    }
    console_write_bytes("Queued program is not in this catalog.\n", 39);
    return -1;
}

static void job_queue_display(uint32_t user_id)
{
    if (job_queue_load(user_id) != 0) {
        console_write_bytes("Job queue data is invalid.\n", 27);
        return;
    }
    console_write_bytes("Pending jobs:\n", 14);
    for (uint32_t i = 0; i < queued_job_count; ++i) {
        console_write_bytes("  ", 2);
        console_write_u32(queued_jobs[i].id);
        console_write_bytes(" ", 1);
        uint32_t length = 0;
        while (length < OPEN400I_PROGRAM_NAME_BYTES &&
               queued_jobs[i].program_name[length] != '\0') ++length;
        console_write_bytes(queued_jobs[i].program_name, length);
        console_write_bytes("\n", 1);
    }
}

static uint32_t job_log_name(uint32_t user_id, char *name)
{
    static const char prefix[] = "SYSTEM/JOB";
    uint32_t length = sizeof(prefix) - 1U;
    for (uint32_t i = 0; i < length; ++i) name[i] = prefix[i];
    char digits[10];
    uint32_t digit_count = 0;
    do {
        digits[digit_count++] = (char)('0' + user_id % 10U);
        user_id /= 10U;
    } while (user_id != 0 && digit_count < sizeof(digits));
    while (digit_count != 0) name[length++] = digits[--digit_count];
    return length;
}

static int job_log_save(uint32_t user_id, uint32_t job_number,
                        const char *program_name, int run_status)
{
    const uint8_t *output = 0;
    uint32_t output_length = user_program_output(&output);
    if (output_length > JOB_LOG_OUTPUT_BYTES) return -1;
    for (uint32_t i = 0; i < sizeof(job_log_record); ++i)
        job_log_record[i] = 0;
    static const char magic[] = "O4JOB001";
    for (uint32_t i = 0; i < sizeof(magic) - 1U; ++i)
        job_log_record[i] = (uint8_t)magic[i];
    job_log_put_be32(job_log_record, 8, job_number);
    job_log_put_be32(job_log_record, 12,
                     (uint32_t)open400i_user_exit_status);
    job_log_put_be32(job_log_record, 16, (uint32_t)run_status);
    job_log_put_be32(job_log_record, 20,
                     (open400i_user_exit_valid ? 1U : 0U) |
                     (user_program_output_truncated() ? 2U : 0U));
    uint32_t name_length = 0;
    while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
           program_name[name_length] != '\0') {
        job_log_record[24U + name_length] = (uint8_t)program_name[name_length];
        ++name_length;
    }
    job_log_put_be32(job_log_record, 40, output_length);
    for (uint32_t i = 0; i < output_length; ++i)
        job_log_record[JOB_LOG_HEADER_BYTES + i] = output[i];
    char object_name[OPEN400I_OBJECT_NAME_BYTES] = {0};
    uint32_t object_name_length = job_log_name(user_id, object_name);
    return object_store_put_as(user_id, object_name, object_name_length,
                               job_log_record,
                               JOB_LOG_HEADER_BYTES + output_length);
}

static void job_log_display(uint32_t user_id)
{
    char object_name[OPEN400I_OBJECT_NAME_BYTES] = {0};
    uint32_t object_name_length = job_log_name(user_id, object_name);
    int result = object_store_get_as(user_id, object_name, object_name_length,
                                     job_log_record, sizeof(job_log_record));
    if (result < (int)JOB_LOG_HEADER_BYTES ||
        job_log_record[0] != 'O' || job_log_record[1] != '4' ||
        job_log_record[2] != 'J' || job_log_record[3] != 'O' ||
        job_log_record[4] != 'B' || job_log_record[5] != '0' ||
        job_log_record[6] != '0' || job_log_record[7] != '1') {
        console_write_bytes("No saved job log for this profile.\n", 35);
        return;
    }
    uint32_t output_length = job_log_get_be32(job_log_record, 40);
    if (output_length > JOB_LOG_OUTPUT_BYTES ||
        result != (int)(JOB_LOG_HEADER_BYTES + output_length)) {
        console_write_bytes("Saved job log is invalid.\n", 26);
        return;
    }
    static const char last_job[] = "Last completed job: ";
    console_write_bytes(last_job, sizeof(last_job) - 1U);
    console_write_u32(job_log_get_be32(job_log_record, 8));
    console_write_bytes(" Program: ", 10);
    uint32_t name_length = 0;
    while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
           job_log_record[24U + name_length] != 0) ++name_length;
    console_write_bytes((const char *)(job_log_record + 24U), name_length);
    console_write_bytes(" Exit status: 0x", 16);
    console_write_hex32(job_log_get_be32(job_log_record, 12));
    console_write_bytes("\nJob output:\n", 13);
    console_write_bytes((const char *)(job_log_record + JOB_LOG_HEADER_BYTES),
                        output_length);
    if (job_log_record[23] & 2U)
        console_write_bytes("[output truncated at 2048 bytes]\n", 33);
    if (output_length == 0 ||
        job_log_record[JOB_LOG_HEADER_BYTES + output_length - 1U] != '\n')
        console_write_bytes("\n", 1);
}

/* Training-only profile selection; it assigns a profile but is not sign-on. */
static const struct open400i_user_profile *boot_menu_select_profile(void)
{
    static const char heading[] =
        "Open400i training profiles\n";
    for (;;) {
        console_write_bytes(heading, sizeof(heading) - 1U);
        uint32_t count = profile_store_count();
        for (uint32_t i = 0; i < count; ++i) {
            const struct open400i_user_profile *profile = profile_store_get(i);
            char choice = (char)('1' + i);
            uint32_t length = 0;
            while (length < sizeof(profile->name) && profile->name[length] != '\0')
                ++length;
            console_write_bytes("  ", 2);
            console_write_bytes(&choice, 1);
            console_write_bytes(") ", 2);
            console_write_bytes(profile->name, length);
            console_write_bytes("\n", 1);
        }
        console_write_bytes("Profile: ", 9);
        for (;;) {
            uint8_t character = 0;
            if (!console_read_char(&character)) {
                __asm__ volatile("or 27,27,27" ::: "memory");
                continue;
            }
            if (character == '\r' || character == '\n' || character == 0)
                continue;
            if (character >= '1' && character < (uint8_t)('1' + count)) {
                uint32_t index = (uint32_t)(character - '1');
                const struct open400i_user_profile *profile = profile_store_get(index);
                console_write_bytes("Profile selected: ", 18);
                uint32_t length = 0;
                while (length < sizeof(profile->name) && profile->name[length] != '\0')
                    ++length;
                console_write_bytes(profile->name, length);
                console_write_bytes("\n", 1);
                char password[65];
                console_clear_bytes(password, sizeof(password));
                if (!profile_store_has_password(index)) {
                    char confirmation[65];
                    console_clear_bytes(confirmation, sizeof(confirmation));
                    for (;;) {
                        console_write_bytes("Set password (4-64 chars): ", 27);
                        uint32_t password_length = console_read_line(password,
                                                                      sizeof(password));
                        console_write_bytes("Confirm password: ", 18);
                        uint32_t confirmation_length = console_read_line(
                            confirmation, sizeof(confirmation));
                        if (password_length != confirmation_length ||
                            password_length < 4U || password_length > 64U) {
                            console_write_bytes("Password mismatch or too short.\n", 32);
                            console_clear_bytes(password, sizeof(password));
                            console_clear_bytes(confirmation, sizeof(confirmation));
                            continue;
                        }
                        uint8_t difference = 0;
                        for (uint32_t i = 0; i < password_length; ++i)
                            difference |= (uint8_t)password[i] ^
                                          (uint8_t)confirmation[i];
                        if (difference != 0) {
                            console_write_bytes("Password mismatch.\n", 19);
                            console_clear_bytes(password, sizeof(password));
                            console_clear_bytes(confirmation, sizeof(confirmation));
                            continue;
                        }
                        if (profile_store_set_password(index, password,
                                password_length, console_timebase()) != 0) {
                            console_write_bytes("Could not save password.\n", 23);
                            console_clear_bytes(password, sizeof(password));
                            console_clear_bytes(confirmation, sizeof(confirmation));
                            continue;
                        }
                        console_clear_bytes(confirmation, sizeof(confirmation));
                        break;
                    }
                } else {
                    console_write_bytes("Password: ", 10);
                    uint32_t password_length = console_read_line(password,
                                                                  sizeof(password));
                    if (!profile_store_authenticate(index, password,
                                                     password_length)) {
                        console_write_bytes("Invalid password.\n", 18);
                        console_clear_bytes(password, sizeof(password));
                        break;
                    }
                }
                for (uint32_t i = 0; i < sizeof(password); ++i) password[i] = 0;
                return profile;
            }
            console_write_bytes("Invalid profile.\n", 17);
            break;
        }
    }
}

static int command_equals(const char *left, const char *right)
{
    uint32_t i = 0;
    while (left[i] != '\0' && right[i] != '\0') {
        char a = left[i], b = right[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return 0;
        ++i;
    }
    return left[i] == '\0' && right[i] == '\0';
}

static const char *command_argument(const char *command, const char *keyword)
{
    uint32_t i = 0;
    while (keyword[i] != '\0') {
        char a = command[i], b = keyword[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return 0;
        ++i;
    }
    if (command[i] == '\0') return command + i;
    if (command[i] != ' ') return 0;
    return command + i + 1U;
}

/* A private marker object records that this user created a library namespace. */
static int make_library_marker(const char *library, uint32_t library_length,
                               char *marker, uint32_t *marker_length)
{
    if (library == 0 || marker == 0 || marker_length == 0 ||
        library_length == 0 || library_length > 15U ||
        library_length + 5U >= OPEN400I_OBJECT_NAME_BYTES) return 0;
    for (uint32_t i = 0; i < library_length; ++i) {
        if (library[i] == '/' || library[i] == ' ') return 0;
        marker[i] = library[i];
    }
    marker[library_length] = '/';
    marker[library_length + 1U] = '_';
    marker[library_length + 2U] = 'L';
    marker[library_length + 3U] = 'I';
    marker[library_length + 4U] = 'B';
    marker[library_length + 5U] = '\0';
    *marker_length = library_length + 5U;
    return 1;
}

static int library_exists_for_user(uint32_t user_id, const char *library,
                                   uint32_t library_length)
{
    char marker[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t marker_length = 0;
    uint8_t value[12];
    static const char signature[8] = {'O','4','L','I','B','0','0','1'};
    if (!make_library_marker(library, library_length, marker, &marker_length))
        return 0;
    int result = object_store_get_as(user_id, marker, marker_length,
                                     value, sizeof(value));
    if (result != (int)sizeof(value)) return 0;
    for (uint32_t i = 0; i < sizeof(signature); ++i)
        if (value[i] != (uint8_t)signature[i]) return 0;
    return job_log_get_be32(value, 8) == user_id;
}

static int is_library_marker(const char *name, uint32_t length)
{
    return length >= 5U && name[length - 5U] == '/' &&
           name[length - 4U] == '_' && name[length - 3U] == 'L' &&
           name[length - 2U] == 'I' && name[length - 1U] == 'B';
}

static void command_create_library(uint32_t user_id, const char *arguments)
{
    while (*arguments == ' ') ++arguments;
    uint32_t library_length = 0;
    while (arguments[library_length] != '\0' && arguments[library_length] != ' ')
        ++library_length;
    if (library_length == 0 || arguments[library_length] != '\0') {
        console_write_bytes("Usage: CRTLIB name\n", 19);
        return;
    }
    char marker[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t marker_length = 0;
    if (!make_library_marker(arguments, library_length, marker,
                              &marker_length)) {
        console_write_bytes("Invalid library name.\n", 22);
        return;
    }
    if (library_exists_for_user(user_id, arguments, library_length)) {
        console_write_bytes("Library already exists.\n", 24);
        return;
    }
    static const char signature_magic[8] = {'O','4','L','I','B','0','0','1'};
    uint8_t signature[12];
    for (uint32_t i = 0; i < sizeof(signature_magic); ++i)
        signature[i] = (uint8_t)signature_magic[i];
    job_log_put_be32(signature, 8, user_id);
    if (object_store_put_as(user_id, marker, marker_length,
                            signature, sizeof(signature)) != 0) {
        console_write_bytes("Library creation failed.\n", 25);
        return;
    }
    console_write_bytes("Library created.\n", 17);
}

static void command_work_libraries(uint32_t user_id,
                                   uint8_t *objects, uint32_t capacity)
{
    int count = object_store_list_as(user_id, objects, capacity);
    if (count < 0) {
        console_write_bytes("Library list failed.\n", 21);
        return;
    }
    console_write_bytes("Owned libraries:\n", 18);
    for (int i = 0; i < count; ++i) {
        const char *name = (const char *)(objects +
            (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
        uint32_t length = 0;
        while (length < OPEN400I_OBJECT_NAME_BYTES && name[length] != '\0')
            ++length;
        if (!is_library_marker(name, length) ||
            !library_exists_for_user(user_id, name, length - 5U)) continue;
        console_write_bytes("  ", 2);
        console_write_bytes(name, length - 5U);
        console_write_bytes("\n", 1);
    }
}

static void command_create_object(uint32_t user_id, const char *arguments)
{
    while (*arguments == ' ') ++arguments;
    const char *name = arguments;
    uint32_t name_length = 0;
    while (arguments[name_length] != '\0' && arguments[name_length] != ' ')
        ++name_length;
    if (name_length == 0 || name_length > OPEN400I_OBJECT_NAME_BYTES ||
        arguments[name_length] == '\0') {
        console_write_bytes("Usage: CRTOBJ library/name text\n", 32);
        return;
    }
    uint32_t library_length = 0;
    while (library_length < name_length && name[library_length] != '/')
        ++library_length;
    if (library_length == name_length ||
        !library_exists_for_user(user_id, name, library_length)) {
        console_write_bytes("Library not found or access denied.\n", 36);
        return;
    }
    const char *value = arguments + name_length;
    while (*value == ' ') ++value;
    uint32_t value_length = 0;
    while (value[value_length] != '\0') ++value_length;
    int result = object_store_put_as(user_id, name, name_length, value,
                                     value_length);
    if (result == 0)
        console_write_bytes("Object created or replaced.\n", 28);
    else
        console_write_bytes("Object creation failed.\n", 24);
}

static void command_display_object(uint32_t user_id, const char *name)
{
    while (*name == ' ') ++name;
    uint32_t name_length = 0;
    while (name[name_length] != '\0' && name[name_length] != ' ')
        ++name_length;
    if (name_length == 0 || name_length > OPEN400I_OBJECT_NAME_BYTES ||
        name[name_length] != '\0') {
        console_write_bytes("Usage: DSPOBJ library/name\n", 27);
        return;
    }
    int result = object_store_get_as(user_id, name, name_length,
                                     object_display_buffer,
                                     sizeof(object_display_buffer));
    if (result < 0) {
        console_write_bytes("Object read failed or access denied.\n", 37);
        return;
    }
    console_write_bytes((const char *)object_display_buffer, (uint32_t)result);
    if (result == 0 || object_display_buffer[result - 1] != '\n')
        console_write_bytes("\n", 1);
}

/* Authenticated self-service password change; there is no admin reset yet. */
static void command_change_password(uint32_t user_id)
{
    uint32_t profile_index = profile_store_count();
    for (uint32_t i = 0; i < profile_store_count(); ++i) {
        const struct open400i_user_profile *profile = profile_store_get(i);
        if (profile != 0 && profile->user_id == user_id) {
            profile_index = i;
            break;
        }
    }
    if (profile_index >= profile_store_count()) {
        console_write_bytes("Profile not found.\n", 19);
        return;
    }

    char current[65];
    char password[65];
    char confirmation[65];
    console_clear_bytes(current, sizeof(current));
    console_clear_bytes(password, sizeof(password));
    console_clear_bytes(confirmation, sizeof(confirmation));
    console_write_bytes("Current password: ", 18);
    uint32_t current_length = console_read_line(current, sizeof(current));
    if (!profile_store_authenticate(profile_index, current, current_length)) {
        console_write_bytes("Invalid current password.\n", 26);
        goto cleanup;
    }

    for (;;) {
        console_write_bytes("New password (4-64 chars): ", 27);
        uint32_t password_length = console_read_line(password, sizeof(password));
        console_write_bytes("Confirm new password: ", 22);
        uint32_t confirmation_length = console_read_line(confirmation,
                                                         sizeof(confirmation));
        uint8_t difference = 0;
        uint32_t compare_length = password_length < confirmation_length
            ? password_length : confirmation_length;
        for (uint32_t i = 0; i < compare_length; ++i)
            difference |= (uint8_t)password[i] ^ (uint8_t)confirmation[i];
        if (password_length < 4U || password_length > 64U ||
            password_length != confirmation_length || difference != 0) {
            console_write_bytes("Password mismatch or too short.\n", 32);
            console_clear_bytes(password, sizeof(password));
            console_clear_bytes(confirmation, sizeof(confirmation));
            continue;
        }
        if (profile_store_set_password(profile_index, password, password_length,
                                       console_timebase()) != 0) {
            console_write_bytes("Could not save password.\n", 23);
            console_clear_bytes(password, sizeof(password));
            console_clear_bytes(confirmation, sizeof(confirmation));
            continue;
        }
        console_write_bytes("Password changed.\n", 18);
        break;
    }

cleanup:
    console_clear_bytes(current, sizeof(current));
    console_clear_bytes(password, sizeof(password));
    console_clear_bytes(confirmation, sizeof(confirmation));
}

static int command_submit_program(uint32_t user_id, const char *program_name)
{
    uint32_t job_id = 0;
    int result = job_queue_enqueue(user_id, program_name, &job_id);
    if (result != 0) {
        if (result == -28)
            console_write_bytes("Job queue is full.\n", 19);
        else
            console_write_bytes("Could not save queued job.\n", 27);
        return result;
    }
    console_write_bytes("Job ", 4);
    console_write_u32(job_id);
    console_write_bytes(" submitted.\n", 12);
    return 0;
}

/* Minimal CL-like command loop for objects, jobs, profiles, and signoff. */
static int boot_menu_select_program(
    const struct open400i_program_entry *programs, uint32_t program_count,
    uint32_t user_id)
{
    static const char heading[] =
        "Open400i program menu and command environment\n";
    char command[96];
    uint8_t objects[32U * OPEN400I_OBJECT_LIST_ENTRY_BYTES];
    for (;;) {
        selected_queued_job_id = 0;
        selected_job_is_queued = 0;
        console_write_bytes(heading, sizeof(heading) - 1U);
        for (uint32_t i = 0; i < program_count; ++i) {
            console_write_bytes("  ", 2);
            console_write_bytes((const char[]){(char)('1' + i), ')', ' '}, 3);
            uint32_t name_length = 0;
            while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
                   programs[i].name[name_length] != '\0') ++name_length;
            console_write_bytes(programs[i].name, name_length);
            console_write_bytes("\n", 1);
        }
        static const char commands[] =
            "Commands: HELP, CRTLIB, WRKLIB, CRTOBJ, DSPOBJ, WRKOBJ, WRKJOBQ, DSPJOB, SBMJOB, RUNJOB, CHGPWD, SIGNOFF\n";
        console_write_bytes(commands, sizeof(commands) - 1U);
        console_write_bytes("Open400i> ", 10);
        (void)console_read_command(command, sizeof(command));
        if (command_equals(command, "HELP")) {
            static const char help[] =
                "CRTLIB name creates an owned library; WRKLIB lists your libraries.\n"
                "CRTOBJ library/name text creates an object; DSPOBJ library/name reads it.\n"
                "WRKOBJ lists readable objects; WRKJOBQ lists pending jobs.\n"
                "SBMJOB <name|number> queues a program; RUNJOB runs the next pending job.\n"
                "DSPJOB shows the latest saved job log; CHGPWD changes your password.\n"
                "SIGNOFF halts.\n";
            console_write_bytes(help, sizeof(help) - 1U);
            continue;
        }
        if (command_equals(command, "SIGNOFF") || command_equals(command, "0")) {
            console_write_bytes("Boot halted by selection\n", 25);
            return 0;
        }
        const char *arguments = command_argument(command, "CRTOBJ");
        if (arguments != 0) {
            command_create_object(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "CRTLIB");
        if (arguments != 0) {
            command_create_library(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "WRKLIB");
        if (arguments != 0 && *arguments == '\0') {
            command_work_libraries(user_id, objects, sizeof(objects));
            continue;
        }
        arguments = command_argument(command, "DSPOBJ");
        if (arguments != 0) {
            command_display_object(user_id, arguments);
            continue;
        }
        if (command_equals(command, "WRKOBJ")) {
            int count = object_store_list_as(user_id, objects, 32U *
                OPEN400I_OBJECT_LIST_ENTRY_BYTES);
            if (count < 0) {
                console_write_bytes("Object list failed.\n", 20);
                continue;
            }
            console_write_bytes("Readable objects:\n", 18);
            for (int i = 0; i < count; ++i) {
                const char *name = (const char *)(objects +
                    (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
                uint32_t length = 0;
                while (length < OPEN400I_OBJECT_NAME_BYTES && name[length] != '\0')
                    ++length;
                if (is_library_marker(name, length)) continue;
                console_write_bytes("  ", 2);
                console_write_bytes(name, length);
                console_write_bytes("\n", 1);
            }
            continue;
        }
        if (command_equals(command, "DSPJOB")) {
            job_log_display(user_id);
            continue;
        }
        if (command_equals(command, "WRKJOBQ")) {
            job_queue_display(user_id);
            continue;
        }
        if (command_equals(command, "RUNJOB")) {
            int selection = job_queue_select(user_id, programs, program_count);
            if (selection > 0) return selection;
            continue;
        }
        if (command_equals(command, "CHGPWD")) {
            command_change_password(user_id);
            continue;
        }
        if (command_equals(command, "SBMJOB")) {
            static const char usage[] = "Use SBMJOB followed by a catalog name or number.\n";
            console_write_bytes(usage, sizeof(usage) - 1U);
            continue;
        }
        if (command[0] >= '0' && command[0] <= '0' + program_count &&
            command[1] == '\0') {
            if (command[0] == '0') {
                console_write_bytes("Boot halted by selection\n", 25);
                return 0;
            }
            console_write_bytes("Boot choice: ", 13);
            console_write_bytes(command, 1);
            console_write_bytes("\n", 1);
            return (int)(command[0] - '0');
        }
        int is_submit = 0;
        const char *argument = command_argument(command, "SBMJOB");
        if (argument != 0) is_submit = 1;
        else argument = command_argument(command, "CALL");
        if (argument != 0 && *argument != '\0') {
            if (*argument >= '1' && *argument <= '0' + program_count &&
                argument[1] == '\0') {
                uint32_t index = (uint32_t)(*argument - '1');
                if (!is_submit) return (int)index + 1;
                (void)command_submit_program(user_id, programs[index].name);
                continue;
            }
            int submitted = 0;
            for (uint32_t i = 0; i < program_count; ++i) {
                if (command_equals(argument, programs[i].name)) {
                    if (is_submit) {
                        (void)command_submit_program(user_id,
                                                     programs[i].name);
                        submitted = 1;
                        break;
                    }
                    static const char calling[] = "Calling program: ";
                    console_write_bytes(calling, sizeof(calling) - 1U);
                    uint32_t name_length = 0;
                    while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
                           programs[i].name[name_length] != '\0') ++name_length;
                    console_write_bytes(programs[i].name, name_length);
                    console_write_bytes("\n", 1);
                    return (int)i + 1;
                }
            }
            if (submitted) continue;
        }
        static const char unknown[] = "Unknown command or program. Enter HELP.\n";
        console_write_bytes(unknown, sizeof(unknown) - 1U);
    }
}

static void console_write_u32(uint32_t value)
{
    char digits[10];
    uint32_t length = 0;
    do {
        digits[length++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0 && length < sizeof(digits));
    while (length != 0) console_write_bytes(&digits[--length], 1);
}

static void console_write_hex32(uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    for (int shift = 28; shift >= 0; shift -= 4)
        console_write_bytes(&digits[(value >> shift) & 0xFU], 1);
}

/*
 * QEMU's pSeries virtual terminal is exposed through the sPAPR hypervisor
 * call interface. 0x58 is H_PUT_TERM_CHAR; it writes a short byte string to
 * the VTY whose unit address is OPEN400I_VTY_REG.
 *
 * The unit address is an hcall identifier, not a memory-mapped UART register.
 */
/*
 * Kernel boot marker.
 *
 * This variable is stored in the BSS section.
 *
 * The boot assembly code must initialize BSS to zero before
 * entering kernel_main().
 *
 * We use this variable to verify that the kernel reached
 * its C initialization stage.
 *
 * The volatile keyword prevents the compiler from optimizing
 * away accesses to this variable.
 */

volatile uint64_t open400i_boot_marker;

/* Recorded for early-boot inspection and used by the device-tree parser. */
volatile uint64_t open400i_fdt_address;
volatile uint64_t open400i_initial_gprs[10];
volatile uint64_t open400i_memory_base;
volatile uint64_t open400i_memory_size;
volatile uint64_t open400i_hpt_group_mask;
volatile uint64_t open400i_timer_ticks;
uintptr_t open400i_relocation_delta;

extern void open400i_timer_vector_handler(void);

/* Install the Book3S decrementer vector and arm a periodic timer. The vector
 * contains a relative branch, so it remains valid at the runtime ELF address. */
static int timer_start(void)
{
    const uintptr_t vector_address = 0x900;
    uintptr_t handler = (uintptr_t)open400i_timer_vector_handler;
    int64_t displacement = (int64_t)handler - (int64_t)vector_address;

    if ((displacement & 3) != 0 || displacement < -0x02000000LL ||
        displacement > 0x01FFFFFCLL) {
        return 0;
    }

    /* PowerPC's I-form branch: opcode 18, signed 26-bit relative offset. */
    uint32_t branch = 0x48000000U |
                      ((uint32_t)displacement & 0x03FFFFFCU);
    __asm__ volatile("stw %0,0(%1)"
                     :: "r"(branch), "b"(vector_address) : "memory");

    __asm__ volatile("sync\n\t"
                     "dcbst 0,%0\n\t"
                     "sync\n\t"
                     "icbi 0,%0\n\t"
                     "isync"
                     :: "r"(vector_address) : "memory");

    uintptr_t ticks_address = (uintptr_t)&open400i_timer_ticks;
    __asm__ volatile("mtspr 274,%0" :: "r"(ticks_address) : "memory");

    /* Clear DEC with a 10,000,000 timebase-tick interval before enabling EE. */
    __asm__ volatile("lis 0,0x0098\n\t"
                     "ori 0,0,0x9680\n\t"
                     "mtspr 22,0\n\t"
                     "mfmsr 0\n\t"
                     "ori 0,0,0x8000\n\t"
                     "mtmsrd 0\n\t"
                     "isync"
                     ::: "r0", "memory");
    return 1;
}

/* Stop the demonstration timer after its three-tick smoke check. */
static void timer_stop(void)
{
    /* Clear only numeric MSR bit 15 (EE), preserving PR and all other state. */
    __asm__ volatile("mfmsr 0\n\t"
                     "li 9,1\n\t"
                     "sldi 9,9,15\n\t"
                     "andc 0,0,9\n\t"
                     "mtmsrd 0\n\t"
                     "isync"
                     ::: "r0", "r9", "memory");
}

/* A temporary identity-mapped bump allocator for the first kernel milestone. */
extern char __kernel_end[];
static uintptr_t next_free_page;
static uintptr_t free_page_head;
static uintptr_t heap_cursor;
static uintptr_t heap_page_end;

#define PAGE_SIZE 4096ULL
#define GUEST_RAM_END ((uintptr_t)OPEN400I_RAM_MIB * 1024ULL * 1024ULL)
#define FDT_MAGIC 0xD00DFEEDU
#define FDT_HEADER_BYTES 40U
#define FDT_SCAN_BYTES (32U * 1024U * 1024U)

static uint32_t fdt_word(const volatile uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) |
           ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) |
           (uint32_t)bytes[3];
}

static int fdt_header_valid(uintptr_t address)
{
    if (address < 0x00100000 || address > GUEST_RAM_END - FDT_HEADER_BYTES)
        return 0;

    const volatile uint8_t *header = (const volatile uint8_t *)address;
    uint32_t total_size = fdt_word(header + 4);
    uint32_t structure_offset = fdt_word(header + 8);
    uint32_t strings_offset = fdt_word(header + 12);
    uint32_t version = fdt_word(header + 20);
    uint32_t strings_size = fdt_word(header + 32);
    uint32_t structure_size = fdt_word(header + 36);

    return fdt_word(header) == FDT_MAGIC &&
           total_size >= FDT_HEADER_BYTES && total_size <= FDT_SCAN_BYTES &&
           address + total_size <= GUEST_RAM_END &&
           structure_offset <= total_size && structure_size >= 8 &&
           structure_size <= total_size - structure_offset &&
           strings_offset <= total_size &&
           strings_size <= total_size - strings_offset &&
           version >= 16 && version <= 17 &&
           fdt_word(header + structure_offset) == 1 &&
           fdt_word(header + structure_offset + structure_size - 4) == 9;
}

/* Search the top 32 MiB, reserved by pSeries firmware for boot-time data. */
static uintptr_t find_fdt(void)
{
    uintptr_t start = GUEST_RAM_END - FDT_SCAN_BYTES;
    uintptr_t address = (GUEST_RAM_END - FDT_HEADER_BYTES) & ~(uintptr_t)3;

    while (address >= start) {
        if (fdt_word((const volatile uint8_t *)address) == FDT_MAGIC &&
            fdt_header_valid(address)) return address;

        address -= 4;
    }

    return 0;
}

static int bytes_equal(const volatile uint8_t *left, const char *right,
                       uint32_t length)
{
    for (uint32_t i = 0; i < length; ++i) {
        if (left[i] != (uint8_t)right[i]) {
            return 0;
        }
    }
    return 1;
}

static uint64_t fdt_cells_to_u64(const volatile uint8_t *value,
                                uint32_t cell_count)
{
    uint64_t result = 0;
    for (uint32_t i = 0; i < cell_count; ++i) {
        result = (result << 32) | fdt_word(value + i * 4);
    }
    return result;
}

/* Read the hypervisor-owned HPT size advertised on the pSeries CPU node. */
static uint32_t parse_fdt_pft_shift(uintptr_t fdt_address)
{
    const volatile uint8_t *fdt = (const volatile uint8_t *)fdt_address;
    uint32_t structure_size = fdt_word(fdt + 36);
    uint32_t strings_size = fdt_word(fdt + 32);
    const volatile uint8_t *structure = fdt + fdt_word(fdt + 8);
    const volatile uint8_t *strings = fdt + fdt_word(fdt + 12);
    uint32_t cursor = 0;
    uint32_t depth = 0;
    uint32_t cpu_depth = UINT32_MAX;

    while (cursor + 4 <= structure_size) {
        uint32_t token = fdt_word(structure + cursor);
        cursor += 4;
        if (token == 1) { /* FDT_BEGIN_NODE */
            uint32_t start = cursor;
            while (cursor < structure_size && structure[cursor] != 0) ++cursor;
            if (cursor >= structure_size) return 0;
            uint32_t length = cursor - start;
            if ((length >= 5 && bytes_equal(structure + start, "cpu@", 4)) ||
                (length >= 15 && bytes_equal(structure + start,
                                              "PowerPC,POWER", 12)))
                cpu_depth = depth + 1U;
            cursor = (cursor + 4U) & ~3U;
            ++depth;
        } else if (token == 2) { /* FDT_END_NODE */
            if (depth == cpu_depth) cpu_depth = UINT32_MAX;
            if (depth != 0) --depth;
        } else if (token == 3) { /* FDT_PROP */
            if (cursor + 8 > structure_size) return 0;
            uint32_t length = fdt_word(structure + cursor);
            uint32_t name_offset = fdt_word(structure + cursor + 4);
            cursor += 8;
            if (length > structure_size - cursor || name_offset >= strings_size)
                return 0;
            const volatile uint8_t *name = strings + name_offset;
            if (depth == cpu_depth && length >= 8 &&
                name_offset + 12 < strings_size &&
                bytes_equal(name, "ibm,pft-size", 12) && name[12] == 0) {
                uint32_t shift = fdt_word(structure + cursor + 4);
                if (shift >= 18 && shift <= 31) return shift;
            }
            cursor = (cursor + length + 3U) & ~3U;
        } else if (token == 4) { /* FDT_NOP */
            continue;
        } else if (token == 9) { /* FDT_END */
            break;
        } else {
            return 0;
        }
    }
    return 0;
}

/* Find the first memory range described by the FDT's /memory node. */
static int parse_fdt_memory(uintptr_t fdt_address)
{
    const volatile uint8_t *fdt = (const volatile uint8_t *)fdt_address;
    uint32_t total_size = fdt_word(fdt + 4);
    uint32_t structure_offset = fdt_word(fdt + 8);
    uint32_t strings_offset = fdt_word(fdt + 12);
    uint32_t strings_size = fdt_word(fdt + 32);
    uint32_t structure_size = fdt_word(fdt + 36);
    const volatile uint8_t *structure = fdt + structure_offset;
    const volatile uint8_t *strings = fdt + strings_offset;
    uint32_t address_cells = 2;
    uint32_t size_cells = 2;

    if (fdt_word(fdt) != FDT_MAGIC || total_size < FDT_HEADER_BYTES ||
        structure_offset > total_size || structure_size > total_size - structure_offset ||
        strings_offset > total_size || strings_size > total_size - strings_offset ||
        fdt_word(structure) != 1) {
        return 0;
    }

    /* Read the root cell widths. The root node name is an empty string. */
    uint32_t cursor = 4;
    while (cursor < structure_size && structure[cursor] != 0) ++cursor;
    if (cursor >= structure_size) return 0;
    cursor = (cursor + 4) & ~3U;
    while (cursor + 12 <= structure_size) {
        uint32_t token = fdt_word(structure + cursor);
        if (token == 4) { cursor += 4; continue; }
        if (token != 3) break;
        uint32_t length = fdt_word(structure + cursor + 4);
        uint32_t name_offset = fdt_word(structure + cursor + 8);
        if (name_offset >= strings_size || length > structure_size - cursor - 12)
            return 0;
        const volatile uint8_t *prop = strings + name_offset;
        const volatile uint8_t *value = structure + cursor + 12;
        if (length == 4 && bytes_equal(prop, "#address-cells", 14))
            address_cells = fdt_word(value);
        else if (length == 4 && bytes_equal(prop, "#size-cells", 11))
            size_cells = fdt_word(value);
        cursor = (cursor + 12 + length + 3) & ~3U;
    }

    /* Locate the pSeries memory node name in the structure block directly.
     * The node is root-level in this platform's FDT; direct search avoids
     * walking the large, deeply nested PCI subtree ahead of it. */
    for (uint32_t name_start = 4; name_start + 8 <= structure_size; ++name_start) {
        if (!bytes_equal(structure + name_start, "memory@", 7)) continue;
        uint32_t name_end = name_start;
        while (name_end < structure_size && structure[name_end] != 0) ++name_end;
        if (name_end >= structure_size) continue;

        uint32_t name_length = name_end - name_start;
        if (name_length <= 7) continue;

        cursor = (name_end + 4) & ~3U;
        while (cursor + 4 <= structure_size) {
            uint32_t token = fdt_word(structure + cursor);
            cursor += 4;
            if (token == 2) break;
            if (token == 4) continue;
            if (token != 3 || cursor + 8 > structure_size) return 0;

            uint32_t length = fdt_word(structure + cursor);
            uint32_t name_offset = fdt_word(structure + cursor + 4);
            cursor += 8;
            if (length > structure_size - cursor || name_offset >= strings_size)
                return 0;
            const volatile uint8_t *prop = strings + name_offset;
            const volatile uint8_t *value = structure + cursor;
            if (name_offset + 3 < strings_size &&
                bytes_equal(prop, "reg", 3) && prop[3] == 0 &&
                address_cells >= 1 && address_cells <= 2 &&
                size_cells >= 1 && size_cells <= 2 &&
                length >= 4 * (address_cells + size_cells)) {
                uint64_t memory_base = fdt_cells_to_u64(value, address_cells);
                uint64_t memory_size = fdt_cells_to_u64(
                    value + address_cells * 4, size_cells);
                if (memory_size == 0 || memory_base >= GUEST_RAM_END ||
                    memory_size > GUEST_RAM_END - memory_base ||
                    memory_base + memory_size <= (uintptr_t)__kernel_end)
                    return 0;

                open400i_memory_base = memory_base;
                open400i_memory_size = memory_size;
                uint32_t hpt_shift = parse_fdt_pft_shift(fdt_address);
                if (hpt_shift == 0) {
                    uint32_t memory_shift = 0;
                    uint64_t rounded = 1;
                    while (rounded < memory_size && memory_shift < 63) {
                        rounded <<= 1;
                        ++memory_shift;
                    }
                    hpt_shift = memory_shift > 6 ? memory_shift - 6 : 18;
                    if (hpt_shift < 18) hpt_shift = 18;
                }
                open400i_hpt_group_mask =
                    (1ULL << (hpt_shift - 7U)) - 1U;
                return 1;
            }
            cursor = (cursor + length + 3) & ~3U;
        }
        return 0;
    }
    return 0;
}

void *page_alloc(void)
{
    if (next_free_page == 0) {
        uintptr_t kernel_end = (uintptr_t)__kernel_end;
        next_free_page = (kernel_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    }

    uintptr_t ram_end = open400i_memory_size != 0
        ? (uintptr_t)(open400i_memory_base + open400i_memory_size)
        : GUEST_RAM_END;

    /* Reuse returned pages before extending the bump region. */
    if (free_page_head != 0) {
        uintptr_t page = free_page_head;
        free_page_head = *(uintptr_t *)page;
        return (void *)page;
    }

    if (ram_end < PAGE_SIZE || next_free_page > ram_end - PAGE_SIZE) {
        return 0;
    }

    void *page = (void *)next_free_page;
    next_free_page += PAGE_SIZE;
    return page;
}

/* Return a page to a LIFO free list. Reject unaligned, out-of-range, and
 * duplicate frees so allocator bookkeeping errors fail closed. */
int page_free(void *memory)
{
    uintptr_t page = (uintptr_t)memory;
    uintptr_t ram_end = open400i_memory_size != 0
        ? (uintptr_t)(open400i_memory_base + open400i_memory_size)
        : GUEST_RAM_END;
    uintptr_t first_page = ((uintptr_t)__kernel_end + PAGE_SIZE - 1) &
                           ~(PAGE_SIZE - 1);

    if (memory == 0 || ram_end < PAGE_SIZE ||
        (page & (PAGE_SIZE - 1)) != 0 ||
        page < first_page || page >= next_free_page ||
        page > ram_end - PAGE_SIZE) {
        return 0;
    }

    for (uintptr_t current = free_page_head; current != 0;
         current = *(uintptr_t *)current) {
        if (current == page) return 0;
    }

    *(uintptr_t *)page = free_page_head;
    free_page_head = page;
    return 1;
}

/* Small page-backed kernel heap for early boot allocations. Requests are
 * 16-byte aligned, cannot exceed one page, and are not yet individually freed. */
static void *kmalloc(uint64_t bytes)
{
    if (bytes == 0 || bytes > PAGE_SIZE) return 0;
    bytes = (bytes + 15U) & ~15ULL;

    if (heap_cursor == 0 || bytes > heap_page_end - heap_cursor) {
        void *page = page_alloc();
        if (page == 0) return 0;
        heap_cursor = (uintptr_t)page;
        heap_page_end = heap_cursor + PAGE_SIZE;
    }

    void *result = (void *)heap_cursor;
    heap_cursor += bytes;
    return result;
}


/*
 * ============================================================================
 * kernel_main()
 * ============================================================================
 *
 * This is the main entry point of the Open400i kernel.
 *
 * It is called by boot/entry.S.
 *
 * At this early development stage, we do not yet have:
 *
 * - Serial console
 * - Memory manager
 * - Interrupt controller
 * - Device manager
 * - Scheduler
 *
 * Those components will be introduced incrementally.
 *
 * ============================================================================
 */

void kernel_main(uint64_t arg0, uint64_t arg1, uintptr_t relocation_delta)
{
    (void)arg1;
    open400i_relocation_delta = relocation_delta;

    /* Establish deterministic allocator state even if firmware left RAM dirty. */
    next_free_page = 0;
    free_page_head = 0;
    heap_cursor = 0;
    heap_page_end = 0;
    open400i_memory_base = 0;
    open400i_memory_size = 0;


    /*
     * Store a recognizable 64-bit value.
     *
     * Hexadecimal representation:
     *
     * 0x4F 50 45 4E 34 30 30 49
     *
     * These bytes correspond to the ASCII characters:
     *
     * OPEN400I
     */
    open400i_boot_marker = 0x4F50454E34303049ULL;

    /* Make early boot observable before adding drivers and a shell. */
    /* These constants are packed in display order for the PAPR hcall ABI. */
    console_write_word(0x4F70656E34303069ULL, 8); /* "Open400i" */
    console_write_word(0x20302E312E302062ULL, 8); /* " 0.1.0 b" */
    console_write_word(0x6F6F746564206F6EULL, 8); /* "ooted on" */
    console_write_word(0x2051454D55207073ULL, 8); /* " QEMU ps" */
    console_write_word(0x65726965730D0A00ULL, 7); /* "eries\r\n" */

    /* On a conventional pSeries Linux handoff arg0 is the FDT pointer. */
    open400i_fdt_address = arg0;
    if (!fdt_header_valid((uintptr_t)arg0)) {
        open400i_fdt_address = find_fdt();
    }

    if (open400i_fdt_address != 0) {
        console_write_word(0x46445420666F756EULL, 8); /* "FDT foun" */
        console_write_word(0x640D0A0000000000ULL, 3); /* "d\r\n" */
        if (parse_fdt_memory(open400i_fdt_address)) {
            console_write_word(0x52414D206D617020ULL, 8); /* "RAM map " */
            console_write_word(0x666F756E640D0A00ULL, 7); /* "found\r\n" */
        } else {
            /* Keep the configured QEMU RAM limit as a safe early fallback. */
            console_write_word(0x52414D206D617020ULL, 8); /* "RAM map " */
            console_write_word(0x696E76616C69640DULL, 8); /* "invalid\r" */
            console_write_word(0x0A00000000000000ULL, 1); /* "\n" */
        }
    } else {
        console_write_word(0x4E6F204644540D0AULL, 8); /* "No FDT\r\n" */
    }

    /* Check distinct page allocation and read/write, then verify that freeing
     * a page makes it available again through the free list. */
    volatile uint64_t *page_a = (volatile uint64_t *)page_alloc();
    volatile uint64_t *page_b = (volatile uint64_t *)page_alloc();
    volatile uint64_t *page_c = 0;
    if (page_a != 0 && page_b != 0 && page_a != page_b) {
        page_a[0] = 0x4F50454E34303031ULL;
        page_b[0] = 0x4F50454E34303032ULL;
        if (page_a[0] == 0x4F50454E34303031ULL &&
            page_b[0] == 0x4F50454E34303032ULL) {
            console_write_word(0x5061676520616C6CULL, 8); /* "Page all" */
            console_write_word(0x6F6361746F72204FULL, 8); /* "ocator O" */
            console_write_word(0x4B0D0A0000000000ULL, 3); /* "K\r\n" */
        } else {
            console_write_word(0x5061676520746573ULL, 8); /* "Page tes" */
            console_write_word(0x74206661696C0D0AULL, 8); /* "t fail\r\n" */
        }
        if (page_free((void *)page_a)) {
            page_c = (volatile uint64_t *)page_alloc();
            if (page_c == page_a) {
                console_write_word(0x46726565206C6973ULL, 8); /* "Free lis" */
                console_write_word(0x74204F4B0D0A0000ULL, 6); /* "t OK\r\n" */
            } else {
                console_write_word(0x5265757365206661ULL, 8); /* "Reuse fa" */
                console_write_word(0x696C65640D0A0000ULL, 6); /* "iled\r\n" */
            }
        } else {
            console_write_word(0x4672656520666169ULL, 8); /* "Free fai" */
            console_write_word(0x6C65640D0A0000ULL, 5); /* "led\r\n" */
        }
    } else {
        console_write_word(0x5061676520616C6CULL, 8); /* "Page all" */
        console_write_word(0x6F63206661696C0DULL, 8); /* "oc fail\r" */
        console_write_word(0x0A00000000000000ULL, 1);
    }

    /* Exercise the page-backed kernel heap and its alignment guarantee. */
    volatile uint64_t *heap_a = (volatile uint64_t *)kmalloc(24);
    volatile uint64_t *heap_b = (volatile uint64_t *)kmalloc(64);
    if (heap_a != 0 && heap_b != 0 && heap_a != heap_b &&
        (((uintptr_t)heap_a & 15U) == 0) && (((uintptr_t)heap_b & 15U) == 0)) {
        heap_a[0] = 0x4F50454E48454150ULL;
        heap_b[0] = 0x4F50454E48454151ULL;
        if (heap_a[0] == 0x4F50454E48454150ULL &&
            heap_b[0] == 0x4F50454E48454151ULL) {
            console_write_word(0x4B65726E656C2068ULL, 8); /* "Kernel h" */
            console_write_word(0x656170204F4B0D0AULL, 8); /* "eap OK\r\n" */
        }
    }

    /* Confirm that real decrementer exceptions arrive and rearm periodically. */
    if (timer_start()) {
        while (open400i_timer_ticks < 3) {
            __asm__ volatile("or 27,27,27" ::: "memory");
        }
        timer_stop();
        console_write_word(0x54696D657220696EULL, 8); /* "Timer in" */
        console_write_word(0x7465727275707420ULL, 8); /* "terrupt " */
        console_write_word(0x4F4B0D0A00000000ULL, 4); /* "OK\r\n" */
    } else {
        console_write_word(0x54696D6572207365ULL, 8); /* "Timer se" */
        console_write_word(0x747570206661696CULL, 8); /* "tup fail" */
        console_write_word(0x0D0A000000000000ULL, 2);
    }

    struct open400i_program_entry programs[OPEN400I_MAX_PROGRAMS];
    uint32_t program_count = 0;
    uint64_t program_size = 0;
    uint8_t *program_image = (uint8_t *)OPEN400I_PROGRAM_STAGING;
    int storage_status = vscsi_block_smoke(open400i_fdt_address,
                                            programs,
                                            OPEN400I_MAX_PROGRAMS,
                                            &program_count);
    if (storage_status == 1) {
        console_write_word(0x735041505220626CULL, 8); /* "sPAPR bl" */
        console_write_word(0x6F636B20492F4F20ULL, 8); /* "ock I/O " */
        console_write_word(0x4F4B0D0A00000000ULL, 4); /* "OK\r\n" */
        console_write_bytes("Program catalog loaded\n", 23);
        int object_status = object_store_init();
        if (object_status >= 0) {
            console_write_bytes("Object store mounted\n", 21);
            if (object_status > 0)
                console_write_bytes("Incomplete object tail ignored\n", 31);
            int profile_status = profile_store_init();
            if (profile_status < 0) {
                console_write_bytes("Profile store mount failed\n", 27);
                storage_status = 0;
            } else if (profile_status > 0) {
                console_write_bytes("Profiles created\n", 17);
            } else {
                console_write_bytes("Profiles loaded\n", 16);
            }
        } else {
            console_write_bytes("Object store mount failed\n", 26);
            storage_status = 0;
        }
    } else {
        console_write_word(0x7350415052206469ULL, 8); /* "sPAPR di" */
        console_write_word(0x736B207265616420ULL, 8); /* "sk read " */
        console_write_word(0x6661696C0D0A0000ULL, 6); /* "fail\r\n" */
        console_write_word(0x3078000000000000ULL, 2); /* "0x" */
        for (int shift = 16; shift >= 0; shift -= 4) {
            uint8_t digit = (uint8_t)((storage_status >> shift) & 0xFU);
            console_write_word((uint64_t)(digit < 10 ? '0' + digit : 'A' + digit - 10) << 56, 1);
        }
        console_write_word(0x0D0A000000000000ULL, 2);
    }

    uint32_t active_user_id = 0;
    if (storage_status == 1) {
        const struct open400i_user_profile *selected_profile =
            boot_menu_select_profile();
        if (selected_profile == 0 || user_program_set_identity(
                selected_profile->user_id, selected_profile->group_id) != 0) {
            console_write_bytes("Profile activation failed\n", 26);
            vscsi_close();
            storage_status = 0;
        } else {
            active_user_id = selected_profile->user_id;
        }
    }

    if (storage_status == 1) {
        uint32_t job_number = 0;
        for (;;) {
            int selection = boot_menu_select_program(programs, program_count,
                                                      active_user_id);
            if (selection == 0) {
                vscsi_close();
                console_write_bytes("Boot halted by selection\n", 25);
                break;
            }
            if (selection < 0) continue;

            int load_status = vscsi_load_program((uint32_t)selection - 1U,
                                                 program_image,
                                                 OPEN400I_PROGRAM_MAX,
                                                 &program_size);
            if (load_status != 0) {
                console_write_bytes("Selected ELF load failed\n", 25);
                vscsi_close();
                break;
            }

            console_write_bytes("Selected ELF loaded\n", 20);
            int run_status = user_program_run(program_image, program_size);
            uint32_t current_job_number = selected_job_is_queued
                ? selected_queued_job_id : ++job_number;
            int log_saved = job_log_save(active_user_id, current_job_number,
                                         programs[selection - 1].name,
                                         run_status) == 0;
            if (!log_saved)
                console_write_bytes("Job log save failed\n", 20);
            else
                console_write_bytes("Job log saved\n", 14);
            if (selected_job_is_queued && log_saved &&
                open400i_user_cleanup_ok)
                job_queue_remove_first(active_user_id, selected_queued_job_id);
            console_write_bytes("Job ", 4);
            console_write_u32(current_job_number);
            console_write_bytes(" exit status: 0x", 16);
            console_write_hex32((uint32_t)open400i_user_exit_status);
            console_write_bytes("\n", 1);
            if (open400i_user_exit_valid)
                console_write_bytes("User program exit OK\n", 21);
            else {
                static const char error_prefix[] = "User program failed, code 0x";
                console_write_bytes(error_prefix, sizeof(error_prefix) - 1U);
                console_write_hex32((uint32_t)run_status);
                console_write_bytes("\n", 1);
            }
            console_write_bytes("Job complete: ", 14);
            console_write_u32(current_job_number);
            console_write_bytes("\n", 1);
            if (!open400i_user_cleanup_ok) {
                console_write_bytes("Job cleanup failed; stopping\n", 29);
                vscsi_close();
                break;
            }
        }
    }


    /*
     * Kernel halt loop.
     *
     * We intentionally stop execution here.
     *
     * A real operating system must not return from its kernel
     * entry point to the bootloader.
     *
     * Later, this loop will be replaced with the kernel's
     * main initialization sequence and scheduler.
     */

    for (;;)
    {
        /*
         * Prevent the compiler from removing the loop body.
         *
         * This instruction does not perform useful work.
         * It simply acts as a harmless PowerPC instruction.
         */
        __asm__ volatile ("or 27,27,27" ::: "memory");
    }
}
