#pragma once

#include "u8g2.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    WT_CUR_SHAPE = 0,
    WT_CUR_WIDTH,
    WT_CUR_BRIGHT,
    WT_CUR_SYNC,
    WT_CUR_PEAK,
    WT_CUR_HARMONICS,
    WT_CUR_COUNT,
};
#define WT_CELL_LEN       8
#define WT_VIEW_KEYFRAMES 3
#define WT_VIEW_TAB_SCAN  WT_VIEW_KEYFRAMES
#define WT_VIEW_FRAMES    64
#define WT_VIEW_MID_FRAME 32
#define WT_VIEW_HARMONICS 63
#define WT_VIEW_POINTS    128
#define WT_VIEW_SCAN_WAVE 0

typedef struct {
    uint8_t  cursor;
    bool     editing;
    uint8_t  tab;
    uint8_t  frame;
    char     frame_txt[4];
    bool     spectrum;
    uint8_t  harmonic_count;
    uint8_t  harmonic_half_db_down[WT_VIEW_HARMONICS];
    uint32_t table_generation;
    char     cells[WT_CUR_COUNT][WT_CELL_LEN];
    int8_t   wave[WT_VIEW_KEYFRAMES][WT_VIEW_POINTS];
} wt_view_t;

void display_wt_draw_frame(u8g2_t *u8g2, const wt_view_t *view);

#ifdef __cplusplus
}
#endif
