#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "iot_button.h"
#include "button_gpio.h"
#include "rotary_encoder.h"
#include "priv_i2c_u8g2.h"
#include "display_ctrl.h"
#include "u8g2.h"

#include "ext_ctrl_proto.h"

static const char *TAG = "ctrl";

#define PIN_NOT_WIRED         (-1)

#define LINK_UART             UART_NUM_1
#define LINK_RX_BUFFER_BYTES  1024
#define LINK_TX_BUFFER_BYTES  512
#define LINK_READ_CHUNK_BYTES 64

#define SCAN_PERIOD_MS        20
#define HELLO_PERIOD_MS       2000

#define BUTTON_QUEUE_DEPTH    16
#define CTRL_TASK_STACK_BYTES 4096
#define CTRL_TASK_PRIORITY    5

#ifdef CONFIG_CTRL_BTN_ACTIVE_HIGH
#define BUTTON_PRESSED_LEVEL 1
#else
#define BUTTON_PRESSED_LEVEL 0
#endif
#ifdef CONFIG_CTRL_ENC_A_INVERT
#define ENCODER_A_INVERTED true
#else
#define ENCODER_A_INVERTED false
#endif
#ifdef CONFIG_CTRL_ENC_B_INVERT
#define ENCODER_B_INVERTED true
#else
#define ENCODER_B_INVERTED false
#endif

typedef struct { int pin_a, pin_b; bool inverted; } encoder_wiring_t;

static const encoder_wiring_t s_encoder_wiring[EXT_ENCODER_COUNT] = {
    [EXT_ENCODER_A] = { CONFIG_CTRL_ENC_A_GPIO_A, CONFIG_CTRL_ENC_A_GPIO_B, ENCODER_A_INVERTED },
    [EXT_ENCODER_B] = { CONFIG_CTRL_ENC_B_GPIO_A, CONFIG_CTRL_ENC_B_GPIO_B, ENCODER_B_INVERTED },
};

static const int32_t s_button_gpios[EXT_BUTTON_COUNT] = {
    [EXT_BUTTON_1]         = CONFIG_CTRL_BTN1_GPIO,
    [EXT_BUTTON_2]         = CONFIG_CTRL_BTN2_GPIO,
    [EXT_BUTTON_3]         = CONFIG_CTRL_BTN3_GPIO,
    [EXT_BUTTON_4]         = CONFIG_CTRL_BTN4_GPIO,
    [EXT_BUTTON_ENCODER_A] = CONFIG_CTRL_ENC_A_SW_GPIO,
    [EXT_BUTTON_ENCODER_B] = CONFIG_CTRL_ENC_B_SW_GPIO,
};

typedef struct { uint8_t button; bool pressed; } button_edge_t;

typedef struct {
    rotary_encoder_handle_t handle;
    bool    inverted;
    int32_t last_count;
    int32_t undelivered_counts;
    int32_t detents_since_boot;
} encoder_t;

static QueueHandle_t       s_button_edges;
static encoder_t           s_encoders[EXT_ENCODER_COUNT];

static bool                s_uart_ok;
static ext_proto_decoder_t s_decoder;
static uint16_t            s_heartbeat_sequence;
static TickType_t          s_last_heartbeat_tick;
static TickType_t          s_last_hello_tick;

static ext_screen_t        s_synth_screen;
static bool                s_synth_heard;
static TickType_t          s_last_screen_tick;

static i2c_u8g2_handle_t   s_panel;
static bool                s_panel_bus_ok;
static bool                s_redraw_needed = true;
static char                s_recent_inputs[CTRL_RECENT_INPUT_LINES][CTRL_RECENT_INPUT_LEN];

