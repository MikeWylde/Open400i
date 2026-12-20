#ifndef OPEN400I_H
#define OPEN400I_H

#include <stdint.h>

#define OPEN400I_NAME       "Open400i"
#define OPEN400I_VERSION    "0.8.6"
/* Shown by SUPPORT (main menu option 9); put the donation page here. */
/* The project's source repository, shown by ABOUT. */
#define OPEN400I_SOURCE_URL "https://github.com/MikeWylde/Open400i"
#define OPEN400I_DONATE_URL "https://revolut.me/mihain2n2"

#define OPEN400I_ARCH       "PPC64"
#define OPEN400I_ENDIAN     "Big Endian"

#define OPEN400I_PLATFORM   "QEMU pseries"
#define OPEN400I_CPU        "POWER8"

#ifndef OPEN400I_RAM_MIB
#define OPEN400I_RAM_MIB    512
#endif

/* Device-tree node unit address; this is not a memory-mapped UART register. */
#define OPEN400I_VTY_REG    0x71000000ULL
/* The printer (2026-12-09): a second virtual terminal, when QEMU has one
 * at this address (-device spapr-vty,chardev=...,reg=0x71000020). */
#define OPEN400I_PRINTER_REG 0x71000020ULL
/*
 * Program files are read into this area before loading (2026-12-07: 32 MiB
 * at 128 MiB; 2 MiB at 32 MiB before). page_alloc never hands it out.
 */
#define OPEN400I_PROGRAM_STAGING 0x08000000ULL
#define OPEN400I_PROGRAM_MAX (32ULL * 1024ULL * 1024ULL)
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
/* Sleeps until the next timer tick, at most max_ticks (2026-12-11). */
void open400i_idle_wait(uint64_t max_ticks);
extern volatile uint64_t open400i_idle_cedes;
/* Device interrupts (2026-12-11): wake the idle wait on input. */
int open400i_interrupts_start(uint32_t set_xive_token, uint32_t int_on_token,
                              const uint32_t *irqs, const uint64_t *units, uint32_t count);
uint64_t open400i_interrupts_taken(void);
uint32_t net_fdt_vio_irq(uintptr_t fdt_address, const char *prefix, uint64_t *unit);
/* Multi-block object-store I/O (2026-12-06): 1 to VSCSI_STORE_MAX_BLOCKS
 * consecutive sectors per call. Since the queued-I/O step one call issues up
 * to 4 disk commands of 8 sectors and has them all in flight at once. */
#define VSCSI_STORE_MAX_BLOCKS 32U
int vscsi_store_read_blocks(uint32_t lba, uint32_t count, void *buffer);
int vscsi_store_write_blocks(uint32_t lba, uint32_t count, const void *buffer);
/* read commands, read sectors, write commands, write sectors, calls that
 * had more than one command in flight, most commands in flight at once,
 * responses that overtook a command sent before them. */
void vscsi_store_counts(uint32_t counts[7]);

/* Networking (kernel/net.c): pSeries virtual LAN and a small IPv4 stack. */
struct net_counts {
    uint32_t frames_in;
    uint32_t frames_out;
    uint32_t arp_replies;
    uint32_t pings_answered;
    uint32_t udp_echoed;
    uint32_t dropped;
};
int net_init(uintptr_t fdt_address);
int net_ready(void);
void net_poll(void);
void net_mac(uint8_t out[6]);
void net_ip(uint8_t out[4]);
void net_counts_get(struct net_counts *out);
int64_t net_ping(const uint8_t ip[4], uint32_t sequence);
void net_close(void);
/* SQL subset (kernel/sql.c). A session is 0 for the console, else the job
 * number of the script job that runs the statement. */
int sql_execute(uint32_t user_id, uint32_t session, const char *text);
void sql_session_end(uint32_t session);
int sql_program_execute(uint32_t user_id, uint32_t session, const char *text,
                        uint32_t length, uint8_t *out, uint32_t capacity);
