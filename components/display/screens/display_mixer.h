#pragma once

#include "u8g2.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIXER_VIS_ROWS   5
#define MIXER_NO_CURSOR  0xFFu
#define MIXER_NO_FADE    0xFFu
#define MIXER_NO_DRUM    0xFFu

enum {
    MIXER_FOCUS_NONE = 0,
    MIXER_FOCUS_LEVEL,
    MIXER_FOCUS_QUICK1,
    MIXER_FOCUS_QUICK2,
    MIXER_FOCUS_ROW,
};

typedef struct {
    char    name[5];
    uint8_t drum_track;
    uint8_t level_pct;
    uint8_t fade_to_pct;
    bool    muted_in_mixer;
    bool    muted_outside_mixer;
    bool    has_level;
    bool    has_mute;
    char    quick1_text[5], quick2_text[5];
    char    setting_text[8];
    uint8_t link_group;
} mixer_view_row_t;

typedef struct {
    char    title[12];
    char    clock[9];
    uint8_t row_count;
    uint8_t cursor;
    uint8_t focus;
    bool    editing;
    bool    more_above, more_below;
    mixer_view_row_t rows[MIXER_VIS_ROWS];
} mixer_view_t;

void display_mixer_draw_frame(u8g2_t *u8g2, const mixer_view_t *view);

#ifdef __cplusplus
}
#endif
