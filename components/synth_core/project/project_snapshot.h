#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PROJECT_SNAPSHOT_MAX_LEN (64 * 1024)

size_t project_snapshot_encode(uint8_t *buf, size_t cap);

bool project_snapshot_save(uint8_t slot, const char *name);

bool project_snapshot_load(uint8_t slot);

bool project_snapshot_load_buffer(const uint8_t *payload, size_t len, const char *name_for_log);

bool project_snapshot_restore_bounced_sources(const uint8_t *payload, size_t len);

typedef enum {
    PROJECT_SECT_GLOBAL = 0, PROJECT_SECT_LAYER, PROJECT_SECT_ARP, PROJECT_SECT_DROP,
    PROJECT_SECT_DRONE, PROJECT_SECT_PROGRESSION, PROJECT_SECT_CHORDS,
    PROJECT_SECT_CLIP, PROJECT_SECT_MIXER, PROJECT_SECT_PROGRESSION_GENERATOR, PROJECT_SECT_CUSTOM_WAVETABLE,
    PROJECT_SECT_CUSTOM_FM, PROJECT_SECT_BUS_DYNAMICS, PROJECT_SECT_LIVE,
    PROJECT_SECT_COUNT
} project_sect_t;

uint16_t project_snapshot_skipped_sections_mask(void);

bool project_snapshot_skipped_versions(project_sect_t section, uint8_t *file_version,
                                       uint8_t *build_version);

const char *project_snapshot_sect_name(project_sect_t section);

#if CONFIG_SYNTH_PROJECT_SELFTEST
void project_snapshot_selftest(void);
#endif

#ifdef __cplusplus
}
#endif
