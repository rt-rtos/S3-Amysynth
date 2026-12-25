#pragma once

#include "sdkconfig.h"

#define OUTPUT_WD_CALLER_POLL_PERIOD_MS 50
#define OUTPUT_WD_CLIPPING_PEAK 29400

typedef enum {
    OUTPUT_WD_OK = 0,
    OUTPUT_WD_LOUD,
    OUTPUT_WD_CLIPPING,
} output_wd_state_t;

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_OUTPUT_WATCHDOG
void output_wd_poll(void);
output_wd_state_t output_wd_state(void);
#else
static inline void output_wd_poll(void) {}
static inline output_wd_state_t output_wd_state(void) { return OUTPUT_WD_OK; }
#endif

#ifdef __cplusplus
}
#endif
