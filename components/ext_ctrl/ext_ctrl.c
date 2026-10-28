/* External control module link: the UART1 driver and the task that decodes
 * the module's frames, tracks presence and sends CTX (contract in
 * include/ext_ctrl.h). */

#include <stdbool.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"

#include "ext_ctrl.h"
#include "ext_ctrl_proto.h"
#include "ui_ext_scheme.h"

static const char *TAG = "ext_ctrl";

#define EXT_CTRL_UART        UART_NUM_1
#define EXT_CTRL_BAUD        1000000
#define EXT_CTRL_RX_BUF      1024
#define EXT_CTRL_TX_BUF      512
/* To be confirmed against the board's PCM5102 wiring: the firmware claims no
 * pin for the DAC yet, so nothing here guards a collision. */
#define EXT_CTRL_TX_GPIO     13
#define EXT_CTRL_RX_GPIO     14
/* 8192 like encoder_task: both call into synth_ui on this stack. */
#define EXT_CTRL_TASK_STACK  8192
#define EXT_CTRL_TASK_PRIO   5

#define EXT_CTRL_READ_MAX    64
#define EXT_CTRL_READ_MS     50
#define EXT_CTRL_ABSENT_MS   1000
#define EXT_CTRL_CTX_MS      50
#define EXT_CTRL_RESEND_MS   500

static bool        s_started = false;
static bool        s_present = false;
static ext_hello_t s_hello;

bool ext_ctrl_present(void)
{
    return s_present;
}

static void mark_present(void)
{
    if (s_present) return;
    s_present = true;
    ESP_LOGI(TAG, "module attached: proto %u, %u enc, %u btn, %u sel, %u pot",
             (unsigned)s_hello.proto_ver, (unsigned)s_hello.n_enc,
             (unsigned)s_hello.n_btn, (unsigned)s_hello.n_sel,
             (unsigned)s_hello.n_pot);
}

static void handle_frame(uint8_t type, const uint8_t *payload, size_t len)
{
    switch (type) {
    case EXT_MSG_HELLO: {
        ext_hello_t h;
        if (ext_proto_unpack_hello(payload, len, &h)) {
            s_hello = h;
            mark_present();
        }
        break;
    }
    case EXT_MSG_HB:
        /* Only keeps last_rx fresh (done for every valid frame above);
         * presence starts with HELLO so the attach log has the inventory. */
        break;
    case EXT_MSG_INPUT: {
        ext_input_t in;
        if (ext_proto_unpack_input(payload, len, &in)) ui_ext_scheme_input(&in);
        break;
    }
    default:
        break;
    }
}

/* A full TX buffer drops the frame instead of blocking; the caller keeps
 * its last-sent state, so the next tick sends again. */
static bool send_frame(uint8_t type, const uint8_t *payload, size_t len)
{
    static uint8_t frame[EXT_PROTO_FRAME_MAX];
    size_t n = ext_proto_encode(type, payload, len, frame, sizeof(frame));
    if (n == 0) return false;
    size_t room = 0;
    if (uart_get_tx_buffer_free_size(EXT_CTRL_UART, &room) != ESP_OK || room < n)
        return false;
    return uart_write_bytes(EXT_CTRL_UART, frame, n) == (int)n;
}

static void ext_ctrl_task(void *arg)
{
    (void)arg;
    static ext_proto_decoder_t dec;
    static uint8_t payload[EXT_PROTO_PAYLOAD_MAX];
    static uint8_t ctx_buf[EXT_PROTO_PAYLOAD_MAX];
    static uint8_t ctx_sent[EXT_PROTO_PAYLOAD_MAX];
    static size_t  ctx_sent_len = 0;
    uint8_t rx[EXT_CTRL_READ_MAX];
    TickType_t last_rx = 0;
    TickType_t last_ctx_tick = 0;
    TickType_t last_send = 0;

    ext_proto_decoder_init(&dec);
    for (;;) {
        int n = uart_read_bytes(EXT_CTRL_UART, rx, sizeof(rx),
                                pdMS_TO_TICKS(EXT_CTRL_READ_MS));
        for (int i = 0; i < n; i++) {
            uint8_t type;
            size_t len;
            if (ext_proto_decoder_feed(&dec, rx[i], &type, payload, &len)) {
                last_rx = xTaskGetTickCount();
                handle_frame(type, payload, len);
            }
        }

        TickType_t now = xTaskGetTickCount();
        if (s_present && now - last_rx > pdMS_TO_TICKS(EXT_CTRL_ABSENT_MS)) {
            s_present = false;
            ctx_sent_len = 0;
            ui_ext_scheme_reset();
            ESP_LOGI(TAG, "module detached");
        }
        if (!s_present || now - last_ctx_tick < pdMS_TO_TICKS(EXT_CTRL_CTX_MS))
            continue;
        last_ctx_tick = now;

        ext_ctx_t ctx;
        ui_ext_scheme_ctx(&ctx);
        size_t len = ext_proto_pack_ctx(&ctx, ctx_buf, sizeof(ctx_buf));
        if (len == 0) continue;
        bool changed = len != ctx_sent_len || memcmp(ctx_buf, ctx_sent, len) != 0;
        if (!changed && now - last_send < pdMS_TO_TICKS(EXT_CTRL_RESEND_MS))
            continue;
        if (send_frame(EXT_MSG_CTX, ctx_buf, len)) {
            memcpy(ctx_sent, ctx_buf, len);
            ctx_sent_len = len;
            last_send = now;
        }
    }
}

esp_err_t ext_ctrl_init(void)
{
    if (s_started) return ESP_ERR_INVALID_STATE;

    const uart_config_t cfg = {
        .baud_rate  = EXT_CTRL_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_driver_install(EXT_CTRL_UART, EXT_CTRL_RX_BUF,
                                        EXT_CTRL_TX_BUF, 0, NULL, 0);
    if (err == ESP_OK) err = uart_param_config(EXT_CTRL_UART, &cfg);
    if (err == ESP_OK)
        err = uart_set_pin(EXT_CTRL_UART, EXT_CTRL_TX_GPIO, EXT_CTRL_RX_GPIO,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    /* An unplugged module leaves RX floating; the pull-up holds it idle. */
    if (err == ESP_OK) err = gpio_pullup_en(EXT_CTRL_RX_GPIO);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "UART1 setup failed: %s", esp_err_to_name(err));
        if (uart_is_driver_installed(EXT_CTRL_UART)) uart_driver_delete(EXT_CTRL_UART);
        return err;
    }

    if (xTaskCreatePinnedToCore(ext_ctrl_task, "ext_ctrl",
                                EXT_CTRL_TASK_STACK, NULL,
                                EXT_CTRL_TASK_PRIO, NULL, 0) != pdPASS) {
        ESP_LOGW(TAG, "task create failed");
        uart_driver_delete(EXT_CTRL_UART);
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    return ESP_OK;
}
