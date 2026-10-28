/* Control module: reports two encoders and six buttons to the synth as INPUT
 * frames over UART1 and draws the CTX state the synth sends back (protocol
 * in ext_ctrl_proto.h). What a control does is decided on the synth side;
 * the module only reports and shows. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "iot_button.h"
#include "button_gpio.h"
#include "rotary_encoder.h"
#include "priv_i2c_u8g2.h"
#include "u8g2.h"

#include "ext_ctrl_proto.h"

static const char *TAG = "ctrl";

/* Strapping pins 8, 9 and 25 carry only buttons, which idle high. */
#define PIN_UART_TX   10
#define PIN_UART_RX   11
#define PIN_ENC_A_A   0
#define PIN_ENC_A_B   1
#define PIN_ENC_B_A   2
#define PIN_ENC_B_B   3
#define PIN_ENC_A_SW  12
#define PIN_ENC_B_SW  22
#define PIN_BTN_1     24
#define PIN_BTN_2     25
#define PIN_BTN_3     9
#define PIN_BTN_4     8

#define LINK_UART     UART_NUM_1
#define LINK_BAUD     1000000
#define LINK_RX_BUF   1024
#define LINK_TX_BUF   512

#define TICK_MS       20
#define HB_MS         200
#define HELLO_MS      2000
#define LINK_DOWN_MS  1000

#define N_ENC         2
#define N_BTN         6

/* Button index order on the wire (ext_ctrl_proto.h): panel 1-4, then the
 * encoder A and B pushes. */
static const int32_t s_btn_gpio[N_BTN] = {
    PIN_BTN_1, PIN_BTN_2, PIN_BTN_3, PIN_BTN_4, PIN_ENC_A_SW, PIN_ENC_B_SW,
};

typedef struct { uint8_t index; uint8_t down; } btn_msg_t;

static QueueHandle_t      s_btn_queue;
static i2c_u8g2_handle_t  s_panel;
static bool               s_panel_ok;

/* ── Inputs ────────────────────────────────────────────────────────────── */

/* Runs in the button component's timer task. */
static void button_cb(void *handle, void *usr_data)
{
    button_event_t ev = iot_button_get_event((button_handle_t)handle);
    btn_msg_t msg = {
        .index = (uint8_t)(uintptr_t)usr_data,
        .down  = (ev == BUTTON_PRESS_DOWN) ? 1u : 0u,
    };
    (void)xQueueSend(s_btn_queue, &msg, 0);
}

static void buttons_init(void)
{
    const button_config_t btn_cfg = { 0 };   /* default timings */
    for (uint8_t i = 0; i < N_BTN; i++) {
        const button_gpio_config_t gpio_cfg = {
            .gpio_num          = s_btn_gpio[i],
            .active_level      = 0,      /* active low, internal pull-up */
            .enable_power_save = false,
            .disable_pull      = false,
        };
        button_handle_t h = NULL;
        esp_err_t err = iot_button_new_gpio_device(&btn_cfg, &gpio_cfg, &h);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "button %u on GPIO%ld: %s", (unsigned)i,
                     (long)gpio_cfg.gpio_num, esp_err_to_name(err));
            continue;
        }
        iot_button_register_cb(h, BUTTON_PRESS_DOWN, NULL, button_cb, (void *)(uintptr_t)i);
        iot_button_register_cb(h, BUTTON_PRESS_UP, NULL, button_cb, (void *)(uintptr_t)i);
    }
}

typedef struct {
    rotary_encoder_handle_t h;
    int32_t prev;
    int32_t accum;   /* raw ticks not yet a detent */
} enc_state_t;

static void enc_init(enc_state_t *e, int pin_a, int pin_b)
{
    rotary_encoder_config_t cfg = rotary_encoder_default_config(pin_a, pin_b);
    e->h = NULL;
    e->prev = 0;
    e->accum = 0;
    esp_err_t err = rotary_encoder_new_with_config(&cfg, &e->h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "encoder on GPIO%d/%d: %s", pin_a, pin_b, esp_err_to_name(err));
        e->h = NULL;
        return;
    }
    e->prev = rotary_encoder_get_count(e->h);
}

