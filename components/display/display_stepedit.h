#pragma once

#include "u8g2.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SE_FIELD_PITCH         = 0,
    SE_FIELD_PROB          = 1,
    SE_FIELD_RATCHET       = 2,
    SE_FIELD_EVERY_N_LOOPS = 3,
    SE_FIELD_NEEDS_PREV    = 4,
    SE_FIELD_VEL           = 5,
    SE_FIELD_NUDGE         = 6,
    SE_FIELD_TAPER         = 7,
    SE_FIELD_WT_FRAME      = 8,
    SE_FIELD_COUNT,
} stepedit_field_t;

#define SE_FIELD_COUNT_WITHOUT_WT_FRAME SE_FIELD_WT_FRAME
_Static_assert(SE_FIELD_WT_FRAME == SE_FIELD_COUNT - 1, "only the last field can be left off the list");

#define SE_VISIBLE_ROWS 4

typedef struct {
    uint8_t layer_idx;
    uint8_t track_idx;
    uint8_t step_idx;
    int8_t  pitch_ofs;
    uint8_t prob;
    uint8_t ratchet;
    uint8_t every_n_loops;
    bool    needs_prev_played;
    uint8_t field_cursor;
    bool    editing;
    int8_t  vel_adj;
    int8_t  nudge;
    int8_t  ratchet_taper_pct_per_hit;
    uint8_t first_visible_field;
    bool    track_plays_wavetable;
    uint8_t wt_frame_lock;
} stepedit_view_t;
_Static_assert(_Alignof(stepedit_view_t) == 1, "hashed byte for byte, so no padding");

void display_stepedit_draw_frame(u8g2_t *u8g2, const stepedit_view_t *view);

#ifdef __cplusplus
}
#endif
