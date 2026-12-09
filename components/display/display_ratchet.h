#pragma once

#include "u8g2.h"
#include "display_ticklane.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Ratchet grid for the step under the sequencer grid cursor: the step's hits
 * on a tick lane, columns = ticks inside the step, rows = pitch offset.
 * Opened from the Step Trig popup. Controls: CONTROLS.md. */

/* cursor_pitch when the cursor column holds no hit. */
#define RATCHET_PITCH_NONE 127

/* One-byte fields only: no padding, so the whole struct hashes safely. */
typedef struct {
    uint8_t layer_idx;       /* 0-based; not drawn (Step Trig shows it) */
    uint8_t track_idx;       /* 0-based; not drawn (Step Trig shows it) */
    uint8_t step_idx;        /* 0-based; not drawn (Step Trig shows it) */
    ticklane_view_t lane;    /* hits as marks, dimmed past the fire's budget */
    int8_t  cursor_pitch;    /* pitch of the hit under the cursor, or RATCHET_PITCH_NONE */
} ratchet_view_t;

void display_ratchet_draw_frame(u8g2_t *u8g2, const ratchet_view_t *view);

#ifdef __cplusplus
}
#endif