/* Provided by kernel.c for sql.c. */
void open400i_sql_failure(uint32_t message_id, const char *text);
int open400i_sql_create_file(uint32_t user_id, const char *crtpf_arguments);
int open400i_sql_delete_object(uint32_t user_id, const char *name);
int open400i_sql_create_index(uint32_t user_id, const char *crtlf_arguments);
int net_remote_connected(void);
int net_remote_event(uint8_t peer_ip[4]);
uint32_t net_remote_connections(void);
void net_remote_write(const char *bytes, uint64_t length);
int net_remote_read(uint8_t *byte);
int net_remote_mode(void);
void net_remote_send_raw(const char *bytes, uint64_t length);
int net_remote_recv_raw(uint8_t *byte);
/* The SQL service's TCP connections (port 4400, 2026-12-10). */
#define NET_SERVICE_SLOTS 3U
/* Separate text sessions on TCP port 2424 (2026-12-14): net_service_*
 * slots NET_SERVICE_SLOTS to NET_SERVICE_SLOTS + NET_SESSION_SLOTS - 1. */
#define NET_SESSION_SLOTS 2U
#define NET_SESSION_PORT 2424U
#define NET_CONN_COUNT (1U + NET_SERVICE_SLOTS + NET_SESSION_SLOTS)
int net_service_connected(uint32_t slot);
int net_service_event(uint32_t slot, uint8_t peer_ip[4]);
void net_service_write(uint32_t slot, const char *bytes, uint64_t length);
int net_service_read(uint32_t slot, uint8_t *byte);
uint32_t net_service_pending(uint32_t slot);
void net_service_close(uint32_t slot);
/* 5250 terminal sessions (kernel/tn5250.c, TCP port 5250). */
void tn5250_output(const char *bytes, uint64_t length);
int tn5250_input_char(uint8_t *byte);
int tn5250_hint_masked(int masked);
void tn5250_hide_fields(uint32_t mask);
void tn5250_push_keys(const char *text, uint32_t length);
void tn5250_extra_keys(int on);
void tn5250_prompt_key(int on);
/* Set while a program's SYS_WRITE output is written (kernel/user.c). */
extern int console_from_program;
void tn5250_set_message_light(int on);
int tn5250_read_line(uint32_t row, uint32_t col, uint32_t width, char *text,
                     uint32_t *length);
int tn5250_active(void);
void tn5250_suspend(int on);
int tn5250_wide(void);
int tn5250_wide_blocks(const uint8_t *light, uint32_t size, uint32_t stride,
                       const char *const *texts, uint32_t text_count);
int tn5250_read_fields(const uint32_t *rows, const uint32_t *cols, const uint32_t *widths,
                       char texts[][40], uint32_t *lengths, uint32_t count);
void tn5250_counts(uint32_t *screens, uint32_t *records, const char **type);
void net_remote_close(void);
extern uint64_t open400i_timebase_hz;
/*
 * Largest value the kernel can store under one name: up to eight 16 KiB
 * records written as one group (see object_store.c; 128 KiB since
 * 2026-12-10, 64 KiB from 2026-12-06). MI programs still see
 * OPEN400I_OBJECT_MAX_BYTES.
 */
#define OPEN400I_OBJECT_LARGE_MAX_BYTES 131072U
/*
 * Largest disk the kernel uses (2026-12-07: 256 MiB; 64 MiB on 2026-12-06,
 * 12 MiB before). The program catalog and the object banks keep their places
 * in the first 12 MiB; stream files use the rest, up to the disk's end
 * (kernel/stream_file.c finds whether the disk has 64 or 256 MiB).
 */
