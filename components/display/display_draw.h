#pragma once

#include "u8g2.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DISPLAY_WIDTH          128
#define DISPLAY_HEIGHT          64
#define DISPLAY_HEADER_LINE_Y   15
#define DISPLAY_HINT_STRIP_Y    57

enum {
    DRAW_COLOR_CLEAR = 0,
    DRAW_COLOR_SET   = 1,
    DRAW_COLOR_XOR   = 2,
};

enum {
    FONT_MODE_SOLID       = 0,
    FONT_MODE_TRANSPARENT = 1,
};

typedef struct {
    uint8_t first;
    uint8_t end;
} display_list_window_t;

display_list_window_t display_list_window_at_cursor(uint8_t cursor, uint8_t count,
                                                    uint8_t visible_rows);
void display_draw_header_scroll_arrows(u8g2_t *u8g2, bool more_above, bool more_below);

void display_draw_frame_dotted(u8g2_t *u8g2, uint8_t x, uint8_t y, uint8_t w, uint8_t h);

#ifdef __cplusplus
}
#endif
