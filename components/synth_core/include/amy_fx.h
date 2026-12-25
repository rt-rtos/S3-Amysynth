#pragma once

#include <stdint.h>
#include <stdbool.h>

#include "fx_bus.h"
#include "note_div.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FX_PARAM_UNSET  INT16_MIN

#define FX_ECHO_MAX_MS               1365
#define FX_CHORUS_DELAY_MIN_SAMPLES  16
#define FX_CHORUS_DELAY_MAX_SAMPLES  512
#define FX_BUS_LEVEL_MAX_PCT         200

enum {
    FX_DIST_STAGE_CLIP  = 1u << 0,
    FX_DIST_STAGE_FOLD  = 1u << 1,
    FX_DIST_STAGE_CRUSH = 1u << 2,
};

typedef struct {
    int8_t  eq_low_db;
    int8_t  eq_mid_db;
    int8_t  eq_high_db;
    uint8_t echo_level_pct;
    uint8_t chorus_level_pct;
    uint8_t reverb_level_pct;
    int16_t echo_delay_ms;
    int16_t echo_feedback_pct;
    int16_t echo_tone_pct;
    bool    echo_sync;
    uint8_t echo_div;
    int16_t reverb_liveness_pct;
    int16_t reverb_damping_pct;
    int16_t reverb_xover_hz;
    int16_t chorus_rate_centihz;
    int16_t chorus_depth_pct;
    int16_t chorus_delay_samples;
    uint8_t bus_dist_stage_mask;
    uint8_t bus_dist_drive;
    uint8_t bus_dist_bits;
    uint8_t bus_dist_rate;
    uint8_t bus_dist_mix_pct;
    uint8_t level_pct;
} fx_state_t;

extern fx_state_t amy_fx_bus_state[FX_BUS_COUNT];
extern bool amy_fx_patches_may_change_bus_fx;

#define AMY_FX_MASTER_VOLUME_DEFAULT             1.0f
#define AMY_FX_PATCHES_MAY_CHANGE_BUS_FX_DEFAULT false

void amy_fx_init(void);
void amy_fx_end_due_tail_drains(void);
void amy_fx_bus_file_defaults(fx_state_t *defaults);

void amy_fx_push_eq(uint8_t bus);
void amy_fx_push_echo(uint8_t bus);
void amy_fx_push_chorus(uint8_t bus);
void amy_fx_push_reverb(uint8_t bus);
void amy_fx_push_dist(uint8_t bus);
void amy_fx_push_bus(uint8_t bus);

void amy_fx_restore_bus_of_synth(uint8_t synth);
void amy_fx_restore_all_buses(void);

float amy_fx_echo_time_ms(uint8_t bus);
void  amy_fx_on_tempo_change(void);
void  amy_fx_begin_tail_drain(uint8_t bus);

void amy_fx_set_bus_split(fx_group_t g, bool on);
void amy_fx_apply_routing(void);
void amy_fx_apply_bounced_sources_routing(void);

void  amy_fx_set_master_volume(float volume);
float amy_fx_get_master_volume(void);
void  amy_fx_set_bus_level(uint8_t bus, uint8_t percent);

/* Render task, before AMY's mixdown of the same block: must equal its bus gain ramp. */
void amy_fx_predict_mixdown_gain_ramp(uint8_t bus, int32_t *gain_before_first_frame,
                                      int32_t *gain_step_per_frame);

#ifdef __cplusplus
}
#endif
