#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "synth_slots.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CLIP_SLOT_NONE 0xFFu
#define US_PER_MINUTE  60000000u

typedef enum {
    CLIP_SLOT_EMPTY = 0,
    CLIP_SLOT_ALLOCATED,
    CLIP_SLOT_CLEARING,
} clip_slot_state_t;

typedef enum {
    CLIP_TEMPO_STRETCH = 0,
    CLIP_TEMPO_VARI,
    CLIP_TEMPO_COUNT
} clip_tempo_mode_t;

_Static_assert(CLIP_TEMPO_STRETCH == 0 && CLIP_TEMPO_VARI == 1, "projects store these numbers");

typedef struct {
    uint8_t           level_pct;
    clip_tempo_mode_t tempo_mode;
} clip_player_params_t;

typedef struct {
    uint8_t  bars;
    uint32_t loop_frames;
    uint32_t block_padded_frames;
} clip_length_t;

static inline uint8_t clip_channels(bool stereo)
{
    return stereo ? 2u : 1u;
}

static inline uint32_t clip_length_bytes(const clip_length_t *length, bool stereo)
{
    return length->block_padded_frames * clip_channels(stereo) * (uint32_t)sizeof(int16_t);
}

void clip_player_params_default(clip_player_params_t *out);

void clip_player_init(void);
void clip_player_service(void);

clip_slot_state_t clip_player_slot_state(uint8_t slot);
uint8_t           clip_player_first_empty_slot(void);
uint32_t          clip_player_pool_bytes_used(void);

bool     clip_player_get_unmuted(uint8_t slot);
void     clip_player_set_unmuted(uint8_t slot, bool unmuted);
uint8_t  clip_player_get_level(uint8_t slot);
void     clip_player_set_level(uint8_t slot, uint8_t pct);
clip_tempo_mode_t clip_player_get_tempo_mode(uint8_t slot);
void     clip_player_set_tempo_mode(uint8_t slot, clip_tempo_mode_t mode);
void     clip_player_clear(uint8_t slot);

uint32_t clip_player_amy_us_per_tick(uint16_t bpm);
void     clip_player_on_tempo_change(uint16_t bpm);
void     clip_player_on_transport(bool playing);

int16_t *clip_player_allocate_slot(uint8_t slot, const clip_length_t *length, bool stereo,
                                   uint32_t recorded_us_per_tick);
bool     clip_player_shrink_slot_in_place(uint8_t slot, const clip_length_t *length);
void     clip_player_schedule_start(uint8_t slot, uint32_t tick);
void     clip_player_begin_clearing(uint8_t slot);

void     clip_player_unload_cleared_after_amy_update(void);
void     clip_player_check_drift_after_amy_update(void);

#ifdef __cplusplus
}
#endif
