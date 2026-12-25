#include "voice_config.h"
#include "amy.h"
#include "amy_helpers.h"
#include "sequencer_core.h"
#include "seq_defaults.h"
#include "synth_slots.h"
#include "lfo_bank.h"
#include "synth_level.h"
#include "note_div.h"
#include "seq_clamp.h"
#include <assert.h>
#include <math.h>
#include <string.h>

#define PAN_CENTER 0.5f

#define DIST_DRIVE_MIN 1u
#define DIST_DRIVE_MAX 16u
#define DIST_BITS_MAX  24u
#define DIST_RATE_MAX  64u

static inline float pct_to_fraction(uint8_t pct)
{
    return (float)pct / 100.0f;
}

static amy_event *begin_osc_event(uint8_t synth, uint8_t osc)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth = synth;
    e->osc   = osc;
    return e;
}

void voice_params_init_defaults(voice_params_t *vp)
{
    if (!vp) return;
    memset(vp, 0, sizeof(*vp));
    vp->amp_trim = 1.0f;
    vp->lfo.rate        = NOTE_DIV_1_8;
    vp->lfo.wobble_rate = NOTE_DIV_1_8;
    vp->lfo2 = (seq_lfo_t){
        .mode        = LFO_MODE_FREE,
        .wave        = LFO_WAVE_SINE,
        .rate        = NOTE_DIV_1_1,
        .depth       = 50,
        .wobble_rate = NOTE_DIV_1_8,
    };
    vp->dist = seq_default_dist();
}

static void voice_env_clamp(seq_env_t *env)
{
    env->attack_ms  = SEQ_CLAMP_U32(env->attack_ms, VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    env->release_ms = SEQ_CLAMP_U32(env->release_ms, VOICE_ENV_RELEASE_MIN_MS, VOICE_ENV_TIME_MAX_MS);
}

void voice_params_clamp(voice_params_t *vp)
{
    if (!vp) return;
    voice_env_clamp(&vp->eg0);
    voice_env_clamp(&vp->eg1);
    vp->amp_trim = SEQ_CLAMP_F32(vp->amp_trim, 0.0f, 1.0f);
    uint8_t targets_taken_by_lfo1 = vp->lfo.targets;
    vp->lfo2.targets &= (uint8_t)~targets_taken_by_lfo1;
    voice_dist_clamp(&vp->dist);
}

uint8_t voice_wob_depth_to_db(uint8_t wob_depth_pct)
{
    if (wob_depth_pct > 100u) wob_depth_pct = 100u;
    return (uint8_t)(((unsigned)wob_depth_pct * VOICE_WOB_MAX_DIP_DB + 50u) / 100u);
}

uint8_t voice_wob_db_to_depth(uint8_t dip_db)
{
    if (dip_db > VOICE_WOB_MAX_DIP_DB) dip_db = VOICE_WOB_MAX_DIP_DB;
    return (uint8_t)(((unsigned)dip_db * 100u + VOICE_WOB_MAX_DIP_DB / 2u) / VOICE_WOB_MAX_DIP_DB);
}

void voice_reset_pool(uint8_t synth, uint16_t num_voices, uint8_t oscs_per_voice)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth          = synth;
    e->num_voices     = num_voices;
    e->oscs_per_voice = oscs_per_voice;
    amy_helpers_event_send(e);
}

void voice_silence_oscs(uint8_t synth, uint8_t first, uint8_t end)
{
    for (uint8_t osc = first; osc < end; osc++) {
        amy_event *e = begin_osc_event(synth, osc);
        e->amp_coefs[COEF_CONST] = 0.0f;
        e->amp_coefs[COEF_MOD]   = 0.0f;
        e->freq_coefs[COEF_MOD]  = 0.0f;
        amy_helpers_event_send(e);
    }
}

typedef struct {
    uint8_t added_groups;
    float   added_group_octaves[AMY_UNISON_GROUPS_MAX - 1];
} unison_stack_def_t;

