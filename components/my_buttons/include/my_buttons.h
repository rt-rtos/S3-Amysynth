/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_err.h"
#include <stdint.h>
#include "iot_button.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MY_BUTTON_SHOULDER,
    MY_BUTTON_1,
    MY_BUTTON_2,
    MY_BUTTON_3,
    MY_BUTTON_ENCODER,
    MY_BUTTON_0,
    MY_BUTTON_SHIFT,
    MY_BUTTON_COUNT
} my_button_id_t;

typedef void (*my_button_event_cb_t)(my_button_id_t button_id, button_event_t event, void *user_data);

esp_err_t my_buttons_init(void);

esp_err_t my_buttons_set_event_cb(my_button_event_cb_t cb, void *user_data);

esp_err_t my_buttons_deinit(void);

#ifdef __cplusplus
}
#endif
