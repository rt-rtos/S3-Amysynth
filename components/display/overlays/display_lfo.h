#pragma once
#include "u8g2.h"
#include "display_seq.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    LFO_FLD_FIRST_TARGET = 0,
    LFO_FLD_WAVE = LFO_FLD_FIRST_TARGET + LFO_TARGET_COUNT,
    LFO_FLD_RATE,
    LFO_FLD_DEPTH,
    LFO_FLD_FLT_OCT,
    LFO_FLD_WOB_RATE,
    LFO_FLD_WOB_DEPTH,
    LFO_FLD_WOB_REACH,
    LFO_FLD_ENABLE,
    LFO_FLD_COUNT,
};

#define LFO_VISIBLE_TARGETS  5

typedef enum { LFO_PAGE_LFO1, LFO_PAGE_LFO2 } lfo_page_t;

typedef struct {
    seq_lfo_t   lfo;
    lfo_page_t  page;
    uint8_t     other_lfo_targets;
    bool        lfo2_authored;
    bool        lfo2_enabled;
    bool        lfo2_supported;
    bool        patch_lfo_replaced;
    uint8_t     cursor;
    uint8_t     first_visible_target;
    bool        editing;
    uint8_t     layer_idx;
    uint8_t     track_idx;
    char        settings_source_badge[4];
    const char *voice_label;
    bool        wobble_applies;
    float       filter_swing_lo_hz;
    float       filter_swing_hi_hz;
} lfo_view_t;

void lfo_view_draw(u8g2_t *u8g2, const lfo_view_t *v);

#ifdef __cplusplus
}
#endif
