#ifndef OPEN400I_H
#define OPEN400I_H

#include <stdint.h>

#define OPEN400I_NAME       "Open400i"
#define OPEN400I_VERSION    "0.1.0"

#define OPEN400I_ARCH       "PPC64"
#define OPEN400I_ENDIAN     "Big Endian"

#define OPEN400I_PLATFORM   "QEMU pseries"
#define OPEN400I_CPU        "POWER8"

#ifndef OPEN400I_RAM_MIB
#define OPEN400I_RAM_MIB    512
#endif

/* Device-tree node unit address; this is not a memory-mapped UART register. */
#define OPEN400I_VTY_REG    0x71000000ULL
#define OPEN400I_PROGRAM_STAGING 0x02000000ULL
#define OPEN400I_PROGRAM_MAX (2ULL * 1024ULL * 1024ULL)
#define OPEN400I_MAX_PROGRAMS 4U
#define OPEN400I_PROGRAM_NAME_BYTES 16U
/* The sign-on menu selects profiles with one digit, so keep this <= 9. */
#define OPEN400I_MAX_USER_PROFILES 8U
/* OPEN400I_OBJECT_MAX_COUNT and OPEN400I_OBJECT_LIST_MAX_BYTES: open400i_abi.h */

/* Profile flags stored in profile-table format version 3. */
#define OPEN400I_PROFILE_SECADM   0x1U /* may administer other profiles */
#define OPEN400I_PROFILE_DISABLED 0x2U /* sign-on refused until re-enabled */
#define OPEN400I_PROFILE_PWDEXP   0x4U /* password must change at next sign-on */
#define OPEN400I_PROFILE_FLAG_MASK 0x7U
/* Consecutive bad passwords before a non-administrator profile is disabled. */
#define OPEN400I_PROFILE_MAX_FAILED_SIGNONS 3U
#define OPEN400I_SECADM_USER_ID 100U
#define OPEN400I_SECADM_GROUP_ID 1U
#define OPEN400I_DEFAULT_GROUP_ID 10U
/* First user ID handed out by CRTUSRPRF; IDs are never reused. */
#define OPEN400I_FIRST_CREATED_USER_ID 3000U
/* Password rule results from profile_store_set/reset_password and create. */
#define OPEN400I_PASSWORD_MATCHES_NAME (-1001)
#define OPEN400I_PASSWORD_UNCHANGED (-1002)
#define OPEN400I_PASSWORD_REUSED (-1003)
#define OPEN400I_PASSWORD_TOO_SHORT (-1004)
#define OPEN400I_PASSWORD_NO_DIGIT (-1005)
#define OPEN400I_PASSWORD_MIN_LENGTH 4U  /* default and lowest MINLEN */
#define OPEN400I_PASSWORD_MAX_MINLEN 32U
/* Earlier passwords an owner may not reuse (profile table format 4). */
#define OPEN400I_PASSWORD_HISTORY 3U

struct open400i_user_profile {
    char name[9];
    uint32_t user_id;
    uint32_t group_id;
    uint32_t flags;
    uint32_t failed_signons;
    uint8_t password_salt[16];
    uint8_t password_verifier[32];
    /* Newest first; an all-zero salt marks an empty slot. */
    uint8_t history_salt[OPEN400I_PASSWORD_HISTORY][16];
    uint8_t history_verifier[OPEN400I_PASSWORD_HISTORY][32];
    /* UTC date (YYYYMMDD) the password was set; 0 = not known. */
    uint32_t password_date;
};

struct open400i_program_entry {
    char name[OPEN400I_PROGRAM_NAME_BYTES];
    uint64_t start_lba;
    uint64_t size;
};

void kernel_main(uint64_t arg0, uint64_t arg1, uintptr_t relocation_delta);
void *page_alloc(void);
int page_free(void *memory);
int vscsi_block_smoke(uintptr_t fdt_address,
                      struct open400i_program_entry *programs,
                      uint32_t program_capacity, uint32_t *program_count);
int vscsi_load_program(uint32_t index, void *program_buffer,
                       uint64_t program_capacity, uint64_t *program_size);
void vscsi_close(void);
int vscsi_store_read(uint32_t lba, void *buffer);
int vscsi_store_write(uint32_t lba, const void *buffer);
/* Installs the exception vectors and the kernel's exception context; a
 * kernel-state fault then reports and stops the system (2026-12-06). */
int open400i_exception_context_install(void);
/* Multi-block object-store I/O (2026-12-06): 1 to VSCSI_STORE_MAX_BLOCKS
 * consecutive sectors in one disk command. */
