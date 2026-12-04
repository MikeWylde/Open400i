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
#define OPEN400I_MAX_USER_PROFILES 4U

struct open400i_user_profile {
    char name[9];
    uint32_t user_id;
    uint32_t group_id;
    uint8_t password_salt[16];
    uint8_t password_verifier[32];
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
int object_store_init(void);
void object_store_set_job_group(uint32_t group_id);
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
int object_store_put(const char *name, uint32_t name_length,
                    const void *data, uint32_t data_length);
int object_store_get(const char *name, uint32_t name_length,
                    void *data, uint32_t capacity);
int object_store_delete(const char *name, uint32_t name_length);
int object_store_list(void *buffer, uint32_t capacity);
int profile_store_init(void);
uint32_t profile_store_count(void);
const struct open400i_user_profile *profile_store_get(uint32_t index);
int profile_store_has_password(uint32_t index);
int profile_store_set_password(uint32_t index, const char *password,
                               uint32_t password_length, uint64_t salt_nonce);
int profile_store_authenticate(uint32_t index, const char *password,
                               uint32_t password_length);
int user_program_run(const uint8_t *program_image, uint64_t program_size);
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