#define SEMITONES(n)       ((float)(n) / 12.0f)
#define THIRD_HARMONIC_OCT 1.5849625f
static const unison_stack_def_t UNISON_STACKS[VOICE_UNISON_STACK_COUNT] = {
    [VOICE_UNISON_STACK_OFF]     = { 0u },
    [VOICE_UNISON_STACK_OCT]     = { 1u, { 1.0f } },
    [VOICE_UNISON_STACK_SUB]     = { 1u, { -1.0f } },
    [VOICE_UNISON_STACK_OCT_SUB] = { 2u, { -1.0f, 1.0f } },
    [VOICE_UNISON_STACK_FIFTH]   = { 1u, { SEMITONES(7) } },
    [VOICE_UNISON_STACK_POWER]   = { 2u, { SEMITONES(7), 1.0f } },
    [VOICE_UNISON_STACK_OCT2]    = { 2u, { 1.0f, 2.0f } },
    [VOICE_UNISON_STACK_FOURTH]  = { 1u, { SEMITONES(5) } },
    [VOICE_UNISON_STACK_MAJOR]   = { 3u, { SEMITONES(4), SEMITONES(7), 1.0f } },
    [VOICE_UNISON_STACK_MINOR]   = { 3u, { SEMITONES(3), SEMITONES(7), 1.0f } },
    [VOICE_UNISON_STACK_HARM3]   = { 2u, { 1.0f, THIRD_HARMONIC_OCT } },
    [VOICE_UNISON_STACK_HARM4]   = { 3u, { 1.0f, THIRD_HARMONIC_OCT, 2.0f } },
};

voice_unison_t voice_unison_defaults(void)
{
    return (voice_unison_t){
        .count = 3u, .detune_cents = 0u, .spread_pct = 50u, .blend_pct = 100u,
        .stereo = 1u, .bypass = 1u, .shift = VOICE_UNISON_SHIFT_CENTER, .interval_unused = 0u,
        .stack = VOICE_UNISON_STACK_OCT_SUB, .phase_random = 0u,
        .frame_spread_pct = 0u,
    };
}

voice_unison_t voice_unison_clamped(const voice_unison_t *unison, uint8_t min_count)
{
    voice_unison_t clamped = *unison;
    clamped.count            = SEQ_CLAMP_U8(clamped.count, min_count, VOICE_UNISON_MAX_COPIES);
    clamped.detune_cents     = SEQ_CLAMP_U8(clamped.detune_cents, 0u, VOICE_UNISON_MAX_DETUNE);
    clamped.spread_pct       = SEQ_CLAMP_U8(clamped.spread_pct, 0u, 100u);
    clamped.blend_pct        = SEQ_CLAMP_U8(clamped.blend_pct, 0u, 100u);
    clamped.stereo           = SEQ_CLAMP_U8(clamped.stereo, 0u, 1u);
    clamped.bypass           = SEQ_CLAMP_U8(clamped.bypass, 0u, 1u);
    clamped.shift            = SEQ_CLAMP_U8(clamped.shift, 0u, VOICE_UNISON_MAX_SHIFT);
    clamped.stack            = SEQ_CLAMP_U8(clamped.stack, 0u, VOICE_UNISON_MAX_STACK);
    clamped.phase_random     = SEQ_CLAMP_U8(clamped.phase_random, 0u, 1u);
    clamped.frame_spread_pct = SEQ_CLAMP_U8(clamped.frame_spread_pct, 0u, VOICE_UNISON_MAX_FRAME_SPREAD);
    return clamped;
}

static const unison_stack_def_t *unison_stack_def(uint8_t stack)
{
    return &UNISON_STACKS[stack < VOICE_UNISON_STACK_COUNT ? stack : VOICE_UNISON_STACK_OFF];
}

uint8_t voice_unison_stack_notes(uint8_t stack)
{
    return (uint8_t)(1u + unison_stack_def(stack)->added_groups);
}

enum { UNISON_LEFT_OSC, UNISON_RIGHT_OSC, UNISON_STEREO_OSCS };

static uint8_t unison_audible_oscs(uint8_t copies, bool stereo)
{
    return (stereo && copies >= 2u) ? UNISON_STEREO_OSCS : 1u;
}

uint8_t voice_unison_oscs_per_voice(uint8_t copies, bool stereo)
{
    return (uint8_t)(unison_audible_oscs(copies, stereo) + VOICE_NATIVE_LFO_OSCS);
}

uint8_t voice_unison_audible_osc_mask(uint8_t copies, bool stereo)
{
    return (uint8_t)((1u << unison_audible_oscs(copies, stereo)) - 1u);
}

static uint8_t unison_groups_filled(const voice_unison_t *u, uint8_t copies)
{
    uint8_t groups = voice_unison_stack_notes(u->stack);
    return (groups > copies) ? copies : groups;
}

static uint8_t unison_copies_per_group(const voice_unison_t *u, uint8_t copies)
{
    return (uint8_t)(copies / unison_groups_filled(u, copies));
}

static bool unison_splits_groups_left_right(const voice_unison_t *u, uint8_t copies)
{
    return u->stereo && unison_copies_per_group(u, copies) >= 2u;
}

#define CENTS_PER_OCTAVE       1200.0f
#define FLATTEST_COPY_POSITION (-1.0f)
#define COPY_POSITION_RANGE    2.0f

