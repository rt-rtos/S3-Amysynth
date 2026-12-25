#pragma once

#include "u8g2.h"
#include "display_draw.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DROP_VIEW_COLS   15
#define DROP_VIEW_ROWS   8
#define DROP_VIEW_CELL_W 8
#define DROP_VIEW_CELL_H 6
#define DROP_VIEW_X0     ((DISPLAY_WIDTH - DROP_VIEW_COLS * DROP_VIEW_CELL_W) / 2)
#define DROP_VIEW_Y0     16
#define DROP_VIEW_CELLS  (DROP_VIEW_COLS * DROP_VIEW_ROWS)
#define DROP_VIEW_SEGS   16
#define DROP_VIEW_BALLS  8

typedef enum {
    DROP_CUR_ENABLE,
    DROP_CUR_FOCUS,
    DROP_CUR_ROOT,
    DROP_CUR_SCALE,
    DROP_CUR_BARS,
    DROP_CUR_SEED,
    DROP_CUR_RATE,
    DROP_CUR_DEGREES_PER_ROW,
    DROP_CUR_BOUNCE,
    DROP_CUR_CELL0,
    DROP_CUR_COUNT = DROP_CUR_CELL0 + DROP_VIEW_CELLS,
} drop_cursor_stop_t;

typedef struct {
    uint8_t col, row;
    uint8_t angle;
    uint8_t type;
    uint8_t split_left_percent;
} drop_view_seg_t;

typedef struct {
    bool        enabled;
    bool        muted;
    uint8_t     focus;
    uint16_t    patch;
    bool        patch_select;
    const char *patch_name;
    char        root_name[4];
    const char *scale_str;
    uint8_t     degrees_per_row;
    const char *rate_str;
    uint8_t     loop_bars;
    uint16_t    seed16;
    bool        seed_frozen;
    uint8_t     bounce_q8;
    uint8_t     seg_count;
    drop_view_seg_t segs[DROP_VIEW_SEGS];
    uint8_t     jackpot[(DROP_VIEW_CELLS + 7) / 8];
    uint8_t     ball_count;
    struct { uint8_t x, y; } balls[DROP_VIEW_BALLS];
    uint8_t     spawn_col;
    uint8_t     cursor;
    bool        editing;
    const char *banner;
} drop_view_t;

void display_drop_draw_frame(u8g2_t *u8g2, const drop_view_t *view);

#ifdef __cplusplus
}
#endif
