#pragma once

#include <stdbool.h>
#include "sdkconfig.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HARNESS_BTN_DOWN = 0,
    HARNESS_BTN_UP,
    HARNESS_BTN_CLICK,
    HARNESS_BTN_LONG,
} harness_btn_act_t;

typedef struct {
    void (*inject_button)(int button_id, harness_btn_act_t act);
    void (*inject_encoder_steps)(long steps);
} harness_hooks_t;

#define HARNESS_LINE_MAX    160

typedef void (*harness_reply_fn)(const char *line);

#if CONFIG_DEV_SERIAL_HARNESS

void harness_exec(const harness_hooks_t *hooks, const char *cmdline,
                  harness_reply_fn reply);
void harness_handle_line(const char *line);
esp_err_t harness_init(const harness_hooks_t *hooks);

#else

static inline void harness_handle_line(const char *line)
{
    (void)line;
}

static inline esp_err_t harness_init(const harness_hooks_t *hooks)
{
    (void)hooks;
    return ESP_OK;
}

#endif

#ifdef __cplusplus
}
#endif
