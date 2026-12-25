#include <stdbool.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"

#include "ext_ctrl.h"
#include "ext_ctrl_proto.h"
#include "ui_ext_ctrl.h"

static const char *TAG = "ext_ctrl";

#define EXT_CTRL_UART             UART_NUM_1
#define EXT_CTRL_BAUD             1000000
#define EXT_CTRL_RX_BUFFER_BYTES  1024
#define EXT_CTRL_TX_BUFFER_BYTES  512
#define EXT_CTRL_TX_GPIO          13
#define EXT_CTRL_RX_GPIO          14

#define STACK_BYTES_TO_CALL_SYNTH_UI  8192
#define EXT_CTRL_TASK_PRIORITY    5
#define EXT_CTRL_TASK_CORE        0

#define READ_CHUNK_BYTES          64
#define READ_TIMEOUT_MS           50
#define UI_TICK_PERIOD_MS         50

static bool       s_started = false;
static bool       s_module_said_hello = false;

static ext_proto_decoder_t s_decoder;
static TickType_t s_last_frame_tick;

static uint8_t    s_sent_screen[EXT_PROTO_PAYLOAD_MAX];
static size_t     s_sent_screen_len;
static TickType_t s_screen_sent_tick;
static TickType_t s_last_ui_tick;

static void accept_hello(const ext_hello_t *hello)
{
    if (s_module_said_hello) return;
    s_module_said_hello = true;
    ESP_LOGI(TAG, "module attached: proto %u, %u enc, %u btn, %u sel, %u pot",
             (unsigned)hello->proto_version, (unsigned)hello->encoder_count,
             (unsigned)hello->button_count, (unsigned)hello->selector_count,
             (unsigned)hello->pot_count);
}

static void forget_module(void)
{
    s_module_said_hello = false;
    s_sent_screen_len = 0;
    ui_ext_ctrl_reset();
    ESP_LOGI(TAG, "module detached");
}

static void handle_frame(uint8_t type, const uint8_t *payload, size_t len)
{
    ext_hello_t hello;
    ext_input_t input;
    switch (type) {
        case EXT_MSG_HELLO:
            if (ext_proto_unpack_hello(payload, len, &hello)) accept_hello(&hello);
            break;
        case EXT_MSG_INPUT:
            if (ext_proto_unpack_input(payload, len, &input)) ui_ext_ctrl_input(&input);
            break;
        case EXT_MSG_HEARTBEAT:
            break;
    }
}

static void receive_frames(void)
{
    static uint8_t payload[EXT_PROTO_PAYLOAD_MAX];
    uint8_t received[READ_CHUNK_BYTES];
    int received_len = uart_read_bytes(EXT_CTRL_UART, received, sizeof(received),
                                       pdMS_TO_TICKS(READ_TIMEOUT_MS));
    for (int i = 0; i < received_len; i++) {
        uint8_t type;
        size_t payload_len;
        if (ext_proto_decoder_feed(&s_decoder, received[i], &type, payload, &payload_len)) {
            s_last_frame_tick = xTaskGetTickCount();
            handle_frame(type, payload, payload_len);
        }
    }
}

static bool send_frame_or_drop(uint8_t type, const uint8_t *payload, size_t payload_len)
{
    static uint8_t frame[EXT_PROTO_FRAME_MAX];
    size_t frame_len = ext_proto_encode(type, payload, payload_len, frame, sizeof(frame));
    if (frame_len == 0) return false;
    size_t tx_free = 0;
    if (uart_get_tx_buffer_free_size(EXT_CTRL_UART, &tx_free) != ESP_OK || tx_free < frame_len)
        return false;
    return uart_write_bytes(EXT_CTRL_UART, frame, frame_len) == (int)frame_len;
}

static bool ui_tick_due(TickType_t now)
{
    if (now - s_last_ui_tick < pdMS_TO_TICKS(UI_TICK_PERIOD_MS)) return false;
    s_last_ui_tick = now;
    return true;
}

static void send_screen_if_changed_or_keepalive_due(TickType_t now)
{
    static uint8_t payload[EXT_PROTO_PAYLOAD_MAX];
    ext_screen_t screen;
    ui_ext_ctrl_render(&screen);
    size_t len = ext_proto_pack_screen(&screen, payload, sizeof(payload));
    if (len == 0) return;

    bool changed = len != s_sent_screen_len || memcmp(payload, s_sent_screen, len) != 0;
    bool keepalive_due = now - s_screen_sent_tick >= pdMS_TO_TICKS(EXT_PROTO_SCREEN_KEEPALIVE_MS);
    if (!changed && !keepalive_due) return;

    if (send_frame_or_drop(EXT_MSG_SCREEN, payload, len)) {
        memcpy(s_sent_screen, payload, len);
        s_sent_screen_len = len;
        s_screen_sent_tick = now;
    }
}

static void ext_ctrl_task(void *arg)
{
    (void)arg;
    ext_proto_decoder_init(&s_decoder);
    for (;;) {
        receive_frames();
        TickType_t now = xTaskGetTickCount();
        bool module_silent = now - s_last_frame_tick > pdMS_TO_TICKS(EXT_PROTO_PEER_SILENCE_MAX_MS);
        if (s_module_said_hello && module_silent) forget_module();
        if (s_module_said_hello && ui_tick_due(now)) {
            ui_ext_ctrl_tick();
            send_screen_if_changed_or_keepalive_due(now);
        }
    }
}

static esp_err_t hold_rx_idle_while_unplugged(void)
{
    return gpio_pullup_en(EXT_CTRL_RX_GPIO);
}

static esp_err_t configure_uart(void)
{
    const uart_config_t config = {
        .baud_rate  = EXT_CTRL_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_driver_install(EXT_CTRL_UART, EXT_CTRL_RX_BUFFER_BYTES,
                                        EXT_CTRL_TX_BUFFER_BYTES, 0, NULL, 0);
    if (err == ESP_OK) err = uart_param_config(EXT_CTRL_UART, &config);
    if (err == ESP_OK)
        err = uart_set_pin(EXT_CTRL_UART, EXT_CTRL_TX_GPIO, EXT_CTRL_RX_GPIO,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err == ESP_OK) err = hold_rx_idle_while_unplugged();
    return err;
}

esp_err_t ext_ctrl_init(void)
{
    if (s_started) return ESP_ERR_INVALID_STATE;

    esp_err_t err = configure_uart();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "UART1 setup failed: %s", esp_err_to_name(err));
        if (uart_is_driver_installed(EXT_CTRL_UART)) uart_driver_delete(EXT_CTRL_UART);
        return err;
    }

    if (xTaskCreatePinnedToCore(ext_ctrl_task, "ext_ctrl",
                                STACK_BYTES_TO_CALL_SYNTH_UI, NULL,
                                EXT_CTRL_TASK_PRIORITY, NULL, EXT_CTRL_TASK_CORE) != pdPASS) {
        ESP_LOGW(TAG, "task create failed");
        uart_driver_delete(EXT_CTRL_UART);
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    return ESP_OK;
}