static void log_pin_map(void)
{
    static const struct { const char *signal; int pin; } map[] = {
        { "UART TX",       CONFIG_CTRL_UART_TX_GPIO },
        { "UART RX",       CONFIG_CTRL_UART_RX_GPIO },
        { "I2C SDA",       CONFIG_I2C_U8G2_SDA_GPIO },
        { "I2C SCL",       CONFIG_I2C_U8G2_SCL_GPIO },
        { "enc A phase A", CONFIG_CTRL_ENC_A_GPIO_A },
        { "enc A phase B", CONFIG_CTRL_ENC_A_GPIO_B },
        { "enc A push",    CONFIG_CTRL_ENC_A_SW_GPIO },
        { "enc B phase A", CONFIG_CTRL_ENC_B_GPIO_A },
        { "enc B phase B", CONFIG_CTRL_ENC_B_GPIO_B },
        { "enc B push",    CONFIG_CTRL_ENC_B_SW_GPIO },
        { "button 1",      CONFIG_CTRL_BTN1_GPIO },
        { "button 2",      CONFIG_CTRL_BTN2_GPIO },
        { "button 3",      CONFIG_CTRL_BTN3_GPIO },
        { "button 4",      CONFIG_CTRL_BTN4_GPIO },
    };
    const size_t count = sizeof(map) / sizeof(map[0]);
    for (size_t i = 0; i < count; i++) {
        if (map[i].pin == PIN_NOT_WIRED) ESP_LOGI(TAG, "%-13s not wired", map[i].signal);
        else                             ESP_LOGI(TAG, "%-13s GPIO%d", map[i].signal, map[i].pin);
    }
    for (size_t i = 0; i < count; i++) {
        if (map[i].pin == PIN_NOT_WIRED) continue;
        for (size_t j = i + 1; j < count; j++) {
            if (map[j].pin == map[i].pin)
                ESP_LOGE(TAG, "GPIO%d is both %s and %s", map[i].pin, map[i].signal, map[j].signal);
        }
    }
}

static void queue_button_edge(void *button_handle, void *button_index)
{
    button_event_t event = iot_button_get_event((button_handle_t)button_handle);
    const button_edge_t edge = {
        .button  = (uint8_t)(uintptr_t)button_index,
        .pressed = event == BUTTON_PRESS_DOWN,
    };
    (void)xQueueSend(s_button_edges, &edge, 0);
}

static void buttons_init(void)
{
    const button_config_t default_timing = { 0 };
    for (uint8_t i = 0; i < EXT_BUTTON_COUNT; i++) {
        if (s_button_gpios[i] == PIN_NOT_WIRED) continue;
        const button_gpio_config_t gpio_cfg = {
            .gpio_num          = s_button_gpios[i],
            .active_level      = BUTTON_PRESSED_LEVEL,
            .enable_power_save = false,
            .disable_pull      = false,
        };
        button_handle_t button = NULL;
        esp_err_t err = iot_button_new_gpio_device(&default_timing, &gpio_cfg, &button);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "button %u on GPIO%ld: %s", (unsigned)i,
                     (long)gpio_cfg.gpio_num, esp_err_to_name(err));
            continue;
        }
        iot_button_register_cb(button, BUTTON_PRESS_DOWN, NULL, queue_button_edge, (void *)(uintptr_t)i);
        iot_button_register_cb(button, BUTTON_PRESS_UP, NULL, queue_button_edge, (void *)(uintptr_t)i);
    }
}

static void encoder_init(encoder_t *encoder, const encoder_wiring_t *wiring)
{
    memset(encoder, 0, sizeof(*encoder));
    encoder->inverted = wiring->inverted;
    if (wiring->pin_a == PIN_NOT_WIRED || wiring->pin_b == PIN_NOT_WIRED) return;
    const rotary_encoder_config_t config = rotary_encoder_default_config(wiring->pin_a, wiring->pin_b);
    esp_err_t err = rotary_encoder_new_with_config(&config, &encoder->handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "encoder on GPIO%d/%d: %s", wiring->pin_a, wiring->pin_b, esp_err_to_name(err));
        encoder->handle = NULL;
        return;
    }
    encoder->last_count = rotary_encoder_get_count(encoder->handle);
}

static int8_t encoder_take_detents(encoder_t *encoder)
{
    if (encoder->handle == NULL) return 0;
    int32_t count = rotary_encoder_get_count(encoder->handle);
    encoder->undelivered_counts += count - encoder->last_count;
    encoder->last_count = count;

    int32_t detents = encoder->undelivered_counts / CONFIG_CTRL_ENC_TICKS_PER_DETENT;
    if (detents > INT8_MAX) detents = INT8_MAX;
    if (detents < -INT8_MAX) detents = -INT8_MAX;
    encoder->undelivered_counts -= detents * CONFIG_CTRL_ENC_TICKS_PER_DETENT;

    if (encoder->inverted) detents = -detents;
    encoder->detents_since_boot += detents;
    return (int8_t)detents;
}

static esp_err_t hold_rx_idle_while_unplugged(void)
{
    return gpio_pullup_en(CONFIG_CTRL_UART_RX_GPIO);
}