static float unison_copy_position(uint8_t copy, uint8_t copies)
{
    if (copies <= 1u) return 0.0f;
    return COPY_POSITION_RANGE * (float)copy / (float)(copies - 1u) + FLATTEST_COPY_POSITION;
}

static float unison_copy_weight_ignoring_shift(uint8_t copy, uint8_t copies, float blend)
{
    return 1.0f - (1.0f - blend) * fabsf(unison_copy_position(copy, copies));
}

#define NEGLIGIBLE_POWER 1e-6f

static float unison_power_of_every(uint8_t stride, uint8_t first_copy, uint8_t copies, float blend)
{
    float power = 0.0f;
    for (uint8_t copy = first_copy; copy < copies; copy = (uint8_t)(copy + stride)) {
        float weight = unison_copy_weight_ignoring_shift(copy, copies, blend);
        power += weight * weight;
    }
    return power;
}

static float unison_side_power(uint8_t side_osc, uint8_t copies, float blend)
{
    return unison_power_of_every(UNISON_STEREO_OSCS, side_osc, copies, blend);
}

static float unison_unity_power_gain(uint8_t copies, float blend)
{
    float power = unison_power_of_every(1u, 0u, copies, blend);
    if (power < NEGLIGIBLE_POWER) power = (float)copies;
    return 1.0f / sqrtf(power);
}

float voice_unison_osc_level(const voice_unison_t *u, uint8_t osc, uint8_t copies)
{
    if (!u || !u->stereo || copies < 2u) return 1.0f;
    if (!unison_splits_groups_left_right(u, copies)) return (osc == UNISON_LEFT_OSC) ? 1.0f : 0.0f;
    uint8_t copies_per_group = unison_copies_per_group(u, copies);
    float   blend            = pct_to_fraction(u->blend_pct);
    return unison_unity_power_gain(copies_per_group, blend)
           * sqrtf(unison_side_power(osc, copies_per_group, blend));
}

static float unison_side_pan(const voice_unison_t *u, uint8_t side_osc, uint8_t copies)
{
    uint8_t copies_per_group = unison_copies_per_group(u, copies);
    float   spread           = pct_to_fraction(u->spread_pct);
    float   blend            = pct_to_fraction(u->blend_pct);
    float   left_power       = unison_side_power(UNISON_LEFT_OSC, copies_per_group, blend);
    float   right_power      = unison_side_power(UNISON_RIGHT_OSC, copies_per_group, blend);
    if (left_power < NEGLIGIBLE_POWER || right_power < NEGLIGIBLE_POWER)
        left_power = right_power = 1.0f;

    /* The louder side moves in by the power ratio, which keeps the power-weighted middle of the two on the centre. */
    float left_balance  = (left_power > right_power) ? right_power / left_power : 1.0f;
    float right_balance = (right_power > left_power) ? left_power / right_power : 1.0f;
    return (side_osc == UNISON_LEFT_OSC) ? (PAN_CENTER - 0.5f * spread * left_balance)
                                         : (PAN_CENTER + 0.5f * spread * right_balance);
}

typedef struct {
    uint8_t copies_per_group;
    float   copy_position_step;
    float   group_center_position;
    float   octaves_per_position;
} unison_grid_t;

static unison_grid_t unison_grid(const voice_unison_t *u, uint8_t copies)
{
    uint8_t copies_per_group = unison_copies_per_group(u, copies);
    return (unison_grid_t){
        .copies_per_group      = copies_per_group,
        .copy_position_step    = (copies_per_group > 1u)
                               ? COPY_POSITION_RANGE / (float)(copies_per_group - 1u) : 0.0f,
        .group_center_position = ((float)u->shift - (float)VOICE_UNISON_SHIFT_CENTER) / 100.0f,
        .octaves_per_position  = (float)u->detune_cents / CENTS_PER_OCTAVE,
    };
}

static void unison_set_groups(amy_event *e, const voice_unison_t *u, uint8_t copies)
{
    const float *octaves = unison_stack_def(u->stack)->added_group_octaves;
    uint8_t      groups  = unison_groups_filled(u, copies);
    e->unison_groups       = groups;
    e->unison_interval1    = (groups >= 2u) ? octaves[0] : 0.0f;
    e->unison_interval2    = (groups >= 3u) ? octaves[1] : 0.0f;
    e->unison_interval3    = (groups >= 4u) ? octaves[2] : 0.0f;
    e->unison_random       = u->phase_random ? 1u : 0u;
    e->unison_frame_spread = pct_to_fraction(u->frame_spread_pct);
}

