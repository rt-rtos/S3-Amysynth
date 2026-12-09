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
    int8_t  origin_col;      /* column with the solid grid line, 6 for a nudge view; 0 = none */
    int8_t  row_min, row_max;/* -3..+3 */
    uint8_t n_marks;
    struct { uint8_t col; int8_t row; uint8_t dim; } marks[TICKLANE_MAX_MARKS];
    /* Blocked columns, a 16-bit mask split into two bytes: bit c of
     * blocked_lo | blocked_hi << 8 set = column c takes no new mark, so its
     * free cells are not drawn. */
    uint8_t blocked_lo, blocked_hi;
    uint8_t cursor_col;      /* 0xFF = no cursor */
    uint8_t cursor_flash;    /* 1 = draw the cursor column's boxes inverted */
} ticklane_view_t;

/* Draws the lane with its top-left corner at (x, y), row_max on top, as a grid
 * of separate cells: cell pitch col_w x row_h, each cell a (col_w - 1) x
 * (row_h - 1) box at its top-left, leaving a 1 px gutter right and below, so
 * the boxes span x .. x + cols * col_w - 2 and y .. y + rows * row_h - 2.
 * Per cell: free = box outline, mark = filled box, dimmed mark = dotted
 * outline (display_draw_frame_dotted), free cell of a blocked column =
 * nothing. Marks outside the grid are skipped. origin_col > 0 draws a solid
 * line in the gutter left of that column; column 0 has no gutter on its left
 * and draws none. The cursor is a filled caret, apex up,
 * centred on its column in the TICKLANE_CARET_H rows starting one gutter row
 * below the last box row, y + rows * row_h (BELOW the box; the caller leaves
 * those rows free); while cursor_flash the column's boxes (box areas only,
 * not gutters) are also inverted. */
void display_ticklane_draw(u8g2_t *u8g2, int x, int y, int col_w, int row_h,
                           const ticklane_view_t *v);

#ifdef __cplusplus
}
#endif
