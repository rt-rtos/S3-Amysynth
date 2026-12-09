#include "display_ratchet.h"
#include <stdio.h>
#include <stdlib.h>

/* Title in the yellow band (rows 0..15); the step's identity is on the Step
 * Trig popup this returns to. Left of the lane: the axis name rotated, ink in
 * x 1..5, the cursor hit's marker in x 7..9 and the row values ending at
 * x 17. Lane boxes x 19..125, y 18..51, the cursor caret in rows 53..55,
 * above the hint strip (display_hint.c, y 57..63). */
#define RG_TITLE_Y  8
#define RG_LANE_X   19
#define RG_LANE_Y   18
#define RG_COL_W    9
#define RG_ROW_H    5
#define RG_AXIS_X   6    /* baseline of the rotated axis name */
#define RG_MARK_X   7    /* cursor-hit marker, 3 px pointing right */
#define RG_VAL_R    18   /* row values' ink ends left of this */

/* One row value right-aligned before the lane on row r: the 5 px glyph spans
 * the row's box rows and the row above's gutter. */
static void rg_row_value(u8g2_t *u8g2, int r, int val)
{
    char lbl[5];
    if (val != 0) snprintf(lbl, sizeof(lbl), "%+d", val);
    else          snprintf(lbl, sizeof(lbl), "0");
    int top = RG_LANE_Y + r * RG_ROW_H;
    u8g2_DrawStr(u8g2, (u8g2_uint_t)(RG_VAL_R - u8g2_GetStrWidth(u8g2, lbl)),
                 (u8g2_uint_t)(top + 4), lbl);
}

void display_ratchet_draw_frame(u8g2_t *u8g2, const ratchet_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, 1);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);

    if (view == NULL) { return; }
    const ticklane_view_t *lane = &view->lane;

    u8g2_DrawStr(u8g2, 2, RG_TITLE_Y, "RATCHET");
    /* The cursor's tick within the step, 1-based. */
    if (lane->cursor_col < lane->cols) {
        char right[16];
        snprintf(right, sizeof(right), "TICK %u/%u", (unsigned)(lane->cursor_col + 1u),
                 (unsigned)lane->cols);
        u8g2_DrawStr(u8g2, (u8g2_uint_t)(128 - u8g2_GetStrWidth(u8g2, right) - 2), RG_TITLE_Y,
                     right);
    }
    u8g2_DrawHLine(u8g2, 0, 15, 128);

    display_ticklane_draw(u8g2, RG_LANE_X, RG_LANE_Y, RG_COL_W, RG_ROW_H, lane);

    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
    int rows = lane->row_max - lane->row_min + 1;

    /* Axis name, reading bottom to top, centred on the lane's box rows. */
    const char *axis = "PITCH";
    int aw = u8g2_GetStrWidth(u8g2, axis);
    int lane_mid = RG_LANE_Y + (rows * RG_ROW_H - 1) / 2;
    u8g2_SetFontDirection(u8g2, 3);
    u8g2_DrawStr(u8g2, RG_AXIS_X, (u8g2_uint_t)(lane_mid + aw / 2), axis);
    u8g2_SetFontDirection(u8g2, 0);   /* shared u8g2 state */

    /* The cursor hit's row: marker and its value. At a 5 px pitch the glyphs
     * of neighbouring rows touch, so the static labels on that row and the
     * rows directly above and below it give way. */
    int hit_r = (view->cursor_pitch == RATCHET_PITCH_NONE) ? -2 * rows   /* clear of every row */
              : lane->row_max - view->cursor_pitch;
    if (hit_r >= 0 && hit_r < rows) {
        int top = RG_LANE_Y + hit_r * RG_ROW_H;
        u8g2_DrawVLine(u8g2, RG_MARK_X,     (u8g2_uint_t)(top - 1), 5);
        u8g2_DrawVLine(u8g2, RG_MARK_X + 1, (u8g2_uint_t)top,       3);
        u8g2_DrawPixel(u8g2, RG_MARK_X + 2, (u8g2_uint_t)(top + 1));
        rg_row_value(u8g2, hit_r, view->cursor_pitch);
    }
    if (abs(hit_r) > 1) rg_row_value(u8g2, 0, lane->row_max);
    if (lane->row_min <= 0 && lane->row_max >= 0 && abs(hit_r - lane->row_max) > 1)
        rg_row_value(u8g2, lane->row_max, 0);
    if (abs(hit_r - (rows - 1)) > 1) rg_row_value(u8g2, rows - 1, lane->row_min);
}