static void unison_set_all_copies(amy_event *e, const voice_unison_t *u, uint8_t copies)
{
    unison_grid_t grid = unison_grid(u, copies);
    float first_position = unison_copy_position(0u, grid.copies_per_group);
    unison_set_groups(e, u, copies);
    e->unison_count   = (uint8_t)(unison_groups_filled(u, copies) * grid.copies_per_group);
    e->unison_spacing = grid.octaves_per_position * grid.copy_position_step;
    e->unison_offset  = grid.octaves_per_position * (grid.group_center_position + first_position);
    e->unison_blend   = pct_to_fraction(u->blend_pct);
}

static void unison_set_single_silent_copy(amy_event *e)
{
    e->unison_groups       = 1u;
    e->unison_interval1    = 0.0f;
    e->unison_interval2    = 0.0f;
    e->unison_interval3    = 0.0f;
    e->unison_random       = 0u;
    e->unison_frame_spread = 0.0f;
    e->unison_count        = 1u;
    e->unison_spacing      = 0.0f;
    e->unison_offset       = 0.0f;
    e->unison_blend        = 1.0f;
    e->pan_coefs[COEF_CONST] = PAN_CENTER;
    e->amp_coefs[COEF_CONST] = 0.0f;
}

static float unison_copy_distance_from_note(const unison_grid_t *grid, uint8_t copy)
{
    return fabsf(grid->group_center_position + unison_copy_position(copy, grid->copies_per_group));
}

static uint8_t unison_side_copies(const unison_grid_t *grid, uint8_t side_osc)
{
    return (uint8_t)((grid->copies_per_group + 1u - side_osc) / UNISON_STEREO_OSCS);
}

static float weight_of_farthest_copy_on_side(const unison_grid_t *grid, uint8_t side_osc,
                                             float weight_of_farthest_in_group)
{
    uint8_t first_copy = side_osc;
    uint8_t last_copy  = (uint8_t)(first_copy
                                   + UNISON_STEREO_OSCS * (unison_side_copies(grid, side_osc) - 1u));
    float farthest_on_side  = fmaxf(unison_copy_distance_from_note(grid, first_copy),
                                    unison_copy_distance_from_note(grid, last_copy));
    float farthest_in_group = 1.0f + fabsf(grid->group_center_position);
    float weight_lost_at_farthest_in_group = 1.0f - weight_of_farthest_in_group;
    return 1.0f - weight_lost_at_farthest_in_group * farthest_on_side / farthest_in_group;
}

static void unison_set_every_other_copy(amy_event *e, const voice_unison_t *u, uint8_t copies,
                                        uint8_t side_osc)
{
    unison_grid_t grid = unison_grid(u, copies);
    uint8_t first_copy = side_osc;
    float   octaves    = grid.octaves_per_position;
    float   flattest_copy_offset = FLATTEST_COPY_POSITION * octaves
                                   + grid.group_center_position * octaves;
    unison_set_groups(e, u, copies);
    e->unison_count   = (uint8_t)(unison_groups_filled(u, copies)
                                  * unison_side_copies(&grid, side_osc));
    e->unison_spacing = (float)UNISON_STEREO_OSCS * octaves * grid.copy_position_step;
    e->unison_offset  = flattest_copy_offset
                        + (float)first_copy * octaves * grid.copy_position_step;
    e->unison_blend   = weight_of_farthest_copy_on_side(&grid, side_osc,
                                                        pct_to_fraction(u->blend_pct));
}

static float side_phase_interleaving_copies(uint8_t side_osc, uint8_t copies)
{
    return (float)side_osc * (1.0f / (float)copies);
}

static void set_phase_now_and_on_every_note(amy_event *e, float phase)
{
    e->trigger_phase = phase;
}

static void unison_set_cluster_osc(amy_event *e, const voice_unison_t *u, uint8_t copies,
                                   uint8_t osc, float base_amp)
{
    if (unison_splits_groups_left_right(u, copies)) {
        unison_set_every_other_copy(e, u, copies, osc);
        e->pan_coefs[COEF_CONST] = unison_side_pan(u, osc, copies);
        e->amp_coefs[COEF_CONST] = base_amp * voice_unison_osc_level(u, osc, copies);
        set_phase_now_and_on_every_note(e, side_phase_interleaving_copies(osc, copies));
    } else if (osc == UNISON_LEFT_OSC) {
        unison_set_all_copies(e, u, copies);
        e->pan_coefs[COEF_CONST] = PAN_CENTER;
        e->amp_coefs[COEF_CONST] = base_amp;
        set_phase_now_and_on_every_note(e, 0.0f);
    } else {
        unison_set_single_silent_copy(e);
    }
}

