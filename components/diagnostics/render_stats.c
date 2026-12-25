#include "render_stats.h"

#if CONFIG_AMYSYNTH_RENDER_STATS

#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include "esp_cpu.h"
#include "esp_log.h"
#include "amy.h"

static const char *TAG = "render_stats";

#define CYCLES_PER_US         CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ
#define BLOCK_BUDGET_CYCLES   ((uint32_t)((uint64_t)CYCLES_PER_US \
                                          * 1000000ULL * AMY_BLOCK_SIZE / AMY_SAMPLE_RATE))
#define SPIKE_CYCLES          ((uint32_t)((uint64_t)BLOCK_BUDGET_CYCLES \
                                          * CONFIG_AMYSYNTH_RENDER_STATS_SPIKE_PCT / 100u))

#define HIST_BUCKETS          16u
#define HIST_BUCKET_CYCLES    (BLOCK_BUDGET_CYCLES / HIST_BUCKETS)
#define HIST_COUNT_CHARS_MAX  (sizeof " 4294967295" - 1)

#define COPY_ATTEMPTS         8

#define COMPILER_BARRIER() __asm__ __volatile__("" ::: "memory")

typedef struct {
    volatile uint32_t seqlock;
    uint32_t blocks;
    uint32_t min_cycles;
    uint64_t sum_cycles;
    uint32_t spikes;
    uint32_t over_budget;
    uint32_t hist[HIST_BUCKETS];
    uint32_t worst_cycles;
    uint32_t worst_block_number;
    uint16_t worst_block_queued_deltas;
    uint8_t  worst_block_had_seq_tick;
} render_window_t;
_Static_assert(offsetof(render_window_t, seqlock) == 0, "the reset clears all that follows seqlock");

static render_window_t s_window = { .min_cycles = UINT32_MAX };

static volatile uint32_t s_resets_requested = 0;
static uint32_t s_resets_done = 0;
static uint32_t s_block_start_cycles;

void render_stats_block_begin(void)
{
    if (s_resets_done != s_resets_requested) {
        s_resets_done = s_resets_requested;
        uint32_t odd_while_writing = s_window.seqlock + 1;
        s_window.seqlock = odd_while_writing;
        COMPILER_BARRIER();
        memset((char *)&s_window + sizeof(s_window.seqlock), 0,
               sizeof(s_window) - sizeof(s_window.seqlock));
        s_window.min_cycles = UINT32_MAX;
        COMPILER_BARRIER();
        s_window.seqlock = odd_while_writing + 1;
    }
    s_block_start_cycles = esp_cpu_get_cycle_count();
}

void render_stats_block_end(bool seq_tick_in_block)
{
    uint32_t cycles = esp_cpu_get_cycle_count() - s_block_start_cycles;

    s_window.seqlock++;
    COMPILER_BARRIER();
    s_window.blocks++;
    s_window.sum_cycles += cycles;
    if (cycles < s_window.min_cycles) s_window.min_cycles = cycles;
    uint32_t bucket = cycles / HIST_BUCKET_CYCLES;
    s_window.hist[bucket >= HIST_BUCKETS ? HIST_BUCKETS - 1u : bucket]++;
    if (cycles >= SPIKE_CYCLES) s_window.spikes++;
    if (cycles > BLOCK_BUDGET_CYCLES) s_window.over_budget++;
    if (cycles > s_window.worst_cycles) {
        s_window.worst_cycles = cycles;
        s_window.worst_block_number = amy_global.total_blocks;
        s_window.worst_block_queued_deltas = amy_global.delta_qsize;
        s_window.worst_block_had_seq_tick = seq_tick_in_block ? 1 : 0;
    }
    COMPILER_BARRIER();
    s_window.seqlock++;
}

static void copy_window(render_window_t *copy)
{
    for (int attempt = 0; attempt < COPY_ATTEMPTS; attempt++) {
        uint32_t seqlock_before = s_window.seqlock;
        bool write_in_progress = seqlock_before & 1u;
        if (write_in_progress) continue;
        COMPILER_BARRIER();
        memcpy(copy, (const void *)&s_window, sizeof(*copy));
        COMPILER_BARRIER();
        if (s_window.seqlock == seqlock_before) break;
    }
}

static uint32_t p99_upper_bound_cycles(const render_window_t *window)
{
    uint32_t blocks_at_p99 = window->blocks - window->blocks / 100u;
    uint32_t blocks_so_far = 0;
    uint32_t bucket = 0;
    for (; bucket < HIST_BUCKETS - 1u; bucket++) {
        blocks_so_far += window->hist[bucket];
        if (blocks_so_far >= blocks_at_p99) break;
    }
    return (bucket + 1u) * HIST_BUCKET_CYCLES;
}

static void log_block_times(const render_window_t *window)
{
    uint32_t mean_cycles = (uint32_t)(window->sum_cycles / window->blocks);
    ESP_LOGI(TAG,
             "blk us min/mean/p99/max=%" PRIu32 "/%" PRIu32 "/<=%" PRIu32 "/%" PRIu32
             " budget-peak=%" PRIu32 "%% spikes>=%d%%=%" PRIu32
             " over=%" PRIu32 " n=%" PRIu32,
             window->min_cycles / CYCLES_PER_US, mean_cycles / CYCLES_PER_US,
             p99_upper_bound_cycles(window) / CYCLES_PER_US,
             window->worst_cycles / CYCLES_PER_US,
             (uint32_t)((uint64_t)window->worst_cycles * 100u / BLOCK_BUDGET_CYCLES),
             CONFIG_AMYSYNTH_RENDER_STATS_SPIKE_PCT, window->spikes,
             window->over_budget, window->blocks);
    ESP_LOGI(TAG,
             "worst: blk=%" PRIu32 " qsize=%u tick=%u",
             window->worst_block_number, window->worst_block_queued_deltas,
             window->worst_block_had_seq_tick);
}

static void log_histogram(const render_window_t *window)
{
    char text[HIST_BUCKETS * HIST_COUNT_CHARS_MAX + 1];
    size_t length = 0;
    for (uint32_t i = 0; i < HIST_BUCKETS; i++) {
        length += (size_t)snprintf(text + length, sizeof(text) - length, "%s%" PRIu32,
                                   i ? " " : "", window->hist[i]);
        if (length >= sizeof(text) - 1) break;
    }
    _Static_assert(HIST_BUCKETS == 16u, "the log line below says 6.25% per bucket");
    ESP_LOGI(TAG, "hist(6.25%%/bucket)=[%s]", text);
}

void render_stats_report(void)
{
    render_window_t window = { 0 };
    copy_window(&window);
    if (window.blocks == 0) {
        ESP_LOGI(TAG, "no blocks in window");
        return;
    }
    log_block_times(&window);
    log_histogram(&window);
    s_resets_requested++;
}

#endif
