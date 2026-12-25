#pragma once

#include "priv_display_widgets.h"
#include <stdbool.h>

#define POPUP_FIRST_BASELINE 24
#define POPUP_ROW_PITCH      9

static inline uint8_t popup_row_baseline(uint8_t row)
{
    return POPUP_FIRST_BASELINE + row * POPUP_ROW_PITCH;
}

static inline void draw_popup_title(u8g2_t *u8g2, const char *title)
{
    u8g2_DrawStr(u8g2, TEXT_X, HEADER_BASELINE, title);
    draw_header_rule(u8g2);
}

static inline void draw_popup_row(u8g2_t *u8g2, uint8_t row, const char *label,
                                  const char *value, bool selected, bool editing)
{
    const uint8_t text_x   = 6;
    const uint8_t baseline = popup_row_baseline(row);

    char text[26];
    snprintf(text, sizeof(text), "%-8s: %s", label, value);
    if (selected && editing) {
        draw_inverted_text(u8g2, text_x, baseline, text, POPUP_ROW_PITCH);
        return;
    }
    u8g2_DrawStr(u8g2, text_x, baseline, text);
    if (selected) draw_row_marker(u8g2, baseline);
}
