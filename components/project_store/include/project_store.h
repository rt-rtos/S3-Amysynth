#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROJECT_NAME_BYTES   16
#define PROJECT_MAGIC        0x50594D41u
#define PROJECT_FMT_VERSION  1
#define PROJECT_HEADER_BYTES 32

#define PROJECT_NAME_CHARS "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -"
#define PROJECT_NAME_CORRUPT "<corrupt>"

typedef struct {
    bool     used;
    char     name[PROJECT_NAME_BYTES];
    uint32_t size_bytes;
    uint16_t fmt_version;
} project_slot_info_t;

bool project_store_slot_info(uint8_t slot, project_slot_info_t *info);

bool project_store_write(uint8_t slot, const char *name,
                         const uint8_t *payload, size_t payload_len);

bool project_store_read_payload(uint8_t slot, uint8_t **malloced_payload, size_t *payload_len,
                                char name_out[PROJECT_NAME_BYTES]);

bool project_store_read_image(uint8_t slot, uint8_t **malloced_image, size_t *image_len,
                              char name_out[PROJECT_NAME_BYTES]);

bool project_store_check_image(const uint8_t *image, size_t image_len,
                               const uint8_t **payload_in_image, size_t *payload_len,
                               char name_out[PROJECT_NAME_BYTES]);

bool project_store_delete(uint8_t slot);

bool project_store_rename(uint8_t slot, const char *new_name);

void project_store_cleanup_tmp(void);

void project_store_name_from_filename(const char *path, char name_out[PROJECT_NAME_BYTES]);

#if CONFIG_SYNTH_PROJECT_SELFTEST
void project_store_selftest(void);
#endif

#ifdef __cplusplus
}
#endif