/* Detents since the last call: two raw ticks per detent, the remainder kept. */
static int8_t enc_poll(enc_state_t *e)
{
    if (e->h == NULL) return 0;
    int32_t cur = rotary_encoder_get_count(e->h);
    e->accum += cur - e->prev;
    e->prev = cur;
    int32_t steps = e->accum / 2;
    if (steps > INT8_MAX) steps = INT8_MAX;
    if (steps < -INT8_MAX) steps = -INT8_MAX;
    e->accum -= steps * 2;
    return (int8_t)steps;
}

/* ── Link ──────────────────────────────────────────────────────────────── */

static esp_err_t link_init(void)
{
    const uart_config_t cfg = {
        .baud_rate  = LINK_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_driver_install(LINK_UART, LINK_RX_BUF, LINK_TX_BUF, 0, NULL, 0);
    if (err == ESP_OK) err = uart_param_config(LINK_UART, &cfg);
    if (err == ESP_OK)
        err = uart_set_pin(LINK_UART, PIN_UART_TX, PIN_UART_RX,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err == ESP_OK) err = gpio_pullup_en(PIN_UART_RX);
    return err;
}

/* A full TX buffer drops the frame; HB and INPUT are not retried. */
static void link_send(uint8_t type, const uint8_t *payload, size_t len)
{
    uint8_t frame[EXT_PROTO_FRAME_MAX];
    size_t n = ext_proto_encode(type, payload, len, frame, sizeof(frame));
    size_t room = 0;
    if (n == 0 || uart_get_tx_buffer_free_size(LINK_UART, &room) != ESP_OK || room < n)
        return;
    (void)uart_write_bytes(LINK_UART, frame, n);
}

static void send_hello(void)
{
    const ext_hello_t h = {
        .proto_ver = EXT_PROTO_VERSION, .n_enc = N_ENC, .n_btn = N_BTN,
        .n_sel = 0, .n_pot = 0,
    };
    uint8_t p[8];
    link_send(EXT_MSG_HELLO, p, ext_proto_pack_hello(&h, p, sizeof(p)));
}

/* ── Screen ────────────────────────────────────────────────────────────── */

#define CELL_W     32
#define CELL_TOP   32
#define LABEL_Y    41   /* three 10 px lines per cell: label, text, text2 */
#define TEXT_Y     51
#define TEXT2_Y    61

static void draw_centred(u8g2_t *u, int y, const char *s)
{
    int w = u8g2_GetStrWidth(u, s);
    u8g2_DrawStr(u, (128 - w) / 2, y, s);
}

static void draw(const ext_ctx_t *ctx, bool link_up)
{
    i2c_u8g2_service();
    u8g2_t *u = i2c_u8g2_get_u8g2(&s_panel);
    u8g2_ClearBuffer(u);
    u8g2_SetFont(u, u8g2_font_6x10_tf);
    u8g2_SetFontMode(u, 1);
    u8g2_SetDrawColor(u, 1);

    if (!link_up) {
        draw_centred(u, 36, "NO LINK");
        u8g2_SendBuffer(u);
        return;
    }

    char head[24];
    snprintf(head, sizeof(head), "%s %s", ctx->view, ctx->target);
    u8g2_DrawStr(u, 0, 10, head);

    if (ctx->n_slots == 0) {
        draw_centred(u, 50, "no slots");
        u8g2_SendBuffer(u);
        return;
    }

    for (uint8_t s = 0; s < ctx->n_slots && s < EXT_SLOT_MAX; s++) {
        const ext_ctx_slot_t *sl = &ctx->slots[s];
        int x = s * CELL_W;
        bool sel = (ctx->selected == (int8_t)s);
        u8g2_SetClipWindow(u, x, CELL_TOP, x + CELL_W, 64);
        if (sel) {
            u8g2_DrawBox(u, x, CELL_TOP, CELL_W, 64 - CELL_TOP);
            u8g2_SetDrawColor(u, 0);
        }
        if (sl->flags & EXT_SLOT_HAS) {
            u8g2_DrawStr(u, x + 2, LABEL_Y, sl->label);
            u8g2_DrawStr(u, x + 2, TEXT_Y, sl->text);
            if (sl->flags & EXT_SLOT_HAS2) u8g2_DrawStr(u, x + 2, TEXT2_Y, sl->text2);
        }
        u8g2_SetDrawColor(u, 1);
        u8g2_SetMaxClipWindow(u);
    }
    u8g2_SendBuffer(u);
}

/* ── Task ──────────────────────────────────────────────────────────────── */

static void ctrl_task(void *arg)
{
    (void)arg;
    static ext_proto_decoder_t dec;
    static uint8_t payload[EXT_PROTO_PAYLOAD_MAX];
    static ext_ctx_t ctx;
    static enc_state_t enc[N_ENC];
    uint8_t rx[64];
    bool link_up = false;
    bool dirty = true;
    uint16_t hb_seq = 0;

    ext_proto_decoder_init(&dec);
    enc_init(&enc[0], PIN_ENC_A_A, PIN_ENC_A_B);
    enc_init(&enc[1], PIN_ENC_B_A, PIN_ENC_B_B);

    send_hello();
    TickType_t last_ctx   = xTaskGetTickCount();
    TickType_t last_hb    = last_ctx;
    TickType_t last_hello = last_ctx;

    for (;;) {
        int n = uart_read_bytes(LINK_UART, rx, sizeof(rx), pdMS_TO_TICKS(TICK_MS));
        for (int i = 0; i < n; i++) {
            uint8_t type;
            size_t len;
            if (!ext_proto_decoder_feed(&dec, rx[i], &type, payload, &len)) continue;
            if (type != EXT_MSG_CTX || !ext_proto_unpack_ctx(payload, len, &ctx)) continue;
            last_ctx = xTaskGetTickCount();
            if (!link_up) {
                link_up = true;
                ESP_LOGI(TAG, "link up");
            }
            dirty = true;
        }

        ext_input_t in = { .count = 0 };
        for (uint8_t e = 0; e < N_ENC; e++) {
            int8_t steps = enc_poll(&enc[e]);
            if (steps != 0)
                in.items[in.count++] = (ext_input_item_t){ EXT_IN_ENC, e, steps };
        }
        btn_msg_t msg;
        while (in.count < EXT_INPUT_MAX && xQueueReceive(s_btn_queue, &msg, 0) == pdTRUE)
            in.items[in.count++] = (ext_input_item_t){ EXT_IN_BTN, msg.index, (int8_t)msg.down };
        if (in.count > 0) {
            uint8_t p[EXT_PROTO_PAYLOAD_MAX];
            link_send(EXT_MSG_INPUT, p, ext_proto_pack_input(&in, p, sizeof(p)));
        }

        TickType_t now = xTaskGetTickCount();
        if (now - last_hb >= pdMS_TO_TICKS(HB_MS)) {
            last_hb = now;
            const ext_hb_t hb = { .seq = hb_seq++ };
            uint8_t p[4];
            link_send(EXT_MSG_HB, p, ext_proto_pack_hb(&hb, p, sizeof(p)));
        }
        if (now - last_hello >= pdMS_TO_TICKS(HELLO_MS)) {
            last_hello = now;
            send_hello();
        }
        if (link_up && now - last_ctx > pdMS_TO_TICKS(LINK_DOWN_MS)) {
            link_up = false;
            dirty = true;
            ESP_LOGI(TAG, "link down");
        }

        if (dirty && s_panel_ok) {
            draw(&ctx, link_up);
            dirty = false;
        }
    }
}

void app_main(void)
{
    s_btn_queue = xQueueCreate(16, sizeof(btn_msg_t));
    if (s_btn_queue == NULL) {
        ESP_LOGE(TAG, "button queue: no memory");
        return;
    }
    buttons_init();

    esp_err_t err = link_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART1 setup failed: %s", esp_err_to_name(err));
        return;
    }

    i2c_u8g2_config_t cfg = i2c_u8g2_config_default();
    err = i2c_u8g2_init(&s_panel, &cfg);
    s_panel_ok = (err == ESP_OK);
    if (!s_panel_ok) ESP_LOGE(TAG, "panel init failed: %s", esp_err_to_name(err));

    xTaskCreate(ctrl_task, "ctrl", 4096, NULL, 5, NULL);
}
