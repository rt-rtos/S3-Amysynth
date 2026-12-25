#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "esp_log.h"

#include "project_xfer.h"

static const char *TAG = "project_xfer";

#define XFER_UART            UART_NUM_0
#define XFER_RX_BUF_BYTES    1024
#define XFER_READ_TIMEOUT_MS 100
#define XFER_TASK_STACK      6144
#define XFER_TASK_PRIO       3
#define XFER_TASK_CORE       0

static project_xfer_line_fn s_handle_non_request_line = NULL;
static bool                 s_started = false;

static bool starts_with(const char *line, const char *prefix)
{
    return strncmp(line, prefix, strlen(prefix)) == 0;
}

static void let_idle_task_feed_watchdog(void)
{
    vTaskDelay(1);
}

static void reply_console(const char *line)
{
    printf("%s\n", line);
    if (starts_with(line, PROJECT_XFER_DATA_REPLY_PREFIX)) let_idle_task_feed_watchdog();
}

static void dispatch_line(const char *line, bool truncated)
{
    const bool is_request = starts_with(line, PROJECT_XFER_REQUEST_PREFIX);
    if (is_request && truncated) {
        reply_console("P< err line too long");
    } else if (is_request) {
        project_xfer_handle_request(line, reply_console);
    } else if (!truncated && s_handle_non_request_line != NULL) {
        s_handle_non_request_line(line);
    }
}

static void reader_task(void *arg)
{
    (void)arg;
    static char line[PROJECT_XFER_LINE_MAX];
    size_t len = 0;
    bool truncated = false;

    for (;;) {
        uint8_t ch;
        int read_count = uart_read_bytes(XFER_UART, &ch, 1, pdMS_TO_TICKS(XFER_READ_TIMEOUT_MS));
        if (read_count != 1 || ch == '\r') continue;
        if (ch != '\n') {
            if (len < sizeof(line) - 1) {
                line[len++] = (char)ch;
            } else {
                truncated = true;
            }
            continue;
        }
        line[len] = '\0';
        if (len > 0) dispatch_line(line, truncated);
        len = 0;
        truncated = false;
    }
}

esp_err_t project_xfer_start_uart0_reader(project_xfer_line_fn handle_non_request_line)
{
    if (s_started) return ESP_ERR_INVALID_STATE;

    const int no_tx_buffer = 0, no_event_queue = 0, default_intr_flags = 0;
    esp_err_t err = uart_driver_install(XFER_UART, XFER_RX_BUF_BYTES, no_tx_buffer,
                                        no_event_queue, NULL, default_intr_flags);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "uart_driver_install failed: %s", esp_err_to_name(err));
        return err;
    }

    s_handle_non_request_line = handle_non_request_line;
    if (xTaskCreatePinnedToCore(reader_task, "uart0_rx",
                                XFER_TASK_STACK, NULL,
                                XFER_TASK_PRIO, NULL, XFER_TASK_CORE) != pdPASS) {
        uart_driver_delete(XFER_UART);
        s_handle_non_request_line = NULL;
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    ESP_LOGI(TAG, "listening on UART0");
    return ESP_OK;
}
