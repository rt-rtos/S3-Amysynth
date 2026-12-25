#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_partition.h"

#ifdef __cplusplus
extern "C" {
#endif

void drum_cache_init(const esp_partition_t *samples_partition);
bool drum_cache_available(void);

void drum_cache_load_used_release_unused_presets(void);
void drum_cache_unload_released_presets(void);
void drum_cache_count_down_unloads_after_amy_update(void);

#ifdef __cplusplus
}
#endif
