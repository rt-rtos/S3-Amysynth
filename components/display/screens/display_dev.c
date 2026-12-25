#include "display_dev.h"
#include "display_draw.h"
#include <stdio.h>

#define DEV_TITLE_Y        8
#define DEV_FIRST_ROW      25
#define DEV_ROW_H          12
#define DEV_VIS_ROWS       3
#define DEV_TEXT_X         8
#define DEV_EDIT_TEXT_X    2

static void dev_draw_row(u8g2_t *u8g2, uint8_t baseline, const dev_row_view_t *row,
                         bool selected, bool editing)
{
    char text[30];
    if (row->value[0] != '\0') {
        snprintf(text, sizeof(text), "%-12s: %s", row->label, row->value);
    } else {
        snprintf(text, sizeof(text), "%s", row->label);
    }

    if (selected && editing) {
        uint8_t box_w = (uint8_t)(u8g2_GetStrWidth(u8g2, text) + 2 * DEV_EDIT_TEXT_X);
        u8g2_DrawBox(u8g2, 0, (uint8_t)(baseline - 8), box_w, DEV_ROW_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
        u8g2_DrawStr(u8g2, DEV_EDIT_TEXT_X, baseline, text);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
        return;
    }
    u8g2_DrawStr(u8g2, DEV_TEXT_X, baseline, text);
    if (selected) {
        u8g2_DrawTriangle(u8g2, 0, (int16_t)(baseline - 6),
                                0, (int16_t)(baseline - 1),
                                3, (int16_t)(baseline - 3));
    }
}

void display_dev_draw_frame(u8g2_t *u8g2, const dev_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);

    char title[24];
    snprintf(title, sizeof(title), "DEV %s",
             (view && view->title) ? view->title : "");
    u8g2_DrawStr(u8g2, 2, DEV_TITLE_Y, title);
    u8g2_DrawHLine(u8g2, 0, DISPLAY_HEADER_LINE_Y, DISPLAY_WIDTH);

    if (view == NULL) return;

    uint8_t count = (view->count <= DEV_VIEW_MAX_ROWS) ? view->count : DEV_VIEW_MAX_ROWS;
    display_list_window_t window = display_list_window_at_cursor(view->cursor, count, DEV_VIS_ROWS);
    for (uint8_t i = window.first; i < window.end; i++) {
        uint8_t baseline = (uint8_t)(DEV_FIRST_ROW + (i - window.first) * DEV_ROW_H);
        dev_draw_row(u8g2, baseline, &view->rows[i], view->cursor == i, view->editing);
    }
    display_draw_header_scroll_arrows(u8g2, window.first > 0, window.end < count);
}
