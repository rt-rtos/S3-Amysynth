#pragma once

#include <stdint.h>
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t wire_zlp;
    uint32_t ring_overrun;
    uint32_t render_overrun;
} dropout_stats_t;

void dropout_count_wire_zlp(void);
void dropout_count_ring_overrun(void);
void dropout_count_render_overrun(uint32_t missed_blocks);

void dropout_stats_get(dropout_stats_t *out);

#if CONFIG_AMYSYNTH_DROPOUT_TS
#define DROPOUT_ZLP_TIMES_KEPT 128
uint32_t dropout_copy_zlp_times(int64_t oldest_first_us[DROPOUT_ZLP_TIMES_KEPT],
                                uint32_t *total_zlps);
#endif

#ifdef __cplusplus
}
#endif
