#include "sdkconfig.h"

#if CONFIG_DEV_SERIAL_HARNESS

#include <stdio.h>

#include "esp_log.h"

#include "harness.h"

static const char *TAG = "harness";

static const harness_hooks_t *s_hooks = NULL;

static void reply_console(const char *line)
{
    printf("%s\n", line);
}

void harness_handle_line(const char *line)
{
    harness_exec(s_hooks, line, reply_console);
}

esp_err_t harness_init(const harness_hooks_t *hooks)
{
    if (hooks == NULL) return ESP_ERR_INVALID_ARG;
    if (s_hooks != NULL) return ESP_ERR_INVALID_STATE;

    s_hooks = hooks;
    reply_console("H< ok harness ready");
    ESP_LOGI(TAG, "serial harness listening on UART0");
    return ESP_OK;
}

#endif
