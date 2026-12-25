#include "display_hint.h"
#include "display_draw.h"

#define HINT_STRIP_H   (DISPLAY_HEIGHT - DISPLAY_HINT_STRIP_Y)
#define HINT_BASELINE  (DISPLAY_HEIGHT - 1)

void display_hint_draw(u8g2_t *u8g2, const char *text)
{
    if (u8g2 == NULL) {
        return;
    }

    u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    u8g2_DrawBox(u8g2, 0, DISPLAY_HINT_STRIP_Y, DISPLAY_WIDTH, HINT_STRIP_H);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);

    if (text != NULL && text[0] != '\0') {
        u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
        u8g2_DrawStr(u8g2, 1, HINT_BASELINE, text);
    }
}
