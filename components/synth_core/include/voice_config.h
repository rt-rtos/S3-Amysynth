#pragma once

#include "sdkconfig.h"
#include "seq_model.h"
#include "param_range.h"
#include "lfo_targets.h"
#include <stdbool.h>
#include <stdint.h>

#define VOICE_AMP_DB_PER_MOD_UNIT       60.0f

#define VOICE_LFO_DEPTH_FILTER_OCT      3.0f
#define VOICE_LFO_DEPTH_PITCH_OCT       (1.0f / 12.0f)
#define VOICE_LFO_AMP_SWING_EACH_WAY_DB 15.0f
#define VOICE_LFO_DEPTH_AMP             (VOICE_LFO_AMP_SWING_EACH_WAY_DB / VOICE_AMP_DB_PER_MOD_UNIT)
#define VOICE_LFO_DEPTH_SCAN            0.5f
#define VOICE_LFO_DEPTH_PAN             0.5f
#define VOICE_LFO_DEPTH_DIST_DRIVE_OCT  2.0f
#define VOICE_LFO_DEPTH_DIST_MIX        0.5f

#define VOICE_LFO_FILTER_QUARTER_OCTAVES_MAX 16u

static inline float voice_lfo_filter_octaves(const seq_lfo_t *lfo)
{
    uint8_t quarter_octaves = lfo->filter_quarter_octaves;
    bool    follows_depth   = quarter_octaves == LFO_FILTER_QUARTER_OCTAVES_FROM_DEPTH;
    if (follows_depth) return ((float)lfo->depth / 100.0f) * VOICE_LFO_DEPTH_FILTER_OCT;
    if (quarter_octaves > VOICE_LFO_FILTER_QUARTER_OCTAVES_MAX)
        quarter_octaves = VOICE_LFO_FILTER_QUARTER_OCTAVES_MAX;
    return 0.25f * (float)quarter_octaves;
}

#define VOICE_WOB_MAX_DIP_DB        9u
#define VOICE_WOB_SWING_EACH_WAY_DB ((float)VOICE_WOB_MAX_DIP_DB / 2.0f)
#define VOICE_WOB_DEPTH_AMP         (VOICE_WOB_SWING_EACH_WAY_DB / VOICE_AMP_DB_PER_MOD_UNIT)
#define VOICE_WOB_DEPTH_RATE_OCT    1.0f

uint8_t voice_wob_depth_to_db(uint8_t wob_depth_pct);
uint8_t voice_wob_db_to_depth(uint8_t dip_db);

#define VOICE_ENV_ATTACK_MIN_MS   2u
#define VOICE_ENV_RELEASE_MIN_MS  5u
#define VOICE_ENV_TIME_MAX_MS     60000u
#define VOICE_ENV_SUSTAIN_MAX_PCT 100u

static const param_range_t PARAM_RANGE_ENV_ATTACK_MS = {
    (float)VOICE_ENV_ATTACK_MIN_MS, (float)VOICE_ENV_TIME_MAX_MS, PARAM_LOG };
static const param_range_t PARAM_RANGE_ENV_DECAY_MS = {
    0.0f, (float)VOICE_ENV_TIME_MAX_MS, PARAM_LOG };
static const param_range_t PARAM_RANGE_ENV_RELEASE_MS = {
    (float)VOICE_ENV_RELEASE_MIN_MS, (float)VOICE_ENV_TIME_MAX_MS, PARAM_LOG };
static const param_range_t PARAM_RANGE_ENV_SUSTAIN_PCT = {
    0.0f, (float)VOICE_ENV_SUSTAIN_MAX_PCT, PARAM_LIN };

#define VOICE_CUTOFF_MIN_HZ 65.0f
#define VOICE_CUTOFF_MAX_HZ 16000.0f
#define VOICE_FILTER_Q_MIN  0.51f
#define VOICE_FILTER_Q_MAX  8.0f

static const param_range_t PARAM_RANGE_CUTOFF_HZ = {
    VOICE_CUTOFF_MIN_HZ, VOICE_CUTOFF_MAX_HZ, PARAM_LOG };
