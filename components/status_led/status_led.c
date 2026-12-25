#include "status_led.h"

#if CONFIG_AMYSYNTH_STATUS_LED

#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "led_strip.h"
#include "core_load.h"

static const char *TAG = "status_led";

#define STATUS_LED_TICK_MS           100
#define STATUS_LED_RENDER_CORE       1
#define STATUS_LED_TASK_CORE         0
#define STATUS_LED_TASK_PRIORITY     2
#define STATUS_LED_TASK_STACK_BYTES  3072
#define STATUS_LED_RMT_HZ            (10 * 1000 * 1000)

#define ALLOC_FAILURE_BLINKS         3
#define ALLOC_FAILURE_BLINK_TICKS    (2 * ALLOC_FAILURE_BLINKS)

_Static_assert(CORE_LOAD_NUM_CORES > STATUS_LED_RENDER_CORE,
               "render core index out of range");
_Static_assert(STATUS_LED_TASK_CORE != STATUS_LED_RENDER_CORE,
               "the LED task must stay off the render core");

typedef struct {
    uint8_t r, g, b;
} rgb_t;

typedef enum {
    LOAD_BAND_GREEN = 0,
    LOAD_BAND_YELLOW,
    LOAD_BAND_ORANGE,
    LOAD_BAND_RED,
    LOAD_BAND_COUNT
} load_band_t;

static const rgb_t s_band_color[LOAD_BAND_COUNT] = {
    [LOAD_BAND_GREEN]  = {0, 130, 0},
    [LOAD_BAND_YELLOW] = {86, 86, 0},
    [LOAD_BAND_ORANGE] = {171, 43, 0},
    [LOAD_BAND_RED]    = {255, 0, 0},
};
static const uint8_t s_band_enter_pct[LOAD_BAND_COUNT] = {
    [LOAD_BAND_GREEN]  = 0,
    [LOAD_BAND_YELLOW] = 50,
    [LOAD_BAND_ORANGE] = 75,
    [LOAD_BAND_RED]    = 90,
};
#define LOAD_BAND_HYSTERESIS_PCT 5

static const rgb_t s_alloc_failure_magenta = {186, 0, 186};
static const rgb_t s_off = {0, 0, 0};

static led_strip_handle_t s_strip;
static atomic_bool s_alloc_failed;

static bool same_color(rgb_t a, rgb_t b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

static void show_color(rgb_t color)
{
    static rgb_t s_shown = {0, 0, 0};
    static bool s_shown_valid;
    if (s_shown_valid && same_color(color, s_shown)) {
        return;
    }
    const uint32_t brightness = CONFIG_AMYSYNTH_STATUS_LED_BRIGHTNESS;
    esp_err_t err = led_strip_set_pixel(s_strip, 0,
                                        (color.r * brightness) / 255,
                                        (color.g * brightness) / 255,
                                        (color.b * brightness) / 255);
    if (err == ESP_OK) {
        err = led_strip_refresh(s_strip);
    }
    if (err == ESP_OK) {
        s_shown = color;
        s_shown_valid = true;
    }
}

static unsigned load_band_with_hysteresis(unsigned band, uint8_t load_pct)
{
    while (band + 1 < LOAD_BAND_COUNT && load_pct >= s_band_enter_pct[band + 1]) {
        band++;
    }
    while (band > 0 && load_pct + LOAD_BAND_HYSTERESIS_PCT < s_band_enter_pct[band]) {
        band--;
    }
    return band;
}

static void status_led_task(void *arg)
{
    (void)arg;
    const uint32_t ticks_per_load_sample =
        CONFIG_AMYSYNTH_STATUS_LED_PERIOD_MS / STATUS_LED_TICK_MS;
    unsigned band = LOAD_BAND_GREEN;
    unsigned blink_ticks_left = 0;
    uint32_t ticks_since_load_sample = 0;

    TickType_t last_wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(STATUS_LED_TICK_MS));

        if (atomic_exchange(&s_alloc_failed, false)) {
            blink_ticks_left = ALLOC_FAILURE_BLINK_TICKS;
        }

        if (blink_ticks_left > 0) {
            bool lit = blink_ticks_left & 1;
            show_color(lit ? s_alloc_failure_magenta : s_off);
            blink_ticks_left--;
            continue;
        }

        if (++ticks_since_load_sample >= ticks_per_load_sample) {
            ticks_since_load_sample = 0;
            uint8_t busy_pct[CORE_LOAD_NUM_CORES];
            if (core_load_end_window(busy_pct)) {
                band = load_band_with_hysteresis(band, busy_pct[STATUS_LED_RENDER_CORE]);
            }
        }
        show_color(s_band_color[band]);
    }
}

#if CONFIG_AMYSYNTH_STATUS_LED_ALLOC_BLINK
static void alloc_failed_hook_may_run_in_render_task(size_t size, uint32_t caps, const char *function_name)
{
    (void)size;
    (void)caps;
    (void)function_name;
    atomic_store(&s_alloc_failed, true);
}
#endif

static esp_err_t create_led_strip_with_interrupt_on_calling_core(void)
{
    led_strip_config_t strip_config = {
        .strip_gpio_num = CONFIG_AMYSYNTH_STATUS_LED_GPIO,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    led_strip_rmt_config_t rmt_config = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = STATUS_LED_RMT_HZ,
        .flags.with_dma = false,
    };
    return led_strip_new_rmt_device(&strip_config, &rmt_config, &s_strip);
}

void status_led_start(void)
{
    esp_err_t err = create_led_strip_with_interrupt_on_calling_core();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "LED driver init failed (%s); status LED disabled",
                 esp_err_to_name(err));
        s_strip = NULL;
        return;
    }
    led_strip_clear(s_strip);

    BaseType_t ok = xTaskCreatePinnedToCore(status_led_task, "status_led",
                                            STATUS_LED_TASK_STACK_BYTES, NULL,
                                            STATUS_LED_TASK_PRIORITY, NULL,
                                            STATUS_LED_TASK_CORE);
    if (ok != pdPASS) {
        ESP_LOGW(TAG, "task create failed; status LED disabled");
        led_strip_del(s_strip);
        s_strip = NULL;
        return;
    }

#if CONFIG_AMYSYNTH_STATUS_LED_ALLOC_BLINK
    heap_caps_register_failed_alloc_callback(alloc_failed_hook_may_run_in_render_task);
#endif
}

#endif
