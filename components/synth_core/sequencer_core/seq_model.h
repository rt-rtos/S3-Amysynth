#pragma once

#include "chord_types.h"
#include "note_div.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Enum values in this file are saved in projects: append, never renumber. */

#define SEQ_MAX_TRACKS     5
#define SEQ_TRACKS_DEFAULT 4
#define SEQ_STEPS_DEFAULT  16
#define SEQ_MAX_STEPS      32
#define SEQ_MAX_LAYERS     4

#define SEQ_FM_ALGO_FROM_PATCH 0xFF

typedef enum {
    SEQ_LAYER_DRUM    = 0,
    SEQ_LAYER_MELODIC = 1,
    SEQ_LAYER_TYPE_COUNT,
} seq_layer_type_t;

typedef enum {
    SEQ_DRUM_SYNTH = 0,
    SEQ_DRUM_PCM   = 1,
    SEQ_DRUM_ENGINE_COUNT,
} seq_drum_engine_t;

typedef enum {
    SEQ_PLAY_UNSET   = 0,
    SEQ_PLAY_1_IN_1  = 1,
    SEQ_PLAY_1_IN_2  = 2,
    SEQ_PLAY_1_IN_4  = 4,
    SEQ_PLAY_1_IN_8  = 8,
} seq_loops_per_play_t;

static inline uint8_t seq_round_down_loops_per_play(uint8_t loops_per_play)
{
    if (loops_per_play >= SEQ_PLAY_1_IN_8) return SEQ_PLAY_1_IN_8;
    if (loops_per_play >= SEQ_PLAY_1_IN_4) return SEQ_PLAY_1_IN_4;
    if (loops_per_play >= SEQ_PLAY_1_IN_2) return SEQ_PLAY_1_IN_2;
    return SEQ_PLAY_1_IN_1;
}

typedef enum {
    SEQ_FOLLOW_CHORD = 0,
    SEQ_FOLLOW_ROOT  = 1,
    SEQ_FOLLOW_OFF   = 2,
    SEQ_FOLLOW_COUNT,
} seq_follow_t;

#define SEQ_MAX_RATCHET 6

typedef uint8_t seq_ratchet_hit_t;

#define SEQ_RATCHET_HIT_USED           0x80u
#define SEQ_RATCHET_HIT_TICK_SHIFT     3
#define SEQ_RATCHET_HIT_TICK_MASK      0x0Fu
#define SEQ_RATCHET_HIT_PITCH_MASK     0x07u
#define SEQ_RATCHET_HIT_PITCH_SIGN_BIT 0x04
#define SEQ_RATCHET_HIT_PITCH_MAX      3
#define SEQ_RATCHET_HIT_MIN_GAP_TICKS  2
_Static_assert(SEQ_RATCHET_HIT_MIN_GAP_TICKS >= 2,
               "a hit sounds for one tick less than the gap to the next");
#define SEQ_RATCHET_HIT_MAKE(tick_in_step, semitones) \
    ((seq_ratchet_hit_t)(SEQ_RATCHET_HIT_USED \
                         | (((unsigned)(tick_in_step) & SEQ_RATCHET_HIT_TICK_MASK) \
                            << SEQ_RATCHET_HIT_TICK_SHIFT) \
                         | ((unsigned)(semitones) & SEQ_RATCHET_HIT_PITCH_MASK)))
#define SEQ_RATCHET_HIT_TICK(hit) \
    ((uint8_t)(((hit) >> SEQ_RATCHET_HIT_TICK_SHIFT) & SEQ_RATCHET_HIT_TICK_MASK))
#define SEQ_RATCHET_HIT_PITCH(hit) \
    ((int8_t)((((int)(hit) & (int)SEQ_RATCHET_HIT_PITCH_MASK) ^ SEQ_RATCHET_HIT_PITCH_SIGN_BIT) \
              - SEQ_RATCHET_HIT_PITCH_SIGN_BIT))

#define SEQ_STEP_EVERY_N_LOOPS_MAX 4