static uint8_t wave_unison_copies(const voice_wave_cfg_t *cfg)
{
    const voice_unison_t *u = cfg->unison;
    if (!u || u->bypass || u->count <= 1u || cfg->wave == KS) return 1u;
    return (u->count > VOICE_UNISON_MAX_COPIES) ? VOICE_UNISON_MAX_COPIES : u->count;
}

#define KS_FEEDBACK_LOSSLESS 1.0f

static float ks_string_feedback(const voice_wave_cfg_t *cfg)
{
    bool authored = cfg->ks_feedback_authored && cfg->ks_feedback > 0.0f;
    if (!authored) return VOICE_KS_FEEDBACK_DEFAULT;
    return (cfg->ks_feedback > KS_FEEDBACK_LOSSLESS) ? KS_FEEDBACK_LOSSLESS : cfg->ks_feedback;
}

static void send_audible_wave_osc(const voice_wave_cfg_t *cfg, uint8_t osc, uint8_t copies)
{
    amy_event *e = begin_osc_event(cfg->synth, osc);
    e->wave = cfg->wave;
    if (cfg->wt_preset >= 0) e->preset = cfg->wt_preset;
    if (cfg->wave == KS) {
        e->feedback               = ks_string_feedback(cfg);
        e->duty_coefs[COEF_CONST] = KS_PLUCK_DUTY_CENTER + cfg->ks_pluck_duty_offset;
    }
    e->freq_coefs[COEF_NOTE] = 1.0f;
    e->amp_coefs[COEF_CONST] = cfg->amp_const;
    e->amp_coefs[COEF_VEL]   = cfg->amp_vel;
    e->amp_coefs[COEF_EG0]   = 1.0f;
    if (copies > 1u)
        unison_set_cluster_osc(e, cfg->unison, copies, osc, cfg->amp_const);
    amy_helpers_event_send(e);
}

void voice_build_wave(const voice_wave_cfg_t *cfg)
{
    if (!cfg) return;
    uint8_t copies       = wave_unison_copies(cfg);
    bool    stereo       = cfg->unison && cfg->unison->stereo;
    uint8_t audible_oscs = unison_audible_oscs(copies, stereo);

    voice_reset_pool(cfg->synth, cfg->num_voices, cfg->oscs_per_voice);
    for (uint8_t osc = 0; osc < audible_oscs; osc++)
        send_audible_wave_osc(cfg, osc, copies);
    voice_silence_oscs(cfg->synth, audible_oscs, cfg->oscs_per_voice);
}

#define JUNO_MAIN_PULSE_OSC 2
#define JUNO_MAIN_SAW_OSC   3

static void push_unison_to_juno_main_oscs(uint8_t synth, const voice_unison_t *u)
{
    static const uint8_t main_oscs[] = { JUNO_MAIN_PULSE_OSC, JUNO_MAIN_SAW_OSC };
    for (size_t i = 0; i < sizeof(main_oscs); i++) {
        amy_event *e = begin_osc_event(synth, main_oscs[i]);
        unison_set_all_copies(e, u, u->count);
        amy_helpers_event_send(e);
    }
}

void voice_push_unison_in_place(uint8_t synth, uint16_t patch, const voice_unison_t *u,
                                float base_amp)
{
    if (!u || u->bypass || u->count <= 1u || u->count > VOICE_UNISON_MAX_COPIES) return;
    if (sequencer_core_is_juno_patch(patch)) {
        push_unison_to_juno_main_oscs(synth, u);
        return;
    }
    uint8_t audible_oscs = unison_audible_oscs(u->count, u->stereo);
    for (uint8_t osc = 0; osc < audible_oscs; osc++) {
        amy_event *e = begin_osc_event(synth, osc);
        unison_set_cluster_osc(e, u, u->count, osc, base_amp);
        amy_helpers_event_send(e);
    }
}

void voice_dist_clamp(seq_dist_t *dist)
{
    if (!dist) return;
    dist->stages = (uint8_t)(dist->stages & SEQ_DIST_STAGES_ALL);
    dist->drive  = SEQ_CLAMP_U8(dist->drive, DIST_DRIVE_MIN, DIST_DRIVE_MAX);
    dist->bits   = SEQ_CLAMP_U8(dist->bits, 1u, DIST_BITS_MAX);
    dist->rate   = SEQ_CLAMP_U8(dist->rate, 1u, DIST_RATE_MAX);
    dist->mix    = SEQ_CLAMP_U8(dist->mix, 0u, 100u);
}

void voice_apply_dist_base_osc(uint8_t synth, const seq_dist_t *dist)
{
    voice_apply_dist_osc(synth, VOICE_BASE_OSC, dist);
}

