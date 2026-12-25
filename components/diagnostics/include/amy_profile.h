#pragma once
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(CONFIG_AMY_PROFILE_COARSE) || defined(CONFIG_AMY_PROFILE_FULL)
#define AMY_PROFILE_ENABLED 1
#else
#define AMY_PROFILE_ENABLED 0
#endif

#if AMY_PROFILE_ENABLED

void amy_profile_log_timer_overhead(void);
void amy_profile_report(void);

#else

static inline void amy_profile_log_timer_overhead(void) {}
static inline void amy_profile_report(void) {}

#endif

#ifdef __cplusplus
}
#endif
