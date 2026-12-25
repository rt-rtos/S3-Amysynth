#pragma once

#include "u8g2.h"
#include "display_ticklane.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RATCHET_NO_HIT 127

typedef struct {
    uint8_t layer_idx;
    uint8_t track_idx;
    uint8_t step_idx;
    ticklane_view_t lane;
    int8_t  cursor_hit_pitch;
} ratchet_view_t;
_Static_assert(_Alignof(ratchet_view_t) == 1, "hashed byte for byte, so no padding");

void display_ratchet_draw_frame(u8g2_t *u8g2, const ratchet_view_t *view);

#ifdef __cplusplus
}
#endif