#define SEQ_STEP_PITCH_OFS_MAX 24

#define SEQ_WT_FRAME_UNSET 0u
#define SEQ_WT_FRAME_FIRST 1u
#define SEQ_WT_FRAME_LAST  64u

typedef enum {
    SEQ_STEP_TRANSFORM_NONE      = 0,
    SEQ_STEP_TRANSFORM_RANDOM    = 1,
    SEQ_STEP_TRANSFORM_RAMP_UP   = 2,
    SEQ_STEP_TRANSFORM_RAMP_DOWN = 3,
    SEQ_STEP_TRANSFORM_COUNT,
} seq_step_transform_t;

typedef enum {
    SEQ_FILTER_NONE   = 0,
    SEQ_FILTER_LPF    = 1,
    SEQ_FILTER_BPF    = 2,
    SEQ_FILTER_HPF    = 3,
    SEQ_FILTER_LPF24  = 4,
    SEQ_FILTER_NOTCH  = 5,
    SEQ_FILTER_PHASER = 6,
    SEQ_FILTER_COUNT
} seq_filter_type_t;

typedef enum {
    SEQ_EG0 = 0,
    SEQ_EG1 = 1,
    SEQ_EG_COUNT
} seq_eg_t;

typedef enum {
    SEQ_EG_TARGET_PITCH  = 0,
    SEQ_EG_TARGET_CUTOFF = 1,
    SEQ_EG_TARGET_DRIVE  = 2,
    SEQ_EG_TARGET_MIX    = 3,
    SEQ_EG_TARGET_SCAN   = 4,
    SEQ_EG_TARGET_COUNT
} seq_eg_target_t;

#define SEQ_EG_CUTOFF_MAX_OCTAVES      8.0f
#define SEQ_EG_PITCH_DRIVE_MAX_OCTAVES 4.0f
#define SEQ_EG_MIX_SCAN_FULL_RANGE     1.0f

static inline float seq_eg_depth_max(seq_eg_target_t target)
{
    switch (target) {
        case SEQ_EG_TARGET_CUTOFF: return SEQ_EG_CUTOFF_MAX_OCTAVES;
        case SEQ_EG_TARGET_MIX:
        case SEQ_EG_TARGET_SCAN:   return SEQ_EG_MIX_SCAN_FULL_RANGE;
        default:                   return SEQ_EG_PITCH_DRIVE_MAX_OCTAVES;
    }
}

typedef struct {
    uint8_t filter_type;
    float   cutoff_hz;
    float   resonance;
    bool    enabled;
    float   ks_feedback;
    float   ks_pluck_duty_offset;
    float   eg_depth[SEQ_EG_COUNT][SEQ_EG_TARGET_COUNT];
    float   key_track;
} seq_filter_t;

static inline bool seq_filter_routes_eg1(const seq_filter_t *filter)
{
    for (uint8_t target = 0; target < SEQ_EG_TARGET_COUNT; target++) {
        if (target == SEQ_EG_TARGET_CUTOFF && !filter->enabled) continue;
        if (filter->eg_depth[SEQ_EG1][target] != 0.0f) return true;
    }
    return false;
}

typedef enum {
    LFO_MODE_FREE   = 0,
    LFO_MODE_RETRIG = 1,
} lfo_mode_t;

typedef enum {
    LFO_WAVE_SINE     = 0,
    LFO_WAVE_TRIANGLE = 1,
    LFO_WAVE_SAW_UP   = 2,
    LFO_WAVE_SAW_DOWN = 3,
    LFO_WAVE_SQUARE   = 4,
    LFO_WAVE_RANDOM   = 5,
    LFO_WAVE_COUNT,
} lfo_wave_t;

typedef enum {
    LFO_TARGET_FILTER     = 0,
    LFO_TARGET_AMP        = 1,
    LFO_TARGET_PITCH      = 2,
    LFO_TARGET_PAN        = 3,
    LFO_TARGET_SCAN       = 4,
    LFO_TARGET_DIST_DRIVE = 5,
    LFO_TARGET_DIST_MIX   = 6,
    LFO_TARGET_COUNT,
} lfo_target_t;

