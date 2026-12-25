#include "display_env.h"
#include "display_draw.h"

#define TOPBAR_BASELINE       8
#define POINT_READOUT_MIN_X  60

static int draw_label(u8g2_t *u8g2, const char *label)
{
    const int x = 2;
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    u8g2_DrawStr(u8g2, x, TOPBAR_BASELINE, label);
    return x + (int)u8g2_GetStrWidth(u8g2, label);
}

static uint8_t draw_right_readout(u8g2_t *u8g2, const char *text, bool inverted)
{
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    const uint8_t text_w = (uint8_t)u8g2_GetStrWidth(u8g2, text);
    if (inverted) {
        u8g2_DrawBox(u8g2, (uint8_t)(DISPLAY_WIDTH - text_w - 4), 0, (uint8_t)(text_w + 4), 11);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    }
    u8g2_DrawStr(u8g2, (uint8_t)(DISPLAY_WIDTH - text_w - 2), TOPBAR_BASELINE, text);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    return text_w;
}

static void draw_sub_label(u8g2_t *u8g2, const char *text)
{
    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
    u8g2_DrawStr(u8g2, 2, 14, text);
}

static void draw_point_readout(u8g2_t *u8g2, const char *text, int min_x, int max_x)
{
    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    const int text_w = (int)u8g2_GetStrWidth(u8g2, text);
    int x = min_x + (max_x - min_x - text_w) / 2;
    if (x < min_x) x = min_x;
    u8g2_DrawStr(u8g2, (uint8_t)x, TOPBAR_BASELINE, text);
}

static void draw_topbar(u8g2_t *u8g2, const env_view_t *v)
{
    const int label_end = draw_label(u8g2, v->label);
    int readout_min_x = label_end + 2;
    if (readout_min_x < POINT_READOUT_MIN_X) readout_min_x = POINT_READOUT_MIN_X;

    uint8_t right_readout_w = 0;
    if (v->right_readout[0]) {
        right_readout_w = draw_right_readout(u8g2, v->right_readout, v->right_readout_inverted);
    }
    const int readout_max_x = right_readout_w ? DISPLAY_WIDTH - 4 - right_readout_w
                                              : DISPLAY_WIDTH - 2;

    if (v->sub_label[0]) draw_sub_label(u8g2, v->sub_label);
    if (v->point_readout[0]) draw_point_readout(u8g2, v->point_readout, readout_min_x, readout_max_x);

    u8g2_DrawHLine(u8g2, 0, ENV_TOPBAR_H - 1, DISPLAY_WIDTH);
}

static void draw_curve_type_over_plot(u8g2_t *u8g2, const char *type_code)
{
    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
    const uint8_t text_w   = (uint8_t)u8g2_GetStrWidth(u8g2, type_code);
    const uint8_t x        = (uint8_t)(DISPLAY_WIDTH - text_w - 2);
    const uint8_t baseline = ENV_TOPBAR_H + 8;

    u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    u8g2_DrawBox(u8g2, (uint8_t)(x - 1), baseline - 6, (uint8_t)(text_w + 3), 8);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_DrawStr(u8g2, x, baseline, type_code);
}

void env_view_draw(u8g2_t *u8g2, const env_view_t *v, const gpopup_t *plot)
{
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    draw_topbar(u8g2, v);
    graph_popup_draw(u8g2, plot);
    if (v->curve_type_code) draw_curve_type_over_plot(u8g2, v->curve_type_code);
}
