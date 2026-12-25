#include "display_stepedit.h"
#include "priv_param_popup.h"
#include "seq_model.h"

#define OPENS_SCREEN_CUE ">"

#define FONT_DESCENT 2
_Static_assert(POPUP_FIRST_BASELINE + (SE_VISIBLE_ROWS - 1) * POPUP_ROW_PITCH + FONT_DESCENT
               < DISPLAY_HINT_STRIP_Y, "the last row clears the hint strip");

static const char *const field_labels[SE_FIELD_COUNT] = {
    [SE_FIELD_PITCH]         = "Pitch",
    [SE_FIELD_PROB]          = "Prob",
    [SE_FIELD_RATCHET]       = "Ratchet",
    [SE_FIELD_EVERY_N_LOOPS] = "Every",
    [SE_FIELD_NEEDS_PREV]    = "Prev",
    [SE_FIELD_VEL]           = "Vel",
    [SE_FIELD_NUDGE]         = "Nudge",
    [SE_FIELD_TAPER]         = "Taper",
    [SE_FIELD_WT_FRAME]      = "FRM",
};

static void format_frame_lock(char *out, size_t size, uint8_t frame_lock)
{
    if (frame_lock == SEQ_WT_FRAME_UNSET) snprintf(out, size, "--");
    else                                  snprintf(out, size, "%u", frame_lock - SEQ_WT_FRAME_FIRST);
}

static void format_field_value(char *out, size_t size, const stepedit_view_t *view,
                               stepedit_field_t field)
{
    switch (field) {
        case SE_FIELD_PITCH:         format_signed(out, size, view->pitch_ofs);         break;
        case SE_FIELD_PROB:          snprintf(out, size, "%u%%", view->prob);           break;
        case SE_FIELD_RATCHET:
            snprintf(out, size, "%u" OPENS_SCREEN_CUE, view->ratchet);
            break;
        case SE_FIELD_EVERY_N_LOOPS: snprintf(out, size, "%u", view->every_n_loops);    break;
        case SE_FIELD_NEEDS_PREV:
            snprintf(out, size, "%s", view->needs_prev_played ? "ON" : "OFF");
            break;
        case SE_FIELD_VEL:           format_signed(out, size, view->vel_adj);           break;
        case SE_FIELD_NUDGE:         format_signed(out, size, view->nudge);             break;
        case SE_FIELD_TAPER:
            snprintf(out, size, view->ratchet_taper_pct_per_hit != 0 ? "%+d%%" : "%d",
                     view->ratchet_taper_pct_per_hit);
            break;
        case SE_FIELD_WT_FRAME:
        case SE_FIELD_COUNT:         format_frame_lock(out, size, view->wt_frame_lock); break;
    }
}

static bool field_is_toggle(stepedit_field_t field)
{
    return field == SE_FIELD_NEEDS_PREV;
}

static void draw_scroll_cues(u8g2_t *u8g2, bool fields_above, bool fields_below)
{
    const uint8_t left  = 124;
    const uint8_t right = left + 3;
    const uint8_t tip_x = left + 1;

    if (fields_above) {
        const uint8_t base_y = popup_row_baseline(0) - 2;
        u8g2_DrawTriangle(u8g2, left, base_y, right, base_y, tip_x, base_y - 5);
    }
    if (fields_below) {
        const uint8_t base_y = popup_row_baseline(SE_VISIBLE_ROWS - 1) - 7;
        u8g2_DrawTriangle(u8g2, left, base_y, right, base_y, tip_x, base_y + 5);
    }
}

void display_stepedit_draw_frame(u8g2_t *u8g2, const stepedit_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);

    if (view == NULL) return;

    char title[24];
    snprintf(title, sizeof(title), "STEP L%u T%u S%02u",
             view->layer_idx + 1u, view->track_idx + 1u, view->step_idx + 1u);
    draw_popup_title(u8g2, title);

    const uint8_t field_count     = view->track_plays_wavetable ? SE_FIELD_COUNT
                                                                : SE_FIELD_COUNT_WITHOUT_WT_FRAME;
    const uint8_t last_window_top = field_count - SE_VISIBLE_ROWS;
    const uint8_t window_top      = view->first_visible_field > last_window_top
                                  ? last_window_top : view->first_visible_field;

    for (uint8_t row = 0; row < SE_VISIBLE_ROWS; row++) {
        stepedit_field_t field = (stepedit_field_t)(window_top + row);
        char value[8];
        format_field_value(value, sizeof(value), view, field);
        draw_popup_row(u8g2, row, field_labels[field], value, view->field_cursor == field,
                       view->editing && !field_is_toggle(field));
    }

    draw_scroll_cues(u8g2, window_top > 0, window_top < last_window_top);
}
