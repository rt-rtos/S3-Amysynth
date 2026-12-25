#include "rtos_stats.h"

#if CONFIG_AMYSYNTH_RTOS_STATS

#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_log.h"

#if !CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER
#error "core load compares task run times with esp_timer microseconds"
#endif

static const char *TAG = "rtos_stats";

#define IDLE_TASK_NAME_PREFIX "IDLE"
#define NOT_AN_IDLE_TASK      (-1)

static UBaseType_t snapshot_tasks_with_interrupts_masked(TaskStatus_t *tasks, UBaseType_t capacity,
                                                         uint32_t *total_run_time_us)
{
    // ast-grep-ignore: periodic-critical-section
    return uxTaskGetSystemState(tasks, capacity, total_run_time_us);
}

static void log_task_table(const TaskStatus_t *tasks, UBaseType_t num_tasks,
                           uint32_t total_run_time_us)
{
    ESP_LOGI(TAG, "RTOS tasks: name             core prio stack_hwm cpu%%(cumulative)");
    for (UBaseType_t i = 0; i < num_tasks; i++) {
        const TaskStatus_t *task = &tasks[i];
        uint32_t cpu_pct = (uint32_t)(((uint64_t)task->ulRunTimeCounter * 100ULL)
                                      / total_run_time_us);
        ESP_LOGI(TAG, "  %-16s %4d %4u %9u %3u%%",
                 task->pcTaskName,
                 (int)task->xCoreID,
                 (unsigned)task->uxCurrentPriority,
                 (unsigned)task->usStackHighWaterMark,
                 (unsigned)cpu_pct);
    }
}

static int core_of_idle_task(const char *task_name)
{
    const size_t prefix_length = strlen(IDLE_TASK_NAME_PREFIX);
    if (strncmp(task_name, IDLE_TASK_NAME_PREFIX, prefix_length) != 0) return NOT_AN_IDLE_TASK;
    int core = task_name[prefix_length] - '0';
    return core >= 0 && core < portNUM_PROCESSORS ? core : NOT_AN_IDLE_TASK;
}

static uint32_t pct_capped_at_100(uint64_t part, uint64_t whole)
{
    uint32_t pct = (uint32_t)((part * 100ULL) / whole);
    return pct > 100 ? 100 : pct;
}

static void log_core_load_since_last_report(const TaskStatus_t *tasks, UBaseType_t num_tasks)
{
    static uint64_t s_previous_time_us = 0;
    static configRUN_TIME_COUNTER_TYPE s_previous_idle_us[portNUM_PROCESSORS] = {0};

    configRUN_TIME_COUNTER_TYPE idle_us[portNUM_PROCESSORS] = {0};
    for (UBaseType_t i = 0; i < num_tasks; i++) {
        int core = core_of_idle_task(tasks[i].pcTaskName);
        if (core != NOT_AN_IDLE_TASK) idle_us[core] = tasks[i].ulRunTimeCounter;
    }

    uint64_t after_snapshot_us = (uint64_t)esp_timer_get_time();
    uint64_t interval_us = after_snapshot_us - s_previous_time_us;
    bool have_previous = s_previous_time_us != 0;
    for (int core = 0; core < portNUM_PROCESSORS; core++) {
        if (have_previous && interval_us > 0) {
            uint64_t new_idle_us = (uint64_t)idle_us[core] - s_previous_idle_us[core];
            uint32_t idle_pct = pct_capped_at_100(new_idle_us, interval_us);
            ESP_LOGI(TAG, "core %d load: busy=%u%% idle=%u%% (interval %u ms)",
                     core, (unsigned)(100 - idle_pct), (unsigned)idle_pct,
                     (unsigned)(interval_us / 1000ULL));
        } else {
            ESP_LOGI(TAG, "core %d load: (baseline captured)", core);
        }
        s_previous_idle_us[core] = idle_us[core];
    }
    s_previous_time_us = after_snapshot_us;
}

static void log_heap(void)
{
    ESP_LOGI(TAG,
             "heap: free=%u min_free=%u | internal free=%u largest=%u | psram free=%u largest=%u",
             (unsigned)esp_get_free_heap_size(),
             (unsigned)esp_get_minimum_free_heap_size(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

void rtos_stats_report(void)
{
    UBaseType_t num_tasks = uxTaskGetNumberOfTasks();
    TaskStatus_t *tasks = malloc(num_tasks * sizeof(TaskStatus_t));
    if (tasks == NULL) {
        ESP_LOGW(TAG, "rtos stats: malloc(%u tasks) failed", (unsigned)num_tasks);
        return;
    }

    uint32_t total_run_time_us = 0;
    num_tasks = snapshot_tasks_with_interrupts_masked(tasks, num_tasks, &total_run_time_us);
    if (num_tasks == 0 || total_run_time_us == 0) {
        ESP_LOGW(TAG, "rtos stats: snapshot unavailable");
        free(tasks);
        return;
    }

    log_task_table(tasks, num_tasks, total_run_time_us);
    log_core_load_since_last_report(tasks, num_tasks);
    free(tasks);
    log_heap();
}

#endif