#define VSCSI_STORE_MAX_BLOCKS 8U
int vscsi_store_read_blocks(uint32_t lba, uint32_t count, void *buffer);
int vscsi_store_write_blocks(uint32_t lba, uint32_t count, const void *buffer);
/* read commands, read sectors, write commands, write sectors since boot. */
void vscsi_store_counts(uint32_t counts[4]);
int object_store_init(void);
void object_store_set_job_group(uint32_t group_id);
/* The record file loaded by record_file_load_as (kernel/record_file.c). */
struct open400i_record_file {
    uint32_t rcdlen;
    uint32_t slots;
    uint32_t keylen;   /* 0 for an unkeyed (O4PF0001) file */
    uint32_t header;   /* 16 (O4PF0001), 20 (O4PF0002), 24 + 12 x fields (O4PF0003) */
    uint8_t *data;
};
extern struct open400i_record_file record_file;
uint32_t record_file_capacity(uint32_t rcdlen);
uint8_t *record_file_slot(uint32_t rrn);
int record_file_key_compare(const uint8_t *left, const uint8_t *right);
uint32_t record_file_find_key(const uint8_t *slot, uint32_t except);
void record_file_start(uint32_t rcdlen, uint32_t keylen);
/* Field definitions (O4PF0003, 2026-12-06). */
#define OPEN400I_RECORD_MAX_FIELDS 8U
uint32_t record_file_field_count(void);
void record_file_field(uint32_t index, const char **name, char *type,
                       uint32_t *length, uint32_t *offset);
int record_file_find_field(const char *name, uint32_t name_length);
uint32_t record_file_check_fields(const uint8_t *slot);
/* Dates as YYYY-MM-DD (0001-01-01 to 9999-12-31), counted as days since
 * 0001-01-01 (day 0) in the proleptic Gregorian calendar (2026-12-06). */
int open400i_date_parse(const char *text, int32_t *days);
int open400i_date_format(int32_t days, char out[10]);
int record_file_fields_ok(uint32_t count, const char *names, const char *types,
                          const uint8_t *lengths, uint32_t key_fields);
void record_file_start_fields(uint32_t count, const char *names, const char *types,
                              const uint8_t *lengths, uint32_t key_fields);
int record_file_load_as(uint32_t user_id, const char *name, uint32_t length);
int record_file_save_as(uint32_t user_id, const char *name, uint32_t length);
int record_file_describe_as(uint32_t user_id, const char *name, uint32_t length,
                            uint8_t *out, uint32_t capacity);
int record_file_read_as(uint32_t user_id, const char *name, uint32_t length,
                        uint32_t rrn, char *out, uint32_t capacity);
int record_file_read_key_as(uint32_t user_id, const char *name, uint32_t length,
                            const char *key, uint32_t key_length,
                            char *out, uint32_t capacity);
int record_file_add_as(uint32_t user_id, const char *name, uint32_t length,
                       const char *data, uint32_t data_length);
int record_file_read_next_as(uint32_t user_id, const char *name, uint32_t length,
                             const char *key, uint32_t key_length,
                             char *out, uint32_t capacity);
int record_file_update_as(uint32_t user_id, const char *name, uint32_t length,
                          uint32_t rrn, const char *data, uint32_t data_length);
int record_file_delete_as(uint32_t user_id, const char *name, uint32_t length,
                          uint32_t rrn);
uint32_t data_queue_capacity(uint32_t maxlen);
uint32_t data_queue_maxlen(void);
uint32_t data_queue_count(void);
int data_queue_failed_saving(void);
const char *data_queue_entry(uint32_t index, uint32_t *length);
int data_queue_load_as(uint32_t user_id, const char *name, uint32_t name_length);
int data_queue_create_as(uint32_t user_id, const char *name, uint32_t name_length,
                         uint32_t maxlen);
int data_queue_send_as(uint32_t user_id, const char *name, uint32_t name_length,
                       const char *data, uint32_t length);
int data_queue_receive_as(uint32_t user_id, const char *name, uint32_t name_length,
                          char *out, uint32_t capacity);
int data_queue_clear_as(uint32_t user_id, const char *name, uint32_t name_length);
uint32_t data_queue_keylen(void);
int data_queue_create_keyed_as(uint32_t user_id, const char *name,
                               uint32_t name_length, uint32_t maxlen,
                               uint32_t keylen);
int data_queue_receive_key_as(uint32_t user_id, const char *name,
                              uint32_t name_length, const char *key,
                              uint32_t key_length, uint32_t order,
                              char *out, uint32_t capacity);
int object_store_put_as(uint32_t user_id, const char *name,
                        uint32_t name_length, const void *data,
                        uint32_t data_length);
int object_store_get_as(uint32_t user_id, const char *name,
                        uint32_t name_length, void *data, uint32_t capacity);
int object_store_delete_as(uint32_t user_id, const char *name,
                           uint32_t name_length);
int object_store_set_public_read_as(uint32_t user_id, const char *name,
                                    uint32_t name_length, int enabled);
int object_store_set_group_read_as(uint32_t user_id, const char *name,
                                   uint32_t name_length, int enabled);
int object_store_list_as(uint32_t user_id, void *buffer, uint32_t capacity);
int object_store_set_group_change_as(uint32_t user_id, const char *name,
                                     uint32_t name_length, int enabled);
int object_store_get_authority(const char *name, uint32_t name_length,
                               uint32_t *owner_id, uint32_t *group_id,
                               uint32_t *flags);
int object_store_put(const char *name, uint32_t name_length,
                    const void *data, uint32_t data_length);