typedef enum {
    WOBBLE_REACH_BOTH  = 0,
    WOBBLE_REACH_DEPTH = 1,
    WOBBLE_REACH_RATE  = 2,
    WOBBLE_REACH_COUNT,
} wobble_reach_t;

typedef struct {
    bool       enabled;
    lfo_mode_t mode;
    lfo_wave_t wave;
    note_div_t rate;
    uint8_t    depth;
    uint8_t    targets;
    uint8_t    wobble_rate;
    uint8_t    wobble_depth;
    uint8_t    wobble_reach;
    uint8_t    filter_quarter_octaves;
} seq_lfo_t;

#define LFO_FILTER_QUARTER_OCTAVES_FROM_DEPTH 0u

_Static_assert(LFO_TARGET_COUNT <= 8, "seq_lfo_t.targets holds one bit per target");

#define LFO_TARGET_BIT(target)      ((uint8_t)(1u << (target)))
#define LFO_HAS_TARGET(lfo, target) (((lfo)->targets & LFO_TARGET_BIT(target)) != 0)

#define LFO_TARGETS_ALL  ((uint8_t)((1u << LFO_TARGET_COUNT) - 1u))
#define LFO_TARGETS_DIST ((uint8_t)(LFO_TARGET_BIT(LFO_TARGET_DIST_DRIVE) | \
                                    LFO_TARGET_BIT(LFO_TARGET_DIST_MIX)))

typedef struct {
    uint32_t attack_ms;
    uint32_t decay_ms;
    uint8_t  sustain_pct;
    uint32_t release_ms;
    uint8_t  eg_type;
} seq_env_t;

#define SEQ_ENV_TYPE_NORMAL 0

typedef struct {
    uint8_t stages;
    uint8_t drive;
    uint8_t bits;
    uint8_t rate;
    uint8_t mix;
} seq_dist_t;

enum {
    SEQ_DIST_STAGES_NONE = 0,
    SEQ_DIST_STAGE_CLIP  = 1u << 0,
    SEQ_DIST_STAGE_FOLD  = 1u << 1,
    SEQ_DIST_STAGE_CRUSH = 1u << 2,
    SEQ_DIST_STAGES_ALL  = SEQ_DIST_STAGE_CLIP | SEQ_DIST_STAGE_FOLD | SEQ_DIST_STAGE_CRUSH,
};
#define SEQ_DIST_STAGE_SETS (SEQ_DIST_STAGES_ALL + 1u)

static inline uint8_t seq_dist_stage_set_at(uint8_t cycle_pos)
{
    static const uint8_t order[SEQ_DIST_STAGE_SETS] = {
        SEQ_DIST_STAGES_NONE,
        SEQ_DIST_STAGE_CLIP,
        SEQ_DIST_STAGE_FOLD,
        SEQ_DIST_STAGE_CRUSH,
        SEQ_DIST_STAGE_CLIP | SEQ_DIST_STAGE_FOLD,
        SEQ_DIST_STAGE_CLIP | SEQ_DIST_STAGE_CRUSH,
        SEQ_DIST_STAGE_FOLD | SEQ_DIST_STAGE_CRUSH,
        SEQ_DIST_STAGES_ALL,
    };
    return order[cycle_pos & (SEQ_DIST_STAGE_SETS - 1u)];
}

static inline uint8_t seq_dist_stage_set_cycle_pos(uint8_t stages)
{
    for (uint8_t pos = 0; pos < SEQ_DIST_STAGE_SETS; ++pos)
        if (seq_dist_stage_set_at(pos) == (stages & SEQ_DIST_STAGES_ALL)) return pos;
    return 0;
}