#define OPEN400I_DISK_SECTORS 524288U
#define OPEN400I_SMALL_DISK_SECTORS 131072U
#define STREAM_FILE_NAME_BYTES OPEN400I_STREAM_FILE_NAME_BYTES
#define STREAM_FILE_MAX_BYTES OPEN400I_STREAM_FILE_MAX_BYTES
#define STREAM_FILE_MAX_COUNT OPEN400I_STREAM_FILE_MAX_COUNT
#define STREAM_FILE_LIST_ENTRY_BYTES OPEN400I_STREAM_FILE_LIST_ENTRY_BYTES
/* The wall clock as seconds since 1970-01-01 UTC, or -19 without a clock. */
int64_t open400i_clock_unix_seconds(void);
/* One line typed on the console for a program (INPUT system call). */
uint32_t open400i_console_input(char *output, uint32_t capacity);
/* MI call 32: a display file for a program (kernel.c, program_screen). */
int program_screen(uint32_t user_id, const char *name, uint32_t name_length,
                   char *fields, uint32_t length, uint32_t capacity);
int stream_file_init(void);
int stream_file_name_valid(const char *name, uint32_t length);
int stream_file_size(uint32_t user_id, const char *name, uint32_t length);
int stream_file_read(uint32_t user_id, const char *name, uint32_t length,
                     uint32_t offset, void *buffer, uint32_t capacity);
int stream_file_write(uint32_t user_id, const char *name, uint32_t length,
                      const void *data, uint32_t size);
int stream_file_delete(uint32_t user_id, const char *name, uint32_t length);
int stream_file_list(uint32_t user_id, void *buffer, uint32_t capacity);
void stream_file_usage(uint32_t *files, uint32_t *bytes, uint32_t *free_sectors);
int object_store_init(void);
void object_store_set_job_group(uint32_t group_id);
/* The record file loaded by record_file_load_as (kernel/record_file.c). */
struct open400i_record_file {
    uint32_t rcdlen;
    uint32_t slots;
    uint32_t keylen;   /* 0 for an unkeyed (O4PF0001) file */
    uint32_t header;   /* 16 (O4PF0001), 20 (O4PF0002), 24 + 12 x fields (O4PF0003) */
    uint8_t *data;     /* unused (always 0): see record_file_bytes() */
};
extern struct open400i_record_file record_file;
uint32_t record_file_capacity(uint32_t rcdlen);
uint8_t *record_file_slot(uint32_t rrn);
uint8_t *record_file_bytes(void); /* the loaded file: header, slots */
int record_file_key_compare(const uint8_t *left, const uint8_t *right);
uint32_t record_file_find_key(const uint8_t *slot, uint32_t except);
void record_file_start(uint32_t rcdlen, uint32_t keylen);
/* Field definitions (O4PF0003, 2026-12-06). */
#define OPEN400I_RECORD_MAX_FIELDS 8U
/* Keyed and logical files (O4PF0004, O4LF0001; 2026-12-07). */
#define OPEN400I_RECORD_MAX_KEYS 8U
#define OPEN400I_RECORD_MAX_LOGICALS 8U
void record_file_start_keyed(uint32_t count, const char *names, const char *types,
                             const uint8_t *lengths, const uint8_t *codes,
                             uint32_t key_fields, int unique);
void record_file_reparse(void);
int record_file_order_compare(uint32_t left, uint32_t right);
uint32_t record_file_key_of(const uint8_t *slot, uint8_t *key);
uint32_t record_file_field_places(uint32_t index);
void record_file_next_places(const uint8_t *places, uint32_t count);
uint32_t record_file_field_key(uint32_t index);
uint32_t record_file_key_count(void);
int record_file_key_is_unique(void);
int record_file_is_logical(void);
uint32_t record_file_version(void);
const char *record_file_physical(uint32_t *length);
uint32_t record_file_position(uint32_t op, const uint8_t *key, uint32_t parts, uint32_t from);
int record_file_position_as(uint32_t user_id, const char *name, uint32_t length,
                            uint32_t op, uint32_t parts, const char *key, uint32_t key_length,
                            uint32_t from, char *out, uint32_t capacity);