static const param_range_t PARAM_RANGE_Q = {
    VOICE_FILTER_Q_MIN, VOICE_FILTER_Q_MAX, PARAM_LIN };

#define GLIDE_MAX_MS 100u

static const param_range_t PARAM_RANGE_GLIDE_MS = {
    0.0f, (float)GLIDE_MAX_MS, PARAM_LIN };

#define VOICE_BASE_OSC      0
#define VOICE_BASE_OSC_MASK 0x01u

#define VOICE_KS_FEEDBACK_DEFAULT 0.998f
#define KS_PLUCK_DUTY_CENTER      0.5f
#define KS_PLUCK_DUTY_OFFSET_MAX  0.5f

void voice_params_init_defaults(voice_params_t *vp);
void voice_params_clamp(voice_params_t *vp);

#if CONFIG_SEQ_LFO_SHARED
#define VOICE_NATIVE_LFO_OSCS 0u
#else
#define VOICE_NATIVE_LFO_OSCS 2u
#endif

#define VOICE_WT_PRESET_NONE (-1)

typedef struct {
    uint8_t  synth;
    uint8_t  num_voices;
    uint8_t  oscs_per_voice;
    uint16_t wave;
    float    amp_const;
    float    amp_vel;
    bool     ks_feedback_authored;
    float    ks_feedback;
    float    ks_pluck_duty_offset;
    int16_t  wt_preset;
    const voice_unison_t *unison;
} voice_wave_cfg_t;

void voice_reset_pool(uint8_t synth, uint16_t num_voices, uint8_t oscs_per_voice);
void voice_silence_oscs(uint8_t synth, uint8_t first, uint8_t end);
void voice_build_wave(const voice_wave_cfg_t *cfg);

voice_unison_t voice_unison_defaults(void);
voice_unison_t voice_unison_clamped(const voice_unison_t *unison, uint8_t min_count);
uint8_t voice_unison_stack_notes(uint8_t stack);
uint8_t voice_unison_oscs_per_voice(uint8_t copies, bool stereo);
uint8_t voice_unison_audible_osc_mask(uint8_t copies, bool stereo);
float   voice_unison_osc_level(const voice_unison_t *u, uint8_t osc, uint8_t copies);

static inline bool voice_unison_osc_layout_differs(uint8_t old_copies, bool old_stereo,
                                                   uint8_t copies, bool stereo)
{
    return copies != old_copies || (copies > 1u && stereo != old_stereo);
}

/* u->count and u->stereo must be the ones the voice was built with; changing either takes a rebuild. */
void voice_push_unison_in_place(uint8_t synth, uint16_t patch, const voice_unison_t *u,
                                float base_amp);

void voice_dist_clamp(seq_dist_t *dist);
void voice_apply_dist_base_osc(uint8_t synth, const seq_dist_t *dist);
void voice_apply_dist_osc(uint8_t synth, uint8_t osc, const seq_dist_t *dist);
void voice_push_software_lfo_to_dist(uint8_t synth, const seq_dist_t *base,
                                     const seq_lfo_t *lfo, float lfo_value);

#define VOICE_LFO_SLOT_REPLACING_PATCH_LFO 0u
#define VOICE_LFO_SLOT_LFO2                VOICE_LFO_SLOT_REPLACING_PATCH_LFO
#define VOICE_LFO_SLOT_LFO1                1u

void voice_lfo_source_apply(uint8_t synth, uint8_t carrier_osc,
                            uint8_t wobble_osc, const seq_lfo_t *lfo,
                            uint16_t bpm);
void voice_lfo_source_set_rate(uint8_t synth, uint8_t carrier_osc,
                               uint8_t wobble_osc, const seq_lfo_t *lfo,
                               uint16_t bpm);
void voice_lfo_wire(uint8_t modulated_synth, uint8_t mod_slot, const lfo_target_map_t *map,
                    const seq_lfo_t *lfo, uint8_t lfo_synth);

#if !CONFIG_SEQ_LFO_SHARED
void voice_apply_native_lfo(uint8_t synth, const seq_lfo_t *lfo,
                            uint16_t bpm, uint8_t carrier_osc,
                            uint8_t pitch_osc_mask,
                            uint8_t filter_amp_pan_dist_osc_mask);
#endif
