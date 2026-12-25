#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "sdkconfig.h"
#include "priv_i2c_u8g2.h"
#include "display_flush.h"

static const char *TAG = "i2c_u8g2";

#define TRANSFER_BUFFER_BYTES         132
#define FAILED_TRANSFERS_UNTIL_ABSENT 8
#define REPROBE_INTERVAL_MS           5000
#define REPROBE_TIMEOUT_MS            50
#define BOOT_PROBE_TIMEOUT_MS         100
#define PANEL_SETTLE_MS               10
#define GLITCH_FILTER_CLOCK_CYCLES    7
#define I2C_HALF_PERIOD_AT_100KHZ_US  5

static i2c_u8g2_handle_t *s_active_handle = NULL;
static i2c_master_bus_handle_t s_i2c_bus_handle = NULL;
static i2c_master_dev_handle_t s_display_dev_handle = NULL;
static uint32_t s_scl_speed_hz;
static uint16_t s_timeout_ms;
static uint8_t s_device_address;

static uint8_t s_transfer[TRANSFER_BUFFER_BYTES];
static uint8_t s_transfer_len;

static bool s_transfers_enabled = true;
static uint8_t s_consecutive_failures = 0;
static TickType_t s_next_probe_tick = 0;

static bool attach_display_to_bus(void)
{
    const i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = s_device_address,
        .scl_speed_hz = s_scl_speed_hz,
        .scl_wait_us = 0,
        .flags.disable_ack_check = false,
    };

    esp_err_t ret = i2c_master_bus_add_device(s_i2c_bus_handle, &dev_config, &s_display_dev_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add display device to I2C bus (%s)", esp_err_to_name(ret));
        return false;
    }
    if (s_active_handle != NULL) {
        s_active_handle->display_dev_handle = s_display_dev_handle;
    }

    ESP_LOGI(TAG, "I2C master driver initialized successfully");
    return true;
}

static bool append_to_transfer(const uint8_t *bytes, uint8_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (s_transfer_len >= sizeof(s_transfer)) {
            ESP_LOGE(TAG, "U8G2 transfer buffer overflow (%u >= %u)",
                     (unsigned int)s_transfer_len,
                     (unsigned int)sizeof(s_transfer));
            return false;
        }
        s_transfer[s_transfer_len++] = bytes[i];
    }
    return true;
}

static void schedule_next_probe(TickType_t now)
{
    s_next_probe_tick = now + pdMS_TO_TICKS(REPROBE_INTERVAL_MS);
}

static void handle_failed_transfer(void)
{
    if (++s_consecutive_failures >= FAILED_TRANSFERS_UNTIL_ABSENT) {
        s_transfers_enabled = false;
        schedule_next_probe(xTaskGetTickCount());
        ESP_LOGW(TAG, "display unresponsive (%u consecutive failures); "
                      "suspending transfers, retrying every %u ms",
                 (unsigned)s_consecutive_failures, (unsigned)REPROBE_INTERVAL_MS);
    }
    display_flush_invalidate();
}

static bool send_transfer(void)
{
    if (!s_transfers_enabled || s_transfer_len == 0 || s_display_dev_handle == NULL) {
        return true;
    }

    esp_err_t ret = i2c_master_transmit(s_display_dev_handle, s_transfer, s_transfer_len, s_timeout_ms);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2C transfer failed (%s)", esp_err_to_name(ret));
        handle_failed_transfer();
        return false;
    }
    s_consecutive_failures = 0;
    return true;
}

static uint8_t i2c_u8g2_byte_cb(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr)
{
    (void)u8x8;

    switch (msg) {
    case U8X8_MSG_BYTE_INIT:
        return attach_display_to_bus();

    case U8X8_MSG_BYTE_START_TRANSFER:
        s_transfer_len = 0;
        return true;

    case U8X8_MSG_BYTE_SET_DC:
        return true;

    case U8X8_MSG_BYTE_SEND:
        return append_to_transfer(arg_ptr, arg_int);

    case U8X8_MSG_BYTE_END_TRANSFER:
        return send_transfer();

    default:
        return false;
    }
}

