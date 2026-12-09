#include "display_draw.h"

void display_draw_frame_dotted(u8g2_t *u8g2, uint8_t x, uint8_t y, uint8_t w, uint8_t h)
{
    for (uint8_t i = 0; i < w; i += 2u) {
        u8g2_DrawPixel(u8g2, (uint8_t)(x + i), y);
        u8g2_DrawPixel(u8g2, (uint8_t)(x + i), (uint8_t)(y + h - 1u));
    }
    for (uint8_t j = 0; j < h; j += 2u) {
        u8g2_DrawPixel(u8g2, x, (uint8_t)(y + j));
        u8g2_DrawPixel(u8g2, (uint8_t)(x + w - 1u), (uint8_t)(y + j));
    }
}
