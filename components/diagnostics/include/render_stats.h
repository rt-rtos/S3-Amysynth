#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "sdkconfig.h"

#if CONFIG_AMYSYNTH_RENDER_STATS

void render_stats_block_begin(void);
void render_stats_block_end(bool seq_tick_in_block);
void render_stats_report(void);

#else

static inline void render_stats_block_begin(void) {}
static inline void render_stats_block_end(bool seq_tick_in_block)
{
    (void)seq_tick_in_block;
}
static inline void render_stats_report(void) {}

#endif
