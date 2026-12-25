#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "amy.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CLIP_BOUNCE_IDLE = 0,
    CLIP_BOUNCE_ARMED,
    CLIP_BOUNCE_RECORDING,
    CLIP_BOUNCE_TAIL,
    CLIP_BOUNCE_READY,
} clip_bounce_state_t;

#define CLIP_BOUNCE_MAX_BARS 16u
#define CLIP_BOUNCE_MAX_BARS_CHOICE_COUNT 5
extern const uint8_t clip_bounce_max_bars_choices[CLIP_BOUNCE_MAX_BARS_CHOICE_COUNT];

typedef enum {
    CLIP_TAIL_NONE = 0,
    CLIP_TAIL_BEAT,
    CLIP_TAIL_BAR,
    CLIP_TAIL_COUNT
} clip_tail_t;

_Static_assert(CLIP_TAIL_NONE == 0 && CLIP_TAIL_BEAT == 1 && CLIP_TAIL_BAR == 2, "projects store these numbers");

typedef enum {
    CLIP_SOURCES_MUTED = 0,
    CLIP_SOURCES_CLEARED,
    CLIP_SOURCES_AFTER_COUNT
} clip_sources_after_t;

_Static_assert(CLIP_SOURCES_MUTED == 0 && CLIP_SOURCES_CLEARED == 1, "projects store these numbers");

typedef struct {
    uint8_t              max_bars;
    bool                 stereo;
    clip_tail_t          tail;
    clip_sources_after_t sources_after;
} clip_bounce_settings_t;

void clip_bounce_settings_default(clip_bounce_settings_t *out);

void clip_bounce_init(void);
clip_bounce_state_t clip_bounce_get_state(void);

void clip_bounce_get_settings(clip_bounce_settings_t *out);
void clip_bounce_set_settings(const clip_bounce_settings_t *settings);
uint32_t clip_bounce_bytes_for(const clip_bounce_settings_t *settings);
bool     clip_bounce_fits(const clip_bounce_settings_t *settings);

bool     clip_bounce_start(uint8_t slot);
bool     clip_bounce_stop(void);
void     clip_bounce_cancel(void);

void     clip_bounce_request_undo(void);
void     clip_bounce_discard_undo(void);
void     clip_bounce_on_layer_deleted(uint8_t deleted_layer);

uint8_t  clip_bounce_target_slot(void);
uint8_t  clip_bounce_bars_total(void);
uint8_t  clip_bounce_bars_done(void);
bool     clip_bounce_stop_is_pending(void);

typedef uint8_t clip_replaced_layers_mask_t;
clip_replaced_layers_mask_t clip_bounce_service(void);

void clip_bounce_bus_hook(uint16_t bus, SAMPLE *buf, uint16_t len);

void clip_bounce_after_amy_update(const int16_t *synth_output_stereo, uint16_t frames);

#ifdef __cplusplus
}
#endif
