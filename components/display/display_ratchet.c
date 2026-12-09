#include "display_ratchet.h"
#include <stdio.h>

/* Title in the yellow band (rows 0..15) as on the Step Trig popup, which
 * shows the layer and track; the lane starts below the seam and ends at y=53,
 * its cursor caret in rows 54..56 above the hint strip (display_hint.c,
 * y 57..63). Row labels sit left of the lane. */
#define RG_TITLE_Y  8
#define RG_LANE_X   14
#define RG_LANE_Y   18
#define RG_COL_W    9
#define RG_ROW_H    5

void display_ratchet_draw_frame(u8g2_t *u8g2, const ratchet_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, 1);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);

    if (view == NULL) { return; }

    char title[16];
    snprintf(title, sizeof(title), "RATCHET S%02u", (unsigned)(view->step_idx + 1));
    u8g2_DrawStr(u8g2, 2, RG_TITLE_Y, title);

    /* Cursor column (1-based like the title's indices) and the pitch of the
     * hit there; a bare 0 when neutral, as the Step Trig fields print it. */
    char right[12];
    const ticklane_view_t *lane = &view->lane;
    if (lane->cursor_col >= lane->cols) {
        right[0] = '\0';
    } else if (view->cursor_pitch == RATCHET_PITCH_NONE) {
        snprintf(right, sizeof(right), "C%02u", (unsigned)(lane->cursor_col + 1u));
    } else if (view->cursor_pitch != 0) {
        snprintf(right, sizeof(right), "C%02u %+d", (unsigned)(lane->cursor_col + 1u),
                 (int)view->cursor_pitch);
    } else {
        snprintf(right, sizeof(right), "C%02u 0", (unsigned)(lane->cursor_col + 1u));
    }
    if (right[0] != '\0') {
        u8g2_DrawStr(u8g2, (u8g2_uint_t)(127 - u8g2_GetStrWidth(u8g2, right)), RG_TITLE_Y, right);
    }
    u8g2_DrawHLine(u8g2, 0, 15, 128);

    display_ticklane_draw(u8g2, RG_LANE_X, RG_LANE_Y, RG_COL_W, RG_ROW_H, lane);

    /* Row labels on the top, zero and bottom rows' baselines. */
    u8g2_SetFont(u8g2, u8g2_font_4x6_tf);
    char lbl[5];
    snprintf(lbl, sizeof(lbl), "%+d", (int)lane->row_max);
    u8g2_DrawStr(u8g2, 0, RG_LANE_Y + RG_ROW_H, lbl);
    if (lane->row_min <= 0 && lane->row_max >= 0) {
        u8g2_DrawStr(u8g2, 0, (u8g2_uint_t)(RG_LANE_Y + (lane->row_max + 1) * RG_ROW_H), "0");
    }
    snprintf(lbl, sizeof(lbl), "%+d", (int)lane->row_min);
    u8g2_DrawStr(u8g2, 0, (u8g2_uint_t)(RG_LANE_Y + (lane->row_max - lane->row_min + 1) * RG_ROW_H), lbl);
}