static uint8_t i2c_u8g2_gpio_and_delay_cb(u8x8_t *u8x8, uint8_t msg,
                                          uint8_t arg_int, void *arg_ptr)
{
    (void)u8x8;
    (void)arg_ptr;

    switch (msg) {
    case U8X8_MSG_GPIO_AND_DELAY_INIT:
        ESP_LOGI(TAG, "GPIO and delay initialization completed");
        return true;

    case U8X8_MSG_DELAY_MILLI:
        vTaskDelay(pdMS_TO_TICKS(arg_int));
        return true;

    case U8X8_MSG_DELAY_10MICRO:
        esp_rom_delay_us(arg_int * 10);
        return true;

    case U8X8_MSG_DELAY_100NANO:
        __asm__ __volatile__("nop");
        return true;

    case U8X8_MSG_DELAY_I2C: {
        const uint8_t bus_clock_100khz = arg_int;
        if (bus_clock_100khz != 0) {
            esp_rom_delay_us(I2C_HALF_PERIOD_AT_100KHZ_US / bus_clock_100khz);
        }
        return true;
    }

    case U8X8_MSG_GPIO_RESET:
        return true;

    default:
        return false;
    }
}

i2c_u8g2_config_t i2c_u8g2_config_default(void)
{
    i2c_u8g2_config_t config = {
        .i2c_port = (i2c_port_num_t)CONFIG_I2C_U8G2_I2C_PORT,
        .sda_io_num = (gpio_num_t)CONFIG_I2C_U8G2_SDA_GPIO,
        .scl_io_num = (gpio_num_t)CONFIG_I2C_U8G2_SCL_GPIO,
        .scl_speed_hz = CONFIG_I2C_U8G2_FREQ_HZ,
        .timeout_ms = CONFIG_I2C_U8G2_TIMEOUT_MS,
        .device_address = CONFIG_I2C_U8G2_DISPLAY_ADDRESS,
        .enable_internal_pullup = CONFIG_I2C_U8G2_INTERNAL_PULLUP,
        .rotation = U8G2_R0,
        .setup_fn = NULL,
    };
    return config;
}

static esp_err_t create_bus(const i2c_u8g2_config_t *config)
{
    const i2c_master_bus_config_t bus_config = {
        .i2c_port = config->i2c_port,
        .sda_io_num = config->sda_io_num,
        .scl_io_num = config->scl_io_num,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = GLITCH_FILTER_CLOCK_CYCLES,
        .intr_priority = 0,
        .trans_queue_depth = 0,
        .flags.enable_internal_pullup = config->enable_internal_pullup,
    };
    return i2c_new_master_bus(&bus_config, &s_i2c_bus_handle);
}

static bool panel_answers(int timeout_ms)
{
    return i2c_master_probe(s_i2c_bus_handle, s_device_address, timeout_ms) == ESP_OK;
}

static void init_and_wake_panel(u8g2_t *u8g2)
{
    const uint8_t power_save_off = 0;
    u8g2_InitDisplay(u8g2);
    u8g2_SetPowerSave(u8g2, power_save_off);
}

static void show_boot_message(u8g2_t *u8g2)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    u8g2_DrawStr(u8g2, 0, 12, "Init OK");
    u8g2_SendBuffer(u8g2);
    ESP_LOGI(TAG, "Test draw completed");
}

