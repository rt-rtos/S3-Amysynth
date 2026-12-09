#pragma once

#include "u8g2.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Tick lane: a grid of columns (one per sequencer tick) by rows (a signed
 * value such as a pitch offset) with marks on cells, for editors that place
 * events inside a step. Knows nothing of the sequencer; the caller fills the
 * view. */

#define TICKLANE_MAX_MARKS 8
/* Cursor caret height; it is 2 * TICKLANE_CARET_H - 1 px wide. */
#define TICKLANE_CARET_H   3

/* One-byte fields only: no padding, so the whole struct hashes safely. */
typedef struct {
    uint8_t cols;            /* columns, 12 for a ratchet */
    int8_t  origin_col;      /* column with the solid grid line; 0 here, 6 for a nudge view */
    int8_t  row_min, row_max;/* -3..+3 */
    uint8_t n_marks;
    struct { uint8_t col; int8_t row; uint8_t dim; } marks[TICKLANE_MAX_MARKS];
    uint8_t cursor_col;      /* 0xFF = no cursor */
    uint8_t cursor_flash;    /* 1 = draw the cursor column's interior inverted */
} ticklane_view_t;

/* Draws the lane with its top-left corner at (x, y): cols * col_w + 1 px wide,
 * (row_max - row_min + 1) * row_h + 1 px high, row_max on top. Outer frame, a
 * dotted vertical line every 3 columns, a solid one at origin_col, a dotted
 * line through row 0; a mark is a filled (col_w - 1) x (row_h - 1) box, a
 * dimmed mark its outline. Marks outside the grid are skipped. The cursor is
 * a filled caret, apex up, centred on its column in the TICKLANE_CARET_H rows
 * directly BELOW the lane's box (outside it: the caller leaves those rows
 * free); while cursor_flash the column's interior, inside the frame and the
 * column lines, is also inverted. The frame and grid lines are never
 * touched by the cursor. */
void display_ticklane_draw(u8g2_t *u8g2, int x, int y, int col_w, int row_h,
                           const ticklane_view_t *v);

#ifdef __cplusplus
}
#endif
