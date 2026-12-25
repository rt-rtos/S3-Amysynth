#include "core_load.h"

#include "freertos/FreeRTOS.h"
#include "esp_freertos_hooks.h"
#include "esp_timer.h"

#pragma GCC poison uxTaskGetSystemState vTaskList vTaskListTasks
#pragma GCC poison vTaskGetRunTimeStats vTaskGetRunTimeStatistics

#define CORE_MAY_SLEEP true

typedef struct {
    int64_t  time_us;
    uint32_t idle_wakeups[CORE_LOAD_NUM_CORES];
} idle_snapshot_t;

static volatile uint32_t s_idle_wakeups[CORE_LOAD_NUM_CORES];

static volatile uint8_t s_published_busy_pct[CORE_LOAD_NUM_CORES];
static volatile bool    s_published;

static bool idle_hook_core0(void)
{
    s_idle_wakeups[0]++;
    return CORE_MAY_SLEEP;
}

#if CORE_LOAD_NUM_CORES > 1
static bool idle_hook_core1(void)
{
    s_idle_wakeups[1]++;
    return CORE_MAY_SLEEP;
}
#endif

static bool register_idle_hooks(void)
{
    if (esp_register_freertos_idle_hook_for_cpu(idle_hook_core0, 0) != ESP_OK) {
        return false;
    }
#if CORE_LOAD_NUM_CORES > 1
    if (esp_register_freertos_idle_hook_for_cpu(idle_hook_core1, 1) != ESP_OK) {
        esp_deregister_freertos_idle_hook_for_cpu(idle_hook_core0, 0);
        return false;
    }
#endif
    return true;
}

static idle_snapshot_t take_idle_snapshot(void)
{
    idle_snapshot_t snapshot;
    for (int core = 0; core < CORE_LOAD_NUM_CORES; core++) {
        snapshot.idle_wakeups[core] = s_idle_wakeups[core];
    }
    snapshot.time_us = esp_timer_get_time();
    return snapshot;
}

static uint8_t busy_pct_against_highest_wakeup_rate(int core, uint64_t idle_wakeups_per_s)
{
    static uint64_t s_highest_idle_wakeups_per_s[CORE_LOAD_NUM_CORES];

    if (idle_wakeups_per_s > s_highest_idle_wakeups_per_s[core]) {
        s_highest_idle_wakeups_per_s[core] = idle_wakeups_per_s;
    }
    if (s_highest_idle_wakeups_per_s[core] == 0) return 100;
    return (uint8_t)(100u - (idle_wakeups_per_s * 100u) / s_highest_idle_wakeups_per_s[core]);
}

static void publish(const uint8_t busy_pct[CORE_LOAD_NUM_CORES])
{
    for (int core = 0; core < CORE_LOAD_NUM_CORES; core++) {
        s_published_busy_pct[core] = busy_pct[core];
    }
    s_published = true;
}

bool core_load_last_window(uint8_t busy_pct[CORE_LOAD_NUM_CORES])
{
    if (!s_published) return false;
    for (int core = 0; core < CORE_LOAD_NUM_CORES; core++) {
        busy_pct[core] = s_published_busy_pct[core];
    }
    return true;
}

bool core_load_end_window(uint8_t busy_pct[CORE_LOAD_NUM_CORES])
{
    static bool            s_hooks_registered;
    static bool            s_have_previous;
    static idle_snapshot_t s_previous;

    if (!s_hooks_registered) {
        s_hooks_registered = register_idle_hooks();
        if (!s_hooks_registered) return false;
    }

    idle_snapshot_t now = take_idle_snapshot();
    int64_t elapsed_us = now.time_us - s_previous.time_us;
    bool can_measure = s_have_previous && elapsed_us > 0;

    if (can_measure) {
        for (int core = 0; core < CORE_LOAD_NUM_CORES; core++) {
            uint32_t new_wakeups = now.idle_wakeups[core] - s_previous.idle_wakeups[core];
            uint64_t wakeups_per_s = ((uint64_t)new_wakeups * 1000000u) / (uint64_t)elapsed_us;
            busy_pct[core] = busy_pct_against_highest_wakeup_rate(core, wakeups_per_s);
        }
        publish(busy_pct);
    }

    s_previous = now;
    s_have_previous = true;
    return can_measure;
}
