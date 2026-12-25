#pragma once
#include "sdkconfig.h"

#if CONFIG_AMYSYNTH_STATUS_LED

void status_led_start(void);

#else

static inline void status_led_start(void) {}

#endif
