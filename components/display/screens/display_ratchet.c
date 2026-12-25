#include "display_ratchet.h"
#include "priv_display_widgets.h"
#include "seq_model.h"
#include <stdbool.h>
#include <stdlib.h>

#define LANE_X         19
#define LANE_Y         18
#define LANE_COL_PITCH 9
#define LANE_ROW_PITCH 5

_Static_assert(LANE_Y + (2 * SEQ_RATCHET_HIT_PITCH_MAX + 1) * LANE_ROW_PITCH + TICKLANE_CARET_H
               <= DISPLAY_HINT_STRIP_Y, "the lane and its caret clear the hint strip");

enum { TEXT_LEFT_TO_RIGHT = 0, TEXT_BOTTOM_TO_TOP = 3 };

static int pitch_row_top(const ticklane_view_t *lane, int pitch)
{
    return LANE_Y + (lane->value_max - pitch) * LANE_ROW_PITCH;
}

static bool lane_shows_pitch(const ticklane_view_t *lane, int pitch)
{
    return pitch >= lane->value_min && pitch <= lane->value_max;
}

static void draw_cursor_tick(u8g2_t *u8g2, const ticklane_view_t *lane)
{
    char text[16];
    snprintf(text, sizeof(text), "TICK %u/%u", lane->cursor_col + 1u, (unsigned)lane->cols);
    u8g2_DrawStr(u8g2, DISPLAY_WIDTH - u8g2_GetStrWidth(u8g2, text) - TEXT_X, HEADER_BASELINE, text);
}

static void draw_pitch_axis_name(u8g2_t *u8g2, const ticklane_view_t *lane)
{
    const char *name       = "PITCH";
    const int baseline_x   = 6;
    const int rows         = lane->value_max - lane->value_min + 1;
    const int lane_mid_y   = LANE_Y + (rows * LANE_ROW_PITCH - 1) / 2;
    const int text_start_y = lane_mid_y + u8g2_GetStrWidth(u8g2, name) / 2;

    u8g2_SetFontDirection(u8g2, TEXT_BOTTOM_TO_TOP);
    u8g2_DrawStr(u8g2, baseline_x, text_start_y, name);
    u8g2_SetFontDirection(u8g2, TEXT_LEFT_TO_RIGHT);
}

static void draw_pitch_label(u8g2_t *u8g2, const ticklane_view_t *lane, int pitch)
{
    const int right_x = LANE_X - 1;
    char text[5];
    format_signed(text, sizeof(text), pitch);
    u8g2_DrawStr(u8g2, right_x - u8g2_GetStrWidth(u8g2, text), pitch_row_top(lane, pitch) + 4,
                 text);
}

static void draw_cursor_hit_arrow(u8g2_t *u8g2, int row_top)
{
    const int x = 7;
    u8g2_DrawVLine(u8g2, x, row_top - 1, 5);
    u8g2_DrawVLine(u8g2, x + 1, row_top, 3);
    u8g2_DrawPixel(u8g2, x + 2, row_top + 1);
}

static bool touches_cursor_hit_label(const ratchet_view_t *view, int pitch)
{
    return view->cursor_hit_pitch != RATCHET_NO_HIT && abs(view->cursor_hit_pitch - pitch) <= 1;
}

static void draw_scale_label(u8g2_t *u8g2, const ratchet_view_t *view, int pitch)
{
    if (!touches_cursor_hit_label(view, pitch)) draw_pitch_label(u8g2, &view->lane, pitch);
}

void display_ratchet_draw_frame(u8g2_t *u8g2, const ratchet_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);

    if (view == NULL) return;
    const ticklane_view_t *lane = &view->lane;

    u8g2_DrawStr(u8g2, TEXT_X, HEADER_BASELINE, "RATCHET");
    if (lane->cursor_col < lane->cols) draw_cursor_tick(u8g2, lane);
    draw_header_rule(u8g2);

    display_ticklane_draw(u8g2, LANE_X, LANE_Y, LANE_COL_PITCH, LANE_ROW_PITCH, lane);

    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
    draw_pitch_axis_name(u8g2, lane);

    const bool cursor_on_hit = view->cursor_hit_pitch != RATCHET_NO_HIT;
    if (cursor_on_hit && lane_shows_pitch(lane, view->cursor_hit_pitch)) {
        draw_cursor_hit_arrow(u8g2, pitch_row_top(lane, view->cursor_hit_pitch));
        draw_pitch_label(u8g2, lane, view->cursor_hit_pitch);
    }
    draw_scale_label(u8g2, view, lane->value_max);
    if (lane_shows_pitch(lane, 0)) draw_scale_label(u8g2, view, 0);
    draw_scale_label(u8g2, view, lane->value_min);
}
