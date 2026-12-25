#include "sdkconfig.h"

#if !CONFIG_RENDER_CLOCK_I2S_ENABLE

#include "render_clock.h"

#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gptimer.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "soc/soc.h"

static const char *TAG = "render_clock";

#define GPTIMER_MIN_PRESCALE 2
#define RENDER_CLOCK_RESOLUTION_HZ (APB_CLK_FREQ / GPTIMER_MIN_PRESCALE)
#define INTR_PRIORITY_AUTO 0
#define NS_PER_S 1000000000ULL

static gptimer_handle_t s_timer = NULL;
static TaskHandle_t s_render_task = NULL;

static bool IRAM_ATTR render_clock_on_alarm(gptimer_handle_t timer,
                                            const gptimer_alarm_event_data_t *edata,
                                            void *user_ctx)
{
    (void)timer;
    (void)edata;
    (void)user_ctx;
    BaseType_t woke_higher_priority_task = pdFALSE;
    vTaskNotifyGiveFromISR(s_render_task, &woke_higher_priority_task);
    return woke_higher_priority_task == pdTRUE;
}

static uint32_t nearest_period_ticks(uint32_t block_frames, uint32_t sample_rate_hz,
                                     uint32_t timer_hz)
{
    const uint64_t frame_ticks = (uint64_t)block_frames * timer_hz;
    return (uint32_t)((frame_ticks + sample_rate_hz / 2) / sample_rate_hz);
}

static esp_err_t start_periodic_alarm(uint32_t period_ticks)
{
    const gptimer_event_callbacks_t callbacks = {
        .on_alarm = render_clock_on_alarm,
    };
    esp_err_t err = gptimer_register_event_callbacks(s_timer, &callbacks, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_register_event_callbacks failed: %s", esp_err_to_name(err));
        return err;
    }

    err = gptimer_enable(s_timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_enable failed: %s", esp_err_to_name(err));
        return err;
    }

    const gptimer_alarm_config_t alarm_config = {
        .alarm_count = period_ticks,
        .reload_count = 0,
        .flags.auto_reload_on_alarm = true,
    };
    err = gptimer_set_alarm_action(s_timer, &alarm_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_set_alarm_action failed: %s", esp_err_to_name(err));
        gptimer_disable(s_timer);
        return err;
    }

    err = gptimer_start(s_timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_start failed: %s", esp_err_to_name(err));
        gptimer_disable(s_timer);
    }
    return err;
}

esp_err_t render_clock_start_for_calling_task(uint32_t block_frames, uint32_t sample_rate_hz)
{
    if (s_timer != NULL) {
        return ESP_OK;
    }

    if (block_frames == 0 || sample_rate_hz == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    s_render_task = xTaskGetCurrentTaskHandle();

    const gptimer_config_t timer_config = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = RENDER_CLOCK_RESOLUTION_HZ,
        .intr_priority = INTR_PRIORITY_AUTO,
    };
    esp_err_t err = gptimer_new_timer(&timer_config, &s_timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_new_timer failed: %s", esp_err_to_name(err));
        s_timer = NULL;
        return err;
    }

    uint32_t granted_resolution_hz = 0;
    err = gptimer_get_resolution(s_timer, &granted_resolution_hz);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_get_resolution failed: %s", esp_err_to_name(err));
        goto delete_timer;
    }
    if (granted_resolution_hz != (uint32_t)RENDER_CLOCK_RESOLUTION_HZ) {
        ESP_LOGW(TAG, "requested %d Hz, granted %" PRIu32 " Hz - deriving the block "
                 "period from the granted rate",
                 (int)RENDER_CLOCK_RESOLUTION_HZ, granted_resolution_hz);
    }

    const uint32_t period_ticks =
        nearest_period_ticks(block_frames, sample_rate_hz, granted_resolution_hz);
    if (period_ticks == 0) {
        ESP_LOGE(TAG, "period_ticks == 0 (resolution %" PRIu32 " Hz too low for %" PRIu32
                 " frames @ %" PRIu32 " Hz)", granted_resolution_hz, block_frames, sample_rate_hz);
        err = ESP_ERR_INVALID_STATE;
        goto delete_timer;
    }

    err = start_periodic_alarm(period_ticks);
    if (err != ESP_OK) {
        goto delete_timer;
    }

    ESP_LOGI(TAG, "render master clock started: %" PRIu32 " ticks @ %" PRIu32 " Hz "
             "(%" PRIu32 " ns block period) on core %d",
             period_ticks, granted_resolution_hz,
             (uint32_t)(((uint64_t)period_ticks * NS_PER_S) / granted_resolution_hz),
             xPortGetCoreID());
    return ESP_OK;

delete_timer:
    gptimer_del_timer(s_timer);
    s_timer = NULL;
    return err;
}

uint32_t render_clock_wait_elapsed_periods(void)
{
    const BaseType_t discard_missed_periods = pdTRUE;
    const uint32_t periods_elapsed = ulTaskNotifyTake(discard_missed_periods, portMAX_DELAY);
    return periods_elapsed;
}

void render_clock_stop(void)
{
    if (s_timer == NULL) {
        return;
    }
    gptimer_stop(s_timer);
    gptimer_disable(s_timer);
    gptimer_del_timer(s_timer);
    s_timer = NULL;
    s_render_task = NULL;
}

#endif
