#include "display_menu.h"
#include "display_draw.h"

#define MENU_TITLE_Y         8
#define MENU_FIRST_ROW       25
#define MENU_ROW_H           12
#define MENU_ROW_ASCENT      9
#define MENU_VIS_ROWS        3
#define MENU_LABEL_X         2
#define MENU_VALUE_RIGHT_X   126
#define MENU_VALUE_PAD       2

_Static_assert(MENU_FIRST_ROW - MENU_ROW_ASCENT > DISPLAY_HEADER_LINE_Y, "rows start below the header");
_Static_assert(MENU_FIRST_ROW - MENU_ROW_ASCENT + MENU_VIS_ROWS * MENU_ROW_H <= DISPLAY_HINT_STRIP_Y,
               "rows end above the hint strip");

static void draw_value(u8g2_t *u8g2, uint8_t baseline, const char *value, bool framed)
{
    uint8_t w = (uint8_t)u8g2_GetStrWidth(u8g2, value);
    uint8_t x = (w < MENU_VALUE_RIGHT_X - MENU_LABEL_X) ? (uint8_t)(MENU_VALUE_RIGHT_X - w)
                                                        : MENU_LABEL_X;
    if (framed) {
        u8g2_DrawFrame(u8g2, (uint8_t)(x - MENU_VALUE_PAD), (uint8_t)(baseline - MENU_ROW_ASCENT),
                       (uint8_t)(w + 2 * MENU_VALUE_PAD), MENU_ROW_H);
    }
    u8g2_DrawStr(u8g2, x, baseline, value);
}

static void draw_row(u8g2_t *u8g2, uint8_t baseline, const menu_item_view_t *item,
                     bool selected, bool editing)
{
    if (selected) {
        u8g2_DrawBox(u8g2, 0, (uint8_t)(baseline - MENU_ROW_ASCENT), DISPLAY_WIDTH, MENU_ROW_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    }
    u8g2_DrawStr(u8g2, MENU_LABEL_X, baseline, item->label);
    if (item->value[0] != '\0') draw_value(u8g2, baseline, item->value, selected && editing);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

void display_menu_draw_frame_titled(u8g2_t *u8g2, const char *title,
                                    const menu_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    u8g2_DrawStr(u8g2, 2, MENU_TITLE_Y, title ? title : "MENU");
    u8g2_DrawHLine(u8g2, 0, DISPLAY_HEADER_LINE_Y, DISPLAY_WIDTH);

    if (view == NULL || view->count == 0) return;

    display_list_window_t window = display_list_window_at_cursor(view->cursor, view->count, MENU_VIS_ROWS);
    for (uint8_t i = window.first; i < window.end; i++) {
        uint8_t baseline = (uint8_t)(MENU_FIRST_ROW + (i - window.first) * MENU_ROW_H);
        draw_row(u8g2, baseline, &view->items[i], i == view->cursor, view->editing);
    }
    display_draw_header_scroll_arrows(u8g2, window.first > 0, window.end < view->count);
}
