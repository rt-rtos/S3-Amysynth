#pragma once

#include "u8g2.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TICKLANE_MAX_COLS  16
#define TICKLANE_MAX_MARKS 8
#define TICKLANE_CARET_H   3

typedef struct {
    uint8_t cols;
    int8_t  value_min, value_max;
    uint8_t n_marks;
    struct { uint8_t col; int8_t value; bool dim; } marks[TICKLANE_MAX_MARKS];
    bool    column_blocked[TICKLANE_MAX_COLS];
    uint8_t cursor_col;
    bool    cursor_flash;
} ticklane_view_t;
_Static_assert(_Alignof(ticklane_view_t) == 1, "hashed byte for byte, so no padding");

void display_ticklane_draw(u8g2_t *u8g2, int x, int y, int col_pitch, int row_pitch,
                           const ticklane_view_t *view);

#ifdef __cplusplus
}
#endif