int record_file_create_logical_as(uint32_t user_id, const char *name, uint32_t length,
                                  const char *physical, uint32_t physical_len,
                                  const char *names, const uint8_t *descending,
                                  uint32_t count, int unique, uint32_t *clash);
uint32_t record_file_logical_count(void);
uint32_t record_file_logical(uint32_t index, const char **name, int *unique,
                             const uint8_t **codes);
int record_file_before_delete(const char *name, uint32_t length);
/* Record locks (2026-12-10), on the loaded file; jobs hold them. */
uint32_t record_lock_holder(const char *name, uint32_t length, uint32_t rrn);
uint32_t record_lock_other_holder(const char *name, uint32_t length, uint32_t job);
void record_lock_release(const char *name, uint32_t length, uint32_t rrn, uint32_t job);
int record_lock_take(const char *name, uint32_t length, uint32_t rrn, uint32_t job);
void record_lock_release_job(uint32_t job);
/* The running script job's number, 0 outside a job (kernel.c). */
uint32_t open400i_job_now(void);
uint32_t record_file_field_count(void);
void record_file_field(uint32_t index, const char **name, char *type,
                       uint32_t *length, uint32_t *offset);
int record_file_find_field(const char *name, uint32_t name_length);
uint32_t record_file_check_fields(const uint8_t *slot);
/* Dates as YYYY-MM-DD (0001-01-01 to 9999-12-31), counted as days since
 * 0001-01-01 (day 0) in the proleptic Gregorian calendar (2026-12-06). */
int open400i_date_parse(const char *text, int32_t *days);
int open400i_time_parse(const char *text, int32_t *seconds);
int open400i_time_format(int32_t seconds, char out[8]);
int open400i_date_format(int32_t days, char out[10]);
/* Decimal values for script *DEC LEN(digits places) (2026-12-06; see
 * kernel/decimal.c). */
#define OPEN400I_DECIMAL_MAX_DIGITS 15U
__extension__ typedef unsigned __int128 open400i_u128;
struct open400i_decimal {
    open400i_u128 magnitude;
    uint32_t scale;
    int negative;
};
int open400i_decimal_parse(const char *text, struct open400i_decimal *out);
int open400i_decimal_fit(struct open400i_decimal *value, uint32_t digits, uint32_t scale);
int open400i_decimal_operate(const struct open400i_decimal *a, char op,
                             const struct open400i_decimal *b, uint32_t scale,
                             struct open400i_decimal *result);
uint32_t open400i_decimal_format(const struct open400i_decimal *value, char *out);
int open400i_decimal_compare(const struct open400i_decimal *a, const struct open400i_decimal *b);
/* Timestamps (2026-12-06) as YYYY-MM-DD-HH.MM.SS, counted as seconds since
 * 0001-01-01-00.00.00. */
int open400i_timestamp_parse(const char *text, int64_t *seconds);
int open400i_timestamp_format(int64_t seconds, char out[19]);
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
/* One command's object writes, committed together (2026-12-14). */
void object_store_transaction_begin(void);
int object_store_transaction_end(void);
uint32_t object_store_transactions(void);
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
/* Address spaces (2026-12-14): space k maps the user segment to its own
 * 64 MiB of RAM; space 0 is where programs always ran. */
#define MMU_SPACES 4U
uint32_t mmu_space_count(void);
int mmu_select_space(uint32_t space);
uint32_t mmu_current_space(void);
uintptr_t mmu_user_to_physical(uintptr_t user_address);
/* User contexts (2026-12-14): one per address space; see kernel/user.c. */
void user_context_select(uint32_t context);
uint32_t user_context_current(void);
extern uint64_t open400i_job_slice_ticks;
extern volatile uint64_t open400i_job_slices;
void open400i_job_preempt(void);
void console_write_bytes(const char *bytes, uint64_t length);
extern volatile uint64_t open400i_memory_base;
extern volatile uint64_t open400i_memory_size;
extern volatile uint64_t open400i_hpt_group_mask;
extern uintptr_t open400i_relocation_delta;

#endif
