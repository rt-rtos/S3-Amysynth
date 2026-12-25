#pragma once

#include "iot_button.h"
#include "my_buttons.h"

#ifdef __cplusplus
extern "C" {
#endif

void input_dispatch_button(my_button_id_t button, button_event_t event);

void input_dispatch_encoder_steps(long steps);

#ifdef __cplusplus
}
#endif