int object_store_get(const char *name, uint32_t name_length,
                    void *data, uint32_t capacity);
int object_store_delete(const char *name, uint32_t name_length);
uint32_t object_store_recoveries(void);
int object_store_list(void *buffer, uint32_t capacity);
int profile_store_init(void);
uint32_t profile_store_count(void);
const struct open400i_user_profile *profile_store_get(uint32_t index);
int profile_store_has_password(uint32_t index);
int profile_store_set_password(uint32_t index, const char *password,
                               uint32_t password_length, uint64_t salt_nonce);
int profile_store_recover_admin(void);
void profile_store_set_rules(uint32_t min_length, int need_digit);
void profile_store_set_today(uint32_t yyyymmdd);
#define OPEN400I_PASSWORD_MAX_EXPDAYS 366U
int profile_store_authenticate(uint32_t index, const char *password,
                               uint32_t password_length);
int profile_store_find(const char *name);
int profile_store_find_user(uint32_t user_id);
int profile_store_is_admin(uint32_t user_id);
uint32_t profile_store_next_user_id(void);
int profile_store_create(const char *name, uint32_t group_id, uint32_t flags,
                         const char *password, uint32_t password_length,
                         uint64_t salt_nonce);
int profile_store_delete(uint32_t index);
int profile_store_is_last_admin(uint32_t index);
int profile_store_reset_password(uint32_t index, const char *password,
                                 uint32_t password_length, uint64_t salt_nonce);
int profile_store_set_enabled(uint32_t index, int enabled);
int profile_store_record_signon(uint32_t index, int succeeded);
int object_store_count_owned(uint32_t owner_id);
/* Private authorities (2026-12-06): level 1 *USE, 2 *CHANGE, 0 remove. */
int object_store_set_private(const char *name, uint32_t name_length,
                             uint32_t user_id, uint32_t level);
int object_store_get_private(const char *name, uint32_t name_length, uint32_t index,
                             uint32_t *user_id, uint32_t *level);
int object_store_revoke_user(uint32_t user_id);
uint32_t object_store_private_count(int *damaged);
/* Authorization lists (2026-12-06). */
int object_store_autl_create(const char *name, uint32_t length, uint32_t owner_id);
int object_store_autl_owner(const char *name, uint32_t length, uint32_t *owner_id);
int object_store_autl_delete(const char *name, uint32_t length);
int object_store_autl_set(const char *name, uint32_t length, uint32_t user_id,
                          uint32_t level);
int object_store_autl_get(uint32_t index, const char **name, uint32_t *owner_id,
                          uint32_t *count);
int object_store_autl_entry(uint32_t index, uint32_t entry, uint32_t *user_id,
                            uint32_t *level);
int object_store_autl_index(const char *name, uint32_t length);
int object_store_set_autl(const char *object, uint32_t object_length,
                          const char *list, uint32_t list_length);
int object_store_get_autl(const char *object, uint32_t object_length, const char **list);
uint32_t object_store_autl_count(int *damaged);
int object_store_usage(uint32_t *objects, uint32_t *object_capacity,
                       uint32_t *log_used, uint32_t *log_capacity,
                       uint32_t *bank);
int object_store_put_owned(uint32_t owner_id, const char *name,
                           uint32_t name_length, const void *data,
                           uint32_t data_length);
int object_store_get_owner(const char *name, uint32_t name_length,
                           uint32_t *owner_id);
int object_store_reassign(const char *name, uint32_t name_length,
                          uint32_t new_owner_id, const void *replacement,
                          uint32_t replacement_length);
int user_program_run(const uint8_t *program_image, uint64_t program_size);
int user_program_add_parameter(const char *text, uint32_t length);
void user_program_clear_parameters(void);
int user_program_result(const char **text); /* -1 when none was set */
#define OPEN400I_TIME_LIMIT_DEFAULT 2U
#define OPEN400I_TIME_LIMIT_MAX 3600U
extern uint32_t open400i_user_time_limit_seconds;
/* Set while a queued job submitted with TIMLMT runs; 0 = the system limit. */
extern uint32_t open400i_job_time_limit_seconds;
uint32_t user_program_output(const uint8_t **output);
int user_program_output_truncated(void);
int user_program_set_identity(uint32_t user_id, uint32_t group_id);
extern volatile int open400i_user_exit_status;
extern volatile int open400i_user_exit_valid;
extern volatile int open400i_user_cleanup_ok;
int mmu_enable_bootstrap(void);
int mmu_unmap_user_mappings(void);
int mmu_map_user_range(uintptr_t start, uint64_t length, int readable,
                       int writable, int executable);
int mmu_map_user_page(uintptr_t user_address, uintptr_t physical_address,
                      int executable);
uintptr_t mmu_user_stack_top(void);
void console_write_bytes(const char *bytes, uint64_t length);
extern volatile uint64_t open400i_memory_base;
extern volatile uint64_t open400i_memory_size;
extern volatile uint64_t open400i_hpt_group_mask;
extern uintptr_t open400i_relocation_delta;

#endif