static inline uint8_t seq_dist_stage_step(uint8_t stages, int step)
{
    uint8_t pos = seq_dist_stage_set_cycle_pos(stages);
    return seq_dist_stage_set_at((uint8_t)((pos + SEQ_DIST_STAGE_SETS + (uint8_t)step)
                                           % SEQ_DIST_STAGE_SETS));
}

static inline const char *seq_dist_stage_label(uint8_t stages)
{
    static const char *names[SEQ_DIST_STAGE_SETS] = {
        [0]                                          = "OFF",
        [SEQ_DIST_STAGE_CLIP]                        = "CLIP",
        [SEQ_DIST_STAGE_FOLD]                        = "FOLD",
        [SEQ_DIST_STAGE_CLIP | SEQ_DIST_STAGE_FOLD]  = "C+F",
        [SEQ_DIST_STAGE_CRUSH]                       = "CRSH",
        [SEQ_DIST_STAGE_CLIP | SEQ_DIST_STAGE_CRUSH] = "C+H",
        [SEQ_DIST_STAGE_FOLD | SEQ_DIST_STAGE_CRUSH] = "F+H",
        [SEQ_DIST_STAGES_ALL]                        = "ALL",
    };
    return names[stages & SEQ_DIST_STAGES_ALL];
}

typedef struct {
    seq_env_t    eg0;
    seq_env_t    eg1;
    seq_filter_t filter;
    seq_lfo_t    lfo;
    seq_lfo_t    lfo2;
    seq_dist_t   dist;
    bool         eg0_authored;
    bool         eg1_authored;
    bool         filter_authored;
    bool         lfo_authored;
    bool         lfo2_authored;
    bool         dist_authored;
    float        amp_trim;
} voice_params_t;

typedef enum {
    SEQ_VP_SRC_TRACK = 0,
    SEQ_VP_SRC_LAYER = 1,
    SEQ_VP_SRC_COUNT,
} seq_vp_src_t;

typedef enum {
    VOICE_UNISON_STACK_OFF     = 0,
    VOICE_UNISON_STACK_OCT     = 1,
    VOICE_UNISON_STACK_SUB     = 2,
    VOICE_UNISON_STACK_OCT_SUB = 3,
    VOICE_UNISON_STACK_FIFTH   = 4,
    VOICE_UNISON_STACK_POWER   = 5,
    VOICE_UNISON_STACK_OCT2    = 6,
    VOICE_UNISON_STACK_FOURTH  = 7,
    VOICE_UNISON_STACK_MAJOR   = 8,
    VOICE_UNISON_STACK_MINOR   = 9,
    VOICE_UNISON_STACK_HARM3   = 10,
    VOICE_UNISON_STACK_HARM4   = 11,
    VOICE_UNISON_STACK_COUNT
} voice_unison_stack_t;

typedef struct {
    uint8_t count;
    uint8_t detune_cents;
    uint8_t spread_pct;
    uint8_t blend_pct;
    uint8_t stereo;
    uint8_t bypass;
    uint8_t shift;
    uint8_t interval_unused;
    uint8_t stack;
    uint8_t phase_random;
    uint8_t frame_spread_pct;
} voice_unison_t;

#define VOICE_UNISON_COUNT_UNSET 0u
#define VOICE_UNISON_MAX_COPIES  8u
#define VOICE_UNISON_JUNO_MAX_COPIES 6u
#define VOICE_UNISON_MAX_DETUNE  99u
#define VOICE_UNISON_MAX_SHIFT   200u
#define VOICE_UNISON_SHIFT_CENTER 100u
#define VOICE_UNISON_MAX_STACK   ((uint8_t)(VOICE_UNISON_STACK_COUNT - 1u))
#define VOICE_UNISON_MAX_FRAME_SPREAD 100u

typedef enum {
    SEQ_PATCH_SCOPE_LAYER = 0,
    SEQ_PATCH_SCOPE_TRACK = 1,
    SEQ_PATCH_SCOPE_COUNT,
} seq_patch_scope_t;

