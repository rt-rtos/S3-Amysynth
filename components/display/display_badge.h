#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "u8g2.h"

#ifdef __cplusplus
extern "C" {
#endif

bool display_badge_draw_bluetooth(u8g2_t *u8g2, uint8_t preferred_x, bool connected);

bool display_badge_draw_text(u8g2_t *u8g2, uint8_t preferred_x, const char *text);

#ifdef __cplusplus
}
#endif
