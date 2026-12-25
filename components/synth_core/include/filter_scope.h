#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_FILTER_SCOPE

#define FILTER_SCOPE_MAX_OSCS 16

void filter_scope_arm(const uint16_t *oscs, uint8_t count);

void filter_scope_disarm(void);

void filter_scope_measure_after_amy_update(void);

bool filter_scope_take_cutoff_range(float *min_cutoff_logfreq, float *max_cutoff_logfreq);

#endif

#ifdef __cplusplus
}
#endif
