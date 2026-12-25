#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "u8g2.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*i2c_u8g2_setup_fn_t)(u8g2_t *u8g2,
                                    const u8g2_cb_t *rotation,
                                    u8x8_msg_cb byte_cb,
                                    u8x8_msg_cb gpio_and_delay_cb);

typedef struct {
    i2c_port_num_t i2c_port;
    gpio_num_t sda_io_num;
    gpio_num_t scl_io_num;
    uint32_t scl_speed_hz;
    uint16_t timeout_ms;
    uint8_t device_address;
    bool enable_internal_pullup;
    const u8g2_cb_t *rotation;
    i2c_u8g2_setup_fn_t setup_fn;
} i2c_u8g2_config_t;

typedef struct {
    u8g2_t u8g2;
    i2c_master_bus_handle_t i2c_bus_handle;
    i2c_master_dev_handle_t display_dev_handle;
    bool initialized;
} i2c_u8g2_handle_t;

i2c_u8g2_config_t i2c_u8g2_config_default(void);
esp_err_t i2c_u8g2_init(i2c_u8g2_handle_t *handle, const i2c_u8g2_config_t *config);
esp_err_t i2c_u8g2_deinit(i2c_u8g2_handle_t *handle);
u8g2_t *i2c_u8g2_get_u8g2(i2c_u8g2_handle_t *handle);

/* Only from the task that calls display_flush(): both fill the same transfer buffer. */
bool i2c_u8g2_reattach_if_back(void);

#ifdef __cplusplus
}
#endif
