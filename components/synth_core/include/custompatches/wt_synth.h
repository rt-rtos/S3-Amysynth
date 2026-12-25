#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WT_FRAMES          64
#define WT_FRAME_SAMPLES   256
#define WT_TABLE_SAMPLES   ((uint32_t)WT_FRAMES * WT_FRAME_SAMPLES)
#define WT_MID_FRAME       32
#define WT_PREVIEW_POINTS  128
#define WT_HARMONICS_MAX   63

enum {
    WT_KEYFRAME_A = 0,
    WT_KEYFRAME_MID,
    WT_KEYFRAME_B,
    WT_KEYFRAME_COUNT,
};

#define WT_SHAPE_SAW           0
#define WT_SHAPE_SQUARE        100
#define WT_WIDTH_PCT_MIN       10
#define WT_WIDTH_PCT_MAX       90
#define WT_BRIGHT_MAX          10
#define WT_SYNC_TENTHS_MIN     10
#define WT_SYNC_TENTHS_MAX     80
#define WT_PEAK_OFF            0
#define WT_PEAK_HARMONIC_MIN   2
#define WT_PEAK_HARMONIC_MAX   WT_HARMONICS_MAX

#define WT_HARMONIC_LIMIT_COUNT   3
#define WT_HARMONIC_LIMIT_MOST    0
#define WT_HARMONIC_LIMIT_DEFAULT 1
#define WT_HARMONIC_LIMIT_FEWEST  (WT_HARMONIC_LIMIT_COUNT - 1)

#define WT_HALF_DB_SILENT      255

typedef struct {
    uint8_t shape[WT_KEYFRAME_COUNT];
    uint8_t width_pct[WT_KEYFRAME_COUNT];
    uint8_t bright[WT_KEYFRAME_COUNT];
    uint8_t sync_ratio_tenths[WT_KEYFRAME_COUNT];
    uint8_t peak_harmonic[WT_KEYFRAME_COUNT];
    uint8_t harmonic_limit_index;
} wt_params_t;

typedef struct {
    int8_t wave[WT_KEYFRAME_COUNT][WT_PREVIEW_POINTS];
} wt_keyframe_previews_t;

void wt_params_default(wt_params_t *p);

void wt_params_clamp(wt_params_t *p);

void wt_params_blend_mid(wt_params_t *p);

uint8_t wt_synth_harmonic_count(uint8_t harmonic_limit_index);

uint8_t wt_synth_highest_unaliased_note(uint8_t harmonic_limit_index);

void wt_synth_build_frames(const wt_params_t *clamped, uint8_t first, uint8_t count, float *table);

const int16_t *wt_synth_finish_in_place(float *table, wt_keyframe_previews_t *previews);

void wt_synth_frame_preview(const int16_t *frame, int8_t out[WT_PREVIEW_POINTS]);

void wt_synth_frame_harmonics(const int16_t *frame, uint8_t count, uint8_t *half_db_below_full);

#ifdef __cplusplus
}
#endif
