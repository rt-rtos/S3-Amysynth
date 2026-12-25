#include "display_dropseg.h"
#include "priv_param_popup.h"

void display_dropseg_draw_frame(u8g2_t *u8g2, const dropseg_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);

    if (view == NULL) return;

    char title[24];
    snprintf(title, sizeof(title), "SEG C%02u R%u", view->col + 1u, view->row + 1u);
    draw_popup_title(u8g2, title);

    char value[8];
    format_signed(value, sizeof(value), view->pitch_ofs);
    draw_popup_row(u8g2, 0, "Pitch", value, view->field == DS_FIELD_PITCH, view->editing);
    format_signed(value, sizeof(value), view->vel_adj);
    draw_popup_row(u8g2, 1, "Vel", value, view->field == DS_FIELD_VEL, view->editing);
}
