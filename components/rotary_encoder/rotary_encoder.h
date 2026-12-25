#pragma once

#include "driver/gpio.h"
#include "esp_err.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROTARY_ENCODER_DEFAULT_RESET_AT_HIGH  1000
#define ROTARY_ENCODER_DEFAULT_RESET_AT_LOW  -1000
#define ROTARY_ENCODER_DEFAULT_GLITCH_NS      10000

typedef struct rotary_encoder_s *rotary_encoder_handle_t;

typedef struct {
    gpio_num_t pin_a;
    gpio_num_t pin_b;
    int32_t resets_to_zero_at_high;
    int32_t resets_to_zero_at_low;
    uint32_t glitch_filter_ns;
} rotary_encoder_config_t;

rotary_encoder_config_t rotary_encoder_default_config(gpio_num_t pin_a, gpio_num_t pin_b);

esp_err_t rotary_encoder_new_with_config(const rotary_encoder_config_t *config, rotary_encoder_handle_t *out_handle);

esp_err_t rotary_encoder_new(gpio_num_t pin_a, gpio_num_t pin_b, rotary_encoder_handle_t *out_handle);

int32_t rotary_encoder_get_count(rotary_encoder_handle_t handle);

esp_err_t rotary_encoder_reset(rotary_encoder_handle_t handle);

esp_err_t rotary_encoder_delete(rotary_encoder_handle_t handle);

#ifdef __cplusplus
}
#endif