void voice_apply_dist_osc(uint8_t synth, uint8_t osc, const seq_dist_t *dist)
{
    if (!dist) return;
    seq_dist_t clamped = *dist;
    voice_dist_clamp(&clamped);

    amy_event *e = begin_osc_event(synth, osc);
    e->dist_clip  = (clamped.stages & SEQ_DIST_STAGE_CLIP) != 0;
    e->dist_fold  = (clamped.stages & SEQ_DIST_STAGE_FOLD) != 0;
    e->dist_crush = (clamped.stages & SEQ_DIST_STAGE_CRUSH) != 0;
    e->dist_bits  = clamped.bits;
    e->dist_rate  = clamped.rate;
    e->dist_drive_coefs[COEF_CONST] = (float)clamped.drive;
    e->dist_mix_coefs[COEF_CONST]   = pct_to_fraction(clamped.mix);
    amy_helpers_event_send(e);
}

void voice_push_software_lfo_to_dist(uint8_t synth, const seq_dist_t *base,
                                     const seq_lfo_t *lfo, float lfo_value)
{
    if (!base || !lfo || base->stages == SEQ_DIST_STAGES_NONE) return;
    float depth = pct_to_fraction(lfo->depth);

    amy_event *e = begin_osc_event(synth, VOICE_BASE_OSC);
    if (LFO_HAS_TARGET(lfo, LFO_TARGET_DIST_DRIVE)) {
        float drive = (float)base->drive *
                      powf(2.0f, depth * VOICE_LFO_DEPTH_DIST_DRIVE_OCT * lfo_value);
        e->dist_drive_coefs[COEF_CONST] =
            SEQ_CLAMP_F32(drive, (float)DIST_DRIVE_MIN, (float)DIST_DRIVE_MAX);
    }
    if (LFO_HAS_TARGET(lfo, LFO_TARGET_DIST_MIX)) {
        float mix = pct_to_fraction(base->mix) + depth * VOICE_LFO_DEPTH_DIST_MIX * lfo_value;
        e->dist_mix_coefs[COEF_CONST] = SEQ_CLAMP_F32(mix, 0.0f, 1.0f);
    }
    amy_helpers_event_send(e);
}

static float gain_offsetting_mod_peak(float amp_mod_coef)
{
    return powf(10.0f, -VOICE_AMP_DB_PER_MOD_UNIT / 20.0f * amp_mod_coef);
}

static uint16_t amy_wave_of_lfo(lfo_wave_t wave)
{
    switch (wave) {
        case LFO_WAVE_SINE:     return SINE;
        case LFO_WAVE_TRIANGLE: return TRIANGLE;
        case LFO_WAVE_SAW_UP:   return SAW_UP;
        case LFO_WAVE_SAW_DOWN: return SAW_DOWN;
        case LFO_WAVE_SQUARE:   return PULSE;
        case LFO_WAVE_RANDOM:   return NOISE;
        default:                return SINE;
    }
}

#define WOBBLE_MOD_SLOT 0u
#define WOBBLE_MOD_COEF COEF_MOD0

static void silence_lfo_source(uint8_t synth, uint8_t carrier_osc, uint8_t wobble_osc)
{
    amy_event *e = begin_osc_event(synth, carrier_osc);
    e->amp_coefs[COEF_CONST]       = 0.0f;
    e->amp_coefs[WOBBLE_MOD_COEF]  = 0.0f;
    e->freq_coefs[WOBBLE_MOD_COEF] = 0.0f;
    amy_helpers_event_send(e);

    e = begin_osc_event(synth, wobble_osc);
    e->amp_coefs[COEF_CONST] = 0.0f;
    amy_helpers_event_send(e);
}

static void set_osc_ignoring_notes(amy_event *e, uint16_t wave, float hz)
{
    e->wave                   = wave;
    e->freq_coefs[COEF_CONST] = hz;
    e->freq_coefs[COEF_NOTE]  = 0.0f;
    e->freq_coefs[COEF_BEND]  = 0.0f;
    e->amp_coefs[COEF_VEL]    = 0.0f;
    e->amp_coefs[COEF_EG0]    = 0.0f;
}

