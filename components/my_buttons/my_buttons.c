/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "my_buttons.h"
#include "iot_button.h"
#include "button_gpio.h"
#include "esp_log.h"

#ifndef CONFIG_AMYSYNTH_INPUT_DIAGNOSTICS
#define CONFIG_AMYSYNTH_INPUT_DIAGNOSTICS 0
#endif

static const char *TAG = "my_buttons";

#define PRESSED_LEVEL        0
#define LIBRARY_DEFAULT_TIME 0

static const int32_t s_button_gpios[MY_BUTTON_COUNT] = {
    [MY_BUTTON_SHOULDER] = 15,
    [MY_BUTTON_1]        = 18,
    [MY_BUTTON_2]        = 8,
    [MY_BUTTON_3]        = 42,
    [MY_BUTTON_ENCODER]  = 16,
    [MY_BUTTON_0]        = 17,
    [MY_BUTTON_SHIFT]    = 47,
};

static const button_event_t s_reported_events[] = {
    BUTTON_PRESS_DOWN,
    BUTTON_PRESS_UP,
    BUTTON_SINGLE_CLICK,
    BUTTON_DOUBLE_CLICK,
    BUTTON_LONG_PRESS_START,
};

static button_handle_t s_button_handles[MY_BUTTON_COUNT] = {NULL};
static my_button_event_cb_t s_user_cb = NULL;
static void *s_user_data = NULL;

static void forward_event(void *button_handle, void *button_id_arg)
{
    if (s_user_cb == NULL) {
        return;
    }

    my_button_id_t button_id = (my_button_id_t)(uintptr_t)button_id_arg;
    button_event_t event = iot_button_get_event(button_handle);

#if CONFIG_AMYSYNTH_INPUT_DIAGNOSTICS
    ESP_LOGI(TAG, "Button %d: %s", button_id, iot_button_get_event_str(event));
#endif
    s_user_cb(button_id, event, s_user_data);
}

esp_err_t my_buttons_init(void)
{
    const button_config_t timing_cfg = {
        .long_press_time = LIBRARY_DEFAULT_TIME,
        .short_press_time = LIBRARY_DEFAULT_TIME,
    };

    for (int i = 0; i < MY_BUTTON_COUNT; i++) {
        const button_gpio_config_t gpio_cfg = {
            .gpio_num = s_button_gpios[i],
            .active_level = PRESSED_LEVEL,
            .enable_power_save = false,
            .disable_pull = false,
        };

        esp_err_t ret = iot_button_new_gpio_device(&timing_cfg, &gpio_cfg, &s_button_handles[i]);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to create button %d on GPIO%ld: %s",
                     i, gpio_cfg.gpio_num, esp_err_to_name(ret));
            my_buttons_deinit();
            return ret;
        }

        for (size_t e = 0; e < sizeof(s_reported_events) / sizeof(s_reported_events[0]); e++) {
            iot_button_register_cb(s_button_handles[i], s_reported_events[e], NULL,
                                   forward_event, (void *)(uintptr_t)i);
        }

        ESP_LOGI(TAG, "Button %d initialized on GPIO%ld (active low, pull-up)",
                 i, gpio_cfg.gpio_num);
    }

    ESP_LOGI(TAG, "All %d buttons initialized", MY_BUTTON_COUNT);
    return ESP_OK;
}

esp_err_t my_buttons_set_event_cb(my_button_event_cb_t cb, void *user_data)
{
    s_user_cb = cb;
    s_user_data = user_data;
    return ESP_OK;
}

esp_err_t my_buttons_deinit(void)
{
    for (int i = 0; i < MY_BUTTON_COUNT; i++) {
        if (s_button_handles[i] != NULL) {
            iot_button_delete(s_button_handles[i]);
            s_button_handles[i] = NULL;
        }
    }
    s_user_cb = NULL;
    s_user_data = NULL;
    return ESP_OK;
}
