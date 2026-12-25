#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "u8g2.h"
#include "ext_ctrl_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CTRL_RECENT_INPUT_LINES 3
#define CTRL_RECENT_INPUT_LEN   22

typedef struct {
    bool               link_up;
    bool               uart_ok;
    const ext_screen_t *synth_screen;
    int32_t            enc_total[2];
    const char         *recent_inputs[CTRL_RECENT_INPUT_LINES];
} ctrl_view_t;

void display_ctrl_draw_frame(u8g2_t *u8g2, const ctrl_view_t *view);

#ifdef __cplusplus
}
#endif
