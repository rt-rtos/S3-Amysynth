#pragma once

#include "ext_ctrl_proto.h"

/* All from the ext_ctrl task only: the state behind them has no lock. */
void ui_ext_ctrl_input(const ext_input_t *input);
void ui_ext_ctrl_tick(void);
void ui_ext_ctrl_render(ext_screen_t *screen);
void ui_ext_ctrl_reset(void);