static esp_err_t link_init(void)
{
    if (CONFIG_CTRL_UART_TX_GPIO == PIN_NOT_WIRED || CONFIG_CTRL_UART_RX_GPIO == PIN_NOT_WIRED)
        return ESP_ERR_INVALID_ARG;
    const uart_config_t config = {
        .baud_rate  = CONFIG_CTRL_UART_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_driver_install(LINK_UART, LINK_RX_BUFFER_BYTES, LINK_TX_BUFFER_BYTES, 0, NULL, 0);
    if (err == ESP_OK) err = uart_param_config(LINK_UART, &config);
    if (err == ESP_OK)
        err = uart_set_pin(LINK_UART, CONFIG_CTRL_UART_TX_GPIO, CONFIG_CTRL_UART_RX_GPIO,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err == ESP_OK) err = hold_rx_idle_while_unplugged();
    return err;
}

static void send_frame_or_drop(uint8_t type, const uint8_t *payload, size_t payload_len)
{
    if (!s_uart_ok) return;
    uint8_t frame[EXT_PROTO_FRAME_MAX];
    size_t frame_len = ext_proto_encode(type, payload, payload_len, frame, sizeof(frame));
    if (frame_len == 0) return;
    size_t tx_free = 0;
    if (uart_get_tx_buffer_free_size(LINK_UART, &tx_free) != ESP_OK || tx_free < frame_len) return;
    (void)uart_write_bytes(LINK_UART, frame, frame_len);
}

static void send_hello(void)
{
    const ext_hello_t hello = {
        .proto_version  = EXT_PROTO_VERSION,
        .encoder_count  = EXT_ENCODER_COUNT,
        .button_count   = EXT_BUTTON_COUNT,
        .selector_count = 0,
        .pot_count      = 0,
    };
    uint8_t payload[EXT_PROTO_HELLO_BYTES];
    send_frame_or_drop(EXT_MSG_HELLO, payload, ext_proto_pack_hello(&hello, payload, sizeof(payload)));
}

static void send_heartbeat(void)
{
    const ext_heartbeat_t heartbeat = { .sequence = s_heartbeat_sequence++ };
    uint8_t payload[EXT_PROTO_HEARTBEAT_BYTES];
    send_frame_or_drop(EXT_MSG_HEARTBEAT, payload,
                       ext_proto_pack_heartbeat(&heartbeat, payload, sizeof(payload)));
}

static void send_input(const ext_input_t *input)
{
    uint8_t payload[EXT_PROTO_PAYLOAD_MAX];
    send_frame_or_drop(EXT_MSG_INPUT, payload, ext_proto_pack_input(input, payload, sizeof(payload)));
}

static void remember_input(const ext_input_item_t *item)
{
    memmove(&s_recent_inputs[1], &s_recent_inputs[0], sizeof(s_recent_inputs) - sizeof(s_recent_inputs[0]));
    char *newest = s_recent_inputs[0];
    const char *edge = item->value ? "down" : "up";
    if (item->kind == EXT_INPUT_ENCODER_DETENTS)
        snprintf(newest, CTRL_RECENT_INPUT_LEN, "ENC %c %+d", 'A' + item->index, item->value);
    else if (item->index < EXT_BUTTON_ENCODER_A)
        snprintf(newest, CTRL_RECENT_INPUT_LEN, "BTN %u %s", item->index + 1u, edge);
    else
        snprintf(newest, CTRL_RECENT_INPUT_LEN, "ENC %c push %s", 'A' + (item->index - EXT_BUTTON_ENCODER_A), edge);
#ifdef CONFIG_CTRL_LOG_INPUT
    ESP_LOGI(TAG, "%s", newest);
#endif
}

static int read_link_or_wait(uint8_t *received, size_t capacity)
{
    if (s_uart_ok) return uart_read_bytes(LINK_UART, received, capacity, pdMS_TO_TICKS(SCAN_PERIOD_MS));
    vTaskDelay(pdMS_TO_TICKS(SCAN_PERIOD_MS));
    return 0;
}

static void receive_screen(void)
{
    static uint8_t payload[EXT_PROTO_PAYLOAD_MAX];
    uint8_t received[LINK_READ_CHUNK_BYTES];
    int received_len = read_link_or_wait(received, sizeof(received));
    for (int i = 0; i < received_len; i++) {
        uint8_t type;
        size_t payload_len;
        if (!ext_proto_decoder_feed(&s_decoder, received[i], &type, payload, &payload_len)) continue;
        if (type != EXT_MSG_SCREEN || !ext_proto_unpack_screen(payload, payload_len, &s_synth_screen)) continue;
        s_last_screen_tick = xTaskGetTickCount();
        if (!s_synth_heard) ESP_LOGI(TAG, "link up");
        s_synth_heard = true;
        s_redraw_needed = true;
    }
}

static void add_input(ext_input_t *input, uint8_t kind, uint8_t index, int8_t value)
{
    input->items[input->count++] = (ext_input_item_t){ .kind = kind, .index = index, .value = value };
}

static void collect_input(ext_input_t *input)
{
    input->count = 0;
    for (uint8_t i = 0; i < EXT_ENCODER_COUNT; i++) {
        int8_t detents = encoder_take_detents(&s_encoders[i]);
        if (detents != 0) add_input(input, EXT_INPUT_ENCODER_DETENTS, i, detents);
    }
    button_edge_t edge;
    while (input->count < EXT_INPUT_MAX && xQueueReceive(s_button_edges, &edge, 0) == pdTRUE)
        add_input(input, EXT_INPUT_BUTTON_EDGE, edge.button, edge.pressed);
}

static void report_input(void)
{
    ext_input_t input;
    collect_input(&input);
    if (input.count == 0) return;
    for (uint8_t i = 0; i < input.count; i++) remember_input(&input.items[i]);
    if (!s_synth_heard) s_redraw_needed = true;
    send_input(&input);
}

static void send_periodic_frames(TickType_t now)
{
    if (now - s_last_heartbeat_tick >= pdMS_TO_TICKS(EXT_PROTO_HEARTBEAT_PERIOD_MS)) {
        s_last_heartbeat_tick = now;
        send_heartbeat();
    }
    if (now - s_last_hello_tick >= pdMS_TO_TICKS(HELLO_PERIOD_MS)) {
        s_last_hello_tick = now;
        send_hello();
    }
}

static void drop_link_if_synth_silent(TickType_t now)
{
    if (!s_synth_heard || now - s_last_screen_tick <= pdMS_TO_TICKS(EXT_PROTO_PEER_SILENCE_MAX_MS)) return;
    s_synth_heard = false;
    s_redraw_needed = true;
    ESP_LOGI(TAG, "link down");
}

_Static_assert(CTRL_RECENT_INPUT_LINES == 3 && EXT_ENCODER_COUNT == 2, "draw() lists every recent input and encoder");

static void draw(void)
{
    const ctrl_view_t view = {
        .link_up       = s_synth_heard,
        .uart_ok       = s_uart_ok,
        .synth_screen  = &s_synth_screen,
        .enc_total     = { s_encoders[EXT_ENCODER_A].detents_since_boot, s_encoders[EXT_ENCODER_B].detents_since_boot },
        .recent_inputs = { s_recent_inputs[0], s_recent_inputs[1], s_recent_inputs[2] },
    };
    u8g2_t *u8g2 = i2c_u8g2_get_u8g2(&s_panel);
    display_ctrl_draw_frame(u8g2, &view);
    u8g2_SendBuffer(u8g2);
}

static void refresh_panel(void)
{
    if (!s_panel_bus_ok) return;
    bool panel_reattached = i2c_u8g2_reattach_if_back();
    if (!panel_reattached && !s_redraw_needed) return;
    draw();
    s_redraw_needed = false;
}

static void ctrl_task(void *arg)
{
    (void)arg;
    ext_proto_decoder_init(&s_decoder);
    for (uint8_t i = 0; i < EXT_ENCODER_COUNT; i++) encoder_init(&s_encoders[i], &s_encoder_wiring[i]);

    send_hello();
    s_last_screen_tick = s_last_heartbeat_tick = s_last_hello_tick = xTaskGetTickCount();

    for (;;) {
        receive_screen();
        report_input();
        TickType_t now = xTaskGetTickCount();
        send_periodic_frames(now);
        drop_link_if_synth_silent(now);
        refresh_panel();
    }
}

void app_main(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "control module %s (%s %s)", app->version, app->date, app->time);
    log_pin_map();

    s_button_edges = xQueueCreate(BUTTON_QUEUE_DEPTH, sizeof(button_edge_t));
    if (s_button_edges == NULL) {
        ESP_LOGE(TAG, "button queue: no memory");
        return;
    }
    buttons_init();

    esp_err_t err = link_init();
    s_uart_ok = (err == ESP_OK);
    if (!s_uart_ok) ESP_LOGE(TAG, "UART1 setup failed: %s; inputs echo to the screen only",
                             esp_err_to_name(err));

    const i2c_u8g2_config_t panel_config = i2c_u8g2_config_default();
    err = i2c_u8g2_init(&s_panel, &panel_config);
    s_panel_bus_ok = (err == ESP_OK);
    if (!s_panel_bus_ok) ESP_LOGE(TAG, "panel init failed: %s", esp_err_to_name(err));

    xTaskCreate(ctrl_task, "ctrl", CTRL_TASK_STACK_BYTES, NULL, CTRL_TASK_PRIORITY, NULL);
}
