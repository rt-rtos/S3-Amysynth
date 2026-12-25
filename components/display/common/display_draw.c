#include "display_draw.h"

display_list_window_t display_list_window_at_cursor(uint8_t cursor, uint8_t count,
                                                    uint8_t visible_rows)
{
    display_list_window_t window = { 0 };
    if (cursor >= visible_rows) window.first = (uint8_t)(cursor - (visible_rows - 1));
    window.end = (uint8_t)(window.first + visible_rows);
    if (window.end > count) window.end = count;
    return window;
}

void display_draw_header_scroll_arrows(u8g2_t *u8g2, bool more_above, bool more_below)
{
    if (more_above) u8g2_DrawTriangle(u8g2, 112, 2, 108, 8, 116, 8);
    if (more_below) u8g2_DrawTriangle(u8g2, 118, 2, 126, 2, 122, 8);
}

void display_draw_frame_dotted(u8g2_t *u8g2, uint8_t x, uint8_t y, uint8_t w, uint8_t h)
{
    uint8_t right  = (uint8_t)(x + w - 1u);
    uint8_t bottom = (uint8_t)(y + h - 1u);
    for (uint8_t dx = 0; dx < w; dx += 2u) {
        u8g2_DrawPixel(u8g2, (uint8_t)(x + dx), y);
        u8g2_DrawPixel(u8g2, (uint8_t)(x + dx), bottom);
    }
    for (uint8_t dy = 0; dy < h; dy += 2u) {
        u8g2_DrawPixel(u8g2, x, (uint8_t)(y + dy));
        u8g2_DrawPixel(u8g2, right, (uint8_t)(y + dy));
    }
}
