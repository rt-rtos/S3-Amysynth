#include "dropout_stats.h"

#if CONFIG_AMYSYNTH_DROPOUT_TS
#include "esp_timer.h"
#endif

static volatile uint32_t s_wire_zlp;
static volatile uint32_t s_ring_overrun;
static volatile uint32_t s_render_overrun;

#if CONFIG_AMYSYNTH_DROPOUT_TS
static volatile int64_t s_zlp_times_us[DROPOUT_ZLP_TIMES_KEPT];
static volatile uint32_t s_zlp_times_written;
#endif

void dropout_count_wire_zlp(void)
{
#if CONFIG_AMYSYNTH_DROPOUT_TS
    s_zlp_times_us[s_zlp_times_written % DROPOUT_ZLP_TIMES_KEPT] = esp_timer_get_time();
    s_zlp_times_written = s_zlp_times_written + 1;
#endif
    s_wire_zlp++;
}

void dropout_count_ring_overrun(void)
{
    s_ring_overrun++;
}

void dropout_count_render_overrun(uint32_t missed_blocks)
{
    s_render_overrun += missed_blocks;
}

void dropout_stats_get(dropout_stats_t *out)
{
    if (out == NULL) {
        return;
    }
    out->wire_zlp       = s_wire_zlp;
    out->ring_overrun   = s_ring_overrun;
    out->render_overrun = s_render_overrun;
}

#if CONFIG_AMYSYNTH_DROPOUT_TS
uint32_t dropout_copy_zlp_times(int64_t oldest_first_us[DROPOUT_ZLP_TIMES_KEPT],
                                uint32_t *total_zlps)
{
    uint32_t written_before, written_after, count;
    do {
        written_before = s_zlp_times_written;
        count = written_before < DROPOUT_ZLP_TIMES_KEPT ? written_before : DROPOUT_ZLP_TIMES_KEPT;
        for (uint32_t i = 0; i < count; i++) {
            oldest_first_us[i] =
                s_zlp_times_us[(written_before - count + i) % DROPOUT_ZLP_TIMES_KEPT];
        }
        written_after = s_zlp_times_written;
    } while (written_before != written_after);
    if (total_zlps != NULL) {
        *total_zlps = written_before;
    }
    return count;
}
#endif