typedef struct {
    seq_layer_type_t type;
    uint8_t  num_steps;
    uint8_t  num_tracks;
    bool     grid[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    uint8_t  step_note[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    int8_t   step_pitch_ofs[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    uint8_t  track_base_note[SEQ_MAX_TRACKS];
    voice_params_t track_vp[SEQ_MAX_TRACKS];
    voice_params_t layer_vp;
    uint8_t   vp_source[SEQ_MAX_TRACKS];
    uint8_t   loops_per_play[SEQ_MAX_TRACKS];
    bool      mute[SEQ_MAX_TRACKS];
    bool      solo[SEQ_MAX_TRACKS];
    uint8_t   follow[SEQ_MAX_TRACKS];
    bool      chord_mode;
    uint8_t   chord_root;
    chord_type_t chord_type;
    uint8_t   swing_pct;
    uint16_t  gate_pct;
    uint16_t  portamento_ms;
    uint8_t   groove_pct;
    uint8_t  synth_id[SEQ_MAX_TRACKS];
    uint16_t patch;
    uint8_t  patch_scope;
    uint8_t  fm_algo_override;
    uint16_t track_patch[SEQ_MAX_TRACKS];
    uint16_t track_pcm_preset[SEQ_MAX_TRACKS];
    uint8_t  track_pcm_mode[SEQ_MAX_TRACKS];
    voice_unison_t track_unison[SEQ_MAX_TRACKS];
    uint8_t  track_wt_frame[SEQ_MAX_TRACKS];
    uint32_t synth_flags;
    uint8_t  num_voices;

    uint8_t  step_prob[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    uint8_t  step_ratchet[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    uint8_t  step_every_n_loops[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    uint8_t  step_needs_prev_passed[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    uint8_t  step_transform[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    uint8_t  step_quant_bypass[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];

    int8_t   step_nudge[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    int8_t   step_velocity_adj[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    int8_t   step_ratchet_taper[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    uint8_t  step_wt_frame[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];
    seq_ratchet_hit_t step_ratchet_hit[SEQ_MAX_TRACKS][SEQ_MAX_STEPS][SEQ_MAX_RATCHET];
} seq_layer_t;

_Static_assert(SEQ_MAX_STEPS == 2 * SEQ_STEPS_DEFAULT, "a layer is one or two halves of SEQ_STEPS_DEFAULT");

#define SEQ_STEP_PROB_ALWAYS_PCT 100
#define SEQ_STEP_SINGLE_HIT      1
#define SEQ_STEP_EVERY_LOOP      1

#define SEQ_STEP_LANES_EXCEPT_NOTES(X)                  \
    X(grid,                   false)                    \
    X(step_pitch_ofs,         0)                        \
    X(step_prob,              SEQ_STEP_PROB_ALWAYS_PCT) \
    X(step_ratchet,           SEQ_STEP_SINGLE_HIT)      \
    X(step_every_n_loops,     SEQ_STEP_EVERY_LOOP)      \
    X(step_needs_prev_passed, false)                    \
    X(step_transform,         SEQ_STEP_TRANSFORM_NONE)  \
    X(step_quant_bypass,      false)                    \
    X(step_nudge,             0)                        \
    X(step_velocity_adj,      0)                        \
    X(step_ratchet_taper,     0)                        \
    X(step_wt_frame,          SEQ_WT_FRAME_UNSET)       \
    X(step_ratchet_hit,       0)

static inline void seq_layer_copy_first_half(seq_layer_t *layer, uint8_t track)
{
#define SEQ_COPY_FIRST_HALF(lane, cleared)                                 \
    memcpy(&layer->lane[track][SEQ_STEPS_DEFAULT], &layer->lane[track][0], \
           SEQ_STEPS_DEFAULT * sizeof layer->lane[track][0]);
    SEQ_COPY_FIRST_HALF(step_note, )
    SEQ_STEP_LANES_EXCEPT_NOTES(SEQ_COPY_FIRST_HALF)
#undef SEQ_COPY_FIRST_HALF
}

#ifdef __cplusplus
}
#endif