static void send_lfo_carrier(uint8_t synth, uint8_t carrier_osc, uint8_t wobble_osc,
                             const seq_lfo_t *lfo, uint16_t bpm)
{
    bool  wobble_on       = lfo->wobble_depth > 0;
    bool  wobbles_depth   = wobble_on && lfo->wobble_reach != WOBBLE_REACH_RATE;
    bool  wobbles_rate    = wobble_on && lfo->wobble_reach != WOBBLE_REACH_DEPTH;
    float wobble_amount   = pct_to_fraction(lfo->wobble_depth);
    float wobble_amp_coef = wobble_amount * VOICE_WOB_DEPTH_AMP;

    amy_event *e = begin_osc_event(synth, carrier_osc);
    set_osc_ignoring_notes(e, amy_wave_of_lfo(lfo->wave), lfo_rate_to_capped_hz(lfo->rate, bpm));
    e->mod_source[WOBBLE_MOD_SLOT] = wobble_osc;
    e->amp_coefs[COEF_CONST]       = wobbles_depth ? gain_offsetting_mod_peak(wobble_amp_coef) : 1.0f;
    e->amp_coefs[WOBBLE_MOD_COEF]  = wobbles_depth ? wobble_amp_coef : 0.0f;
    e->freq_coefs[WOBBLE_MOD_COEF] = wobbles_rate ? wobble_amount * VOICE_WOB_DEPTH_RATE_OCT : 0.0f;
    amy_helpers_event_send(e);
}

static void send_lfo_wobble(uint8_t synth, uint8_t wobble_osc, const seq_lfo_t *lfo, uint16_t bpm)
{
    amy_event *e = begin_osc_event(synth, wobble_osc);
    set_osc_ignoring_notes(e, TRIANGLE, lfo_rate_to_capped_hz((note_div_t)lfo->wobble_rate, bpm));
    e->amp_coefs[COEF_CONST] = (lfo->wobble_depth > 0) ? 1.0f : 0.0f;
    amy_helpers_event_send(e);
}

void voice_lfo_source_apply(uint8_t synth, uint8_t carrier_osc,
                            uint8_t wobble_osc, const seq_lfo_t *lfo,
                            uint16_t bpm)
{
    if (!lfo || !lfo->enabled) {
        silence_lfo_source(synth, carrier_osc, wobble_osc);
        return;
    }
    send_lfo_carrier(synth, carrier_osc, wobble_osc, lfo, bpm);
    send_lfo_wobble(synth, wobble_osc, lfo, bpm);
}

void voice_lfo_source_set_rate(uint8_t synth, uint8_t carrier_osc,
                               uint8_t wobble_osc, const seq_lfo_t *lfo,
                               uint16_t bpm)
{
    if (!lfo) return;
    amy_event *e = begin_osc_event(synth, carrier_osc);
    e->freq_coefs[COEF_CONST] = lfo_rate_to_capped_hz(lfo->rate, bpm);
    amy_helpers_event_send(e);

    e = begin_osc_event(synth, wobble_osc);
    e->freq_coefs[COEF_CONST] = lfo_rate_to_capped_hz((note_div_t)lfo->wobble_rate, bpm);
    amy_helpers_event_send(e);
}

#define FILTER_AMP_PAN_DIST_TARGETS (LFO_TARGET_BIT(LFO_TARGET_FILTER) | \
                                     LFO_TARGET_BIT(LFO_TARGET_AMP) | \
                                     LFO_TARGET_BIT(LFO_TARGET_PAN) | LFO_TARGETS_DIST)

static uint8_t lfo_targets_on_osc(uint8_t osc, const lfo_target_map_t *map)
{
    uint16_t osc_bit = (uint16_t)(1u << osc);
    uint8_t  targets = 0u;
    if (map->filter_amp_pan_dist_osc_mask & osc_bit) targets |= FILTER_AMP_PAN_DIST_TARGETS;
    if (map->pitch_osc_mask & osc_bit) targets |= LFO_TARGET_BIT(LFO_TARGET_PITCH);
    if (map->scan_osc_mask & osc_bit)  targets |= LFO_TARGET_BIT(LFO_TARGET_SCAN);
    return targets;
}

static float if_targeted(uint8_t targets, lfo_target_t target, float mod_depth)
{
    return (targets & LFO_TARGET_BIT(target)) ? mod_depth : 0.0f;
}

static void set_lfo_mod_depths(amy_event *e, uint8_t mod_slot, const seq_lfo_t *lfo, uint8_t targets)
{
    const int mod_coef       = mod_slot ? COEF_MOD1 : COEF_MOD0;
    float     depth          = targets ? pct_to_fraction(lfo->depth) : 0.0f;
    float     filter_octaves = targets ? voice_lfo_filter_octaves(lfo) : 0.0f;

    e->filter_freq_coefs[mod_coef] = if_targeted(targets, LFO_TARGET_FILTER, filter_octaves);
    e->amp_coefs[mod_coef]  = if_targeted(targets, LFO_TARGET_AMP, depth * VOICE_LFO_DEPTH_AMP);
    e->freq_coefs[mod_coef] = if_targeted(targets, LFO_TARGET_PITCH, depth * VOICE_LFO_DEPTH_PITCH_OCT);
    e->duty_coefs[mod_coef] = if_targeted(targets, LFO_TARGET_SCAN, depth * VOICE_LFO_DEPTH_SCAN);
    e->pan_coefs[mod_coef]  = if_targeted(targets, LFO_TARGET_PAN, depth * VOICE_LFO_DEPTH_PAN);
    e->dist_drive_coefs[mod_coef] =
        if_targeted(targets, LFO_TARGET_DIST_DRIVE, depth * VOICE_LFO_DEPTH_DIST_DRIVE_OCT);
    e->dist_mix_coefs[mod_coef] =
        if_targeted(targets, LFO_TARGET_DIST_MIX, depth * VOICE_LFO_DEPTH_DIST_MIX);

    if (targets & LFO_TARGET_BIT(LFO_TARGET_PAN)) e->pan_coefs[COEF_CONST] = PAN_CENTER;
}

