#pragma once

#include "u8g2.h"
#include "display_draw.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define HEADER_BASELINE 8
#define TEXT_X          2
#define TEXT_PAD        2
#define TEXT_ASCENT     8

static inline uint8_t text_width(u8g2_t *u8g2, const char *text)
{
    return (uint8_t)u8g2_GetStrWidth(u8g2, text);
}

static inline void draw_header_rule(u8g2_t *u8g2)
{
    u8g2_DrawHLine(u8g2, 0, DISPLAY_HEADER_LINE_Y, DISPLAY_WIDTH);
}

static inline void draw_inverted_text(u8g2_t *u8g2, uint8_t x, uint8_t baseline,
                                      const char *text, uint8_t box_h)
{
    u8g2_DrawBox(u8g2, x - TEXT_PAD, baseline - TEXT_ASCENT,
                 text_width(u8g2, text) + 2 * TEXT_PAD, box_h);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    u8g2_DrawStr(u8g2, x, baseline, text);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static inline void draw_row_marker(u8g2_t *u8g2, uint8_t baseline)
{
    u8g2_DrawTriangle(u8g2, 0, baseline - 6, 0, baseline - 1, 3, baseline - 3);
}

static inline void draw_banner(u8g2_t *u8g2, uint8_t top, const char *text)
{
    const uint8_t max_text_w    = DISPLAY_WIDTH - 2 * TEXT_PAD;
    const uint8_t banner_h      = 13;
    const uint8_t text_baseline = top + 9;

    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    uint8_t text_w = text_width(u8g2, text);
    if (text_w > max_text_w) text_w = max_text_w;
    uint8_t banner_w = text_w + 2 * TEXT_PAD;
    uint8_t x = (DISPLAY_WIDTH - banner_w) / 2;

    u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    u8g2_DrawBox(u8g2, x, top, banner_w, banner_h);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_DrawRFrame(u8g2, x, top, banner_w, banner_h, 2);
    u8g2_DrawStr(u8g2, x + TEXT_PAD, text_baseline, text);
}

static inline void format_signed(char *out, size_t size, int value)
{
    snprintf(out, size, value != 0 ? "%+d" : "%d", value);
}
