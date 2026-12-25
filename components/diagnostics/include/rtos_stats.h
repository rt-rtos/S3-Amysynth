#pragma once
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_AMYSYNTH_RTOS_STATS
void rtos_stats_report(void);
#else
static inline void rtos_stats_report(void) {}
#endif

#ifdef __cplusplus
}
#endif
