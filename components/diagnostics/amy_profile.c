#include "amy_profile.h"

#if AMY_PROFILE_ENABLED

#include <stdint.h>
#include "amy.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "amy_profile";

#define CALIBRATION_READS             20000
#define COARSE_PROFILE_TAGS           4
#define TIMER_READS_PER_TAG           2
#define COARSE_TIMER_READS_PER_BLOCK  (COARSE_PROFILE_TAGS * TIMER_READS_PER_TAG)

void amy_profile_log_timer_overhead(void)
{
    volatile int64_t sink = 0;
    int64_t start_us = esp_timer_get_time();
    for (int i = 0; i < CALIBRATION_READS; ++i) sink ^= esp_timer_get_time();
    int64_t end_us = esp_timer_get_time();
    (void)sink;
    double ns_per_read = ((double)(end_us - start_us) * 1000.0) / (double)CALIBRATION_READS;
    double coarse_us_per_block = (ns_per_read * COARSE_TIMER_READS_PER_BLOCK) / 1000.0;
    const uint32_t block_us = (uint32_t)(((uint64_t)AMY_BLOCK_SIZE * 1000000ULL)
                                         / (uint64_t)AMY_SAMPLE_RATE);
    ESP_LOGW(TAG,
        "[amy-profile] esp_timer_get_time ~%.1f ns/read | coarse overhead ~%.2f us/block "
        "(~%.3f%% of %u us budget) | full overhead = 2*sum(tag.calls)/block * read_cost",
        ns_per_read, coarse_us_per_block,
        (coarse_us_per_block / (double)block_us) * 100.0, block_us);
}

void amy_profile_report(void)
{
    amy_profiles_print();
}

#endif