esp_err_t i2c_u8g2_init(i2c_u8g2_handle_t *handle, const i2c_u8g2_config_t *config)
{
    ESP_RETURN_ON_FALSE(handle != NULL, ESP_ERR_INVALID_ARG, TAG, "handle is NULL");
    ESP_RETURN_ON_FALSE(config != NULL, ESP_ERR_INVALID_ARG, TAG, "config is NULL");
    ESP_RETURN_ON_FALSE(config->timeout_ms > 0, ESP_ERR_INVALID_ARG, TAG, "timeout_ms must be > 0");
    ESP_RETURN_ON_FALSE(config->scl_speed_hz > 0, ESP_ERR_INVALID_ARG, TAG, "scl_speed_hz must be > 0");
    ESP_RETURN_ON_FALSE(config->device_address <= 0x7F, ESP_ERR_INVALID_ARG, TAG,
                        "device_address must be 7-bit");

    memset(handle, 0, sizeof(*handle));
    s_timeout_ms = config->timeout_ms;
    s_scl_speed_hz = config->scl_speed_hz;
    s_device_address = config->device_address;

    ESP_RETURN_ON_ERROR(create_bus(config), TAG, "Failed to create I2C master bus");
    handle->i2c_bus_handle = s_i2c_bus_handle;

    vTaskDelay(pdMS_TO_TICKS(PANEL_SETTLE_MS));

    s_transfers_enabled = panel_answers(BOOT_PROBE_TIMEOUT_MS);
    if (!s_transfers_enabled) {
        schedule_next_probe(xTaskGetTickCount());
        ESP_LOGW(TAG, "no display at 0x%02X; rendering to buffer only",
                 (unsigned)s_device_address);
    }

    u8g2_t *u8g2 = &handle->u8g2;
    const u8g2_cb_t *rotation = config->rotation != NULL ? config->rotation : U8G2_R0;
    const i2c_u8g2_setup_fn_t setup_fn =
        config->setup_fn != NULL ? config->setup_fn : u8g2_Setup_ssd1315_i2c_128x64_noname_f;
    setup_fn(u8g2, rotation, i2c_u8g2_byte_cb, i2c_u8g2_gpio_and_delay_cb);
    s_active_handle = handle;

    init_and_wake_panel(u8g2);
    show_boot_message(u8g2);
    display_flush_init();

    handle->initialized = true;
    return ESP_OK;
}

esp_err_t i2c_u8g2_deinit(i2c_u8g2_handle_t *handle)
{
    ESP_RETURN_ON_FALSE(handle != NULL, ESP_ERR_INVALID_ARG, TAG, "handle is NULL");

    if (handle->display_dev_handle != NULL) {
        ESP_RETURN_ON_ERROR(i2c_master_bus_rm_device(handle->display_dev_handle),
                            TAG, "Failed to remove display device");
        handle->display_dev_handle = NULL;
        s_display_dev_handle = NULL;
    }

    if (handle->i2c_bus_handle != NULL) {
        ESP_RETURN_ON_ERROR(i2c_del_master_bus(handle->i2c_bus_handle),
                            TAG, "Failed to delete I2C master bus");
        handle->i2c_bus_handle = NULL;
        s_i2c_bus_handle = NULL;
    }

    if (s_active_handle == handle) {
        s_active_handle = NULL;
    }

    handle->initialized = false;
    return ESP_OK;
}

u8g2_t *i2c_u8g2_get_u8g2(i2c_u8g2_handle_t *handle)
{
    if (handle == NULL || !handle->initialized) {
        return NULL;
    }
    return &handle->u8g2;
}

static bool next_probe_due(TickType_t now)
{
    return (int32_t)(now - s_next_probe_tick) >= 0;
}

bool i2c_u8g2_reattach_if_back(void)
{
    if (s_transfers_enabled || s_active_handle == NULL || s_i2c_bus_handle == NULL) {
        return false;
    }
    const TickType_t now = xTaskGetTickCount();
    if (!next_probe_due(now)) {
        return false;
    }
    schedule_next_probe(now);

    if (!panel_answers(REPROBE_TIMEOUT_MS)) {
        return false;
    }

    s_transfers_enabled = true;
    s_consecutive_failures = 0;
    init_and_wake_panel(&s_active_handle->u8g2);
    const bool lost_during_init = !s_transfers_enabled;
    if (lost_during_init) {
        return false;
    }
    ESP_LOGI(TAG, "display attached at 0x%02X; reinitialized",
             (unsigned)s_device_address);
    return true;
}
