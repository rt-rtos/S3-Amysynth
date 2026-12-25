#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "custompatches/wt_synth.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WT_BUILDER_PRESET_NONE 0xFFFFu

typedef enum {
    WT_FIELD_SHAPE = 0,
    WT_FIELD_WIDTH,
    WT_FIELD_BRIGHT,
    WT_FIELD_SYNC,
    WT_FIELD_PEAK,
    WT_FIELD_HARMONIC_LIMIT,
} wt_field_t;

bool wt_builder_init(void);

void wt_builder_set_field(wt_field_t field, uint8_t keyframe, uint8_t value);

void wt_builder_set_params(const wt_params_t *p);
void wt_builder_get_params(wt_params_t *out);

void wt_builder_copy_to_next_keyframe(uint8_t from);
void wt_builder_reset_keyframe(uint8_t keyframe);
void wt_builder_blend_mid(void);

uint16_t wt_builder_preset(void);

void wt_builder_service(void);

uint32_t wt_builder_generation(void);
void wt_builder_keyframe_previews(wt_keyframe_previews_t *out);
void wt_builder_frame_preview(uint8_t frame, int8_t out[WT_PREVIEW_POINTS]);
void wt_builder_frame_harmonics(uint8_t frame, uint8_t count, uint8_t *half_db_below_full);

#ifdef __cplusplus
}
#endif
