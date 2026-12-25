#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t render_clock_start_for_calling_task(uint32_t block_frames, uint32_t sample_rate_hz);

uint32_t render_clock_wait_elapsed_periods(void);

void render_clock_stop(void);

#ifdef __cplusplus
}
#endif
