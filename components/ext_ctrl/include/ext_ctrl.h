#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* After synth_ui_init(): the task calls into synth_ui as soon as a frame arrives. */
esp_err_t ext_ctrl_init(void);

#ifdef __cplusplus
}
#endif