static void offset_lfo_amp_peak(uint8_t synth, uint8_t mod_slot, const seq_lfo_t *lfo,
                                uint8_t targets, const lfo_target_map_t *map)
{
    bool swings_amp = map->filter_amp_pan_dist_osc_mask != 0u &&
                      (targets & LFO_TARGET_BIT(LFO_TARGET_AMP));
    synth_level_set_lfo_headroom_gain(synth, mod_slot, swings_amp
        ? gain_offsetting_mod_peak(pct_to_fraction(lfo->depth) * VOICE_LFO_DEPTH_AMP) : 1.0f);
}

#define MOD_SYNTH_DISCONNECT 0xFFFEu
_Static_assert(MOD_SYNTH_DISCONNECT >= AMY_SYNTH_COUNT && MOD_SYNTH_DISCONNECT != UINT16_MAX,
               "AMY disconnects on a number past max_synths, but skips a field left at UINT16_MAX");

void voice_lfo_wire(uint8_t modulated_synth, uint8_t mod_slot, const lfo_target_map_t *map,
                    const seq_lfo_t *lfo, uint8_t lfo_synth)
{
    assert(mod_slot < NUM_MOD_SOURCES);
    bool     connected   = lfo && lfo->enabled && lfo->targets && lfo_synth != LFO_BANK_NONE;
    uint8_t  targets     = connected ? lfo->targets : 0u;
    uint16_t driven_oscs = (uint16_t)(map->filter_amp_pan_dist_osc_mask | map->pitch_osc_mask |
                                      map->scan_osc_mask);

    for (uint8_t osc = 0; (driven_oscs >> osc) != 0; osc++) {
        if (!(driven_oscs & (1u << osc))) continue;
        amy_event *e = begin_osc_event(modulated_synth, osc);
        e->mod_synth[mod_slot] = connected ? lfo_synth : MOD_SYNTH_DISCONNECT;
        set_lfo_mod_depths(e, mod_slot, lfo, targets & lfo_targets_on_osc(osc, map));
        amy_helpers_event_send(e);
    }
    offset_lfo_amp_peak(modulated_synth, mod_slot, lfo, targets, map);
}

#if !CONFIG_SEQ_LFO_SHARED
#define NATIVE_LFO1_MOD_SLOT 0u

void voice_apply_native_lfo(uint8_t synth, const seq_lfo_t *lfo,
                            uint16_t bpm, uint8_t carrier_osc,
                            uint8_t pitch_osc_mask,
                            uint8_t filter_amp_pan_dist_osc_mask)
{
    const lfo_target_map_t map = {
        .filter_amp_pan_dist_osc_mask = filter_amp_pan_dist_osc_mask,
        .pitch_osc_mask = pitch_osc_mask,
        .scan_osc_mask  = pitch_osc_mask,
    };
    const uint8_t mod_slot    = NATIVE_LFO1_MOD_SLOT;
    const uint8_t wobble_osc  = (uint8_t)(carrier_osc + 1u);
    bool          active      = lfo && lfo->enabled && lfo->targets;
    uint8_t       targets     = active ? lfo->targets : 0u;
    uint8_t       driven_oscs = (uint8_t)(filter_amp_pan_dist_osc_mask | pitch_osc_mask);

    for (uint8_t osc = 0; (driven_oscs >> osc) != 0; osc++) {
        if (!(driven_oscs & (1u << osc))) continue;
        amy_event *e = begin_osc_event(synth, osc);
        if (active) e->mod_source[mod_slot] = carrier_osc;
        set_lfo_mod_depths(e, mod_slot, lfo, targets & lfo_targets_on_osc(osc, &map));
        amy_helpers_event_send(e);
    }
    offset_lfo_amp_peak(synth, mod_slot, lfo, targets, &map);
    voice_lfo_source_apply(synth, carrier_osc, wobble_osc, active ? lfo : NULL, bpm);
}
#endif
