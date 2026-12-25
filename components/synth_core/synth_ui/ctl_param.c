#include "ctl_param.h"
#include "synth_ui/ui_mixer_quick.h"
#include "sequencer_core.h"
#include "arp_core.h"
#include "custompatches/drone_core.h"
#include "voice_config.h"
#include "display_text.h"
#include "seq_clamp.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Keep the two low-passes adjacent: a type between them lets the highs out at full level mid-turn. */
const uint8_t CTL_FILTER_TYPE_ORDER[CTL_FILTER_TYPE_ORDER_COUNT] = {
    SEQ_FILTER_LPF24, SEQ_FILTER_LPF, SEQ_FILTER_PHASER,
    SEQ_FILTER_NOTCH, SEQ_FILTER_HPF, SEQ_FILTER_BPF,
};
_Static_assert(CTL_FILTER_TYPE_ORDER_COUNT == SEQ_FILTER_COUNT - 1, "every filter type but NONE");

static const char *const s_filter_type_names[SEQ_FILTER_COUNT] = {
    [SEQ_FILTER_NONE]  = "NONE", [SEQ_FILTER_LPF]   = "LPF",  [SEQ_FILTER_BPF]    = "BPF",
    [SEQ_FILTER_HPF]   = "HPF",  [SEQ_FILTER_LPF24] = "LP24", [SEQ_FILTER_NOTCH]  = "NTCH",
    [SEQ_FILTER_PHASER] = "PHAS",
};

static const char *const s_labels[CTL_COUNT] = {
    [CTL_CUTOFF] = "CUT", [CTL_Q] = "Q", [CTL_FILTER_TYPE_ORDER_INDEX] = "TYP", [CTL_FILTER_ON] = "ON",
    [CTL_EG1_CUTOFF_DEPTH] = "DEP", [CTL_KEY_TRACK] = "KEY",
    [CTL_EG0_ATTACK] = "A", [CTL_EG0_DECAY] = "D", [CTL_EG0_SUSTAIN] = "S", [CTL_EG0_RELEASE] = "R",
    [CTL_EG1_ATTACK] = "A", [CTL_EG1_DECAY] = "D", [CTL_EG1_SUSTAIN] = "S", [CTL_EG1_RELEASE] = "R",
};

static const param_range_t s_range_cutoff_depth_octaves = { -8.0f, 8.0f, PARAM_LIN };
static const param_range_t s_range_key_track            = { 0.0f, 1.0f, PARAM_LIN };

#define CUTOFF_STEPS_PER_OCTAVE       12.0f
#define CUTOFF_FINE_STEPS_PER_OCTAVE  24.0f
#define Q_STEP_NORM                   0.02f
#define Q_FINE_STEP_NORM              0.005f
#define CUTOFF_DEPTH_STEP_OCTAVES     0.25f
#define CUTOFF_DEPTH_FINE_STEP_OCTAVES 0.05f
#define KEY_TRACK_STEP                0.05f
#define KEY_TRACK_FINE_STEP           0.01f
#define SUSTAIN_STEP_PCT              5.0f
#define SUSTAIN_FINE_STEP_PCT         1.0f
#define ENV_TIME_FINE_STEP_MS         1.0f

#define LAYER_READ_TRACK 0

enum { EG0, EG1 };

typedef enum { ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE, ENV_STAGE_COUNT } env_stage_t;
_Static_assert(CTL_EG0_RELEASE - CTL_EG0_ATTACK == ENV_RELEASE, "CTL_EG0_* follow env_stage_t");
_Static_assert(CTL_EG1_ATTACK - CTL_EG0_ATTACK == ENV_STAGE_COUNT, "CTL_EG1_* follow CTL_EG0_*");
_Static_assert(CTL_KEY_TRACK + 1 == CTL_EG0_ATTACK, "filter parameters come before the envelopes");

typedef struct { float ratio, min_step_ms; } env_time_step_t;
static const env_time_step_t s_env_time_steps[ENV_STAGE_COUNT] = {
    [ENV_ATTACK]  = { 1.04f, 1.0f },
    [ENV_DECAY]   = { 1.08f, 1.0f },
    [ENV_RELEASE] = { 1.10f, 2.0f },
};

static bool is_filter_param(ctl_param_id_t param) { return param < CTL_EG0_ATTACK; }
static uint8_t eg_of_param(ctl_param_id_t param)  { return (param >= CTL_EG1_ATTACK) ? EG1 : EG0; }
static env_stage_t env_stage_of_param(ctl_param_id_t param)
{
    return (env_stage_t)((param - CTL_EG0_ATTACK) % ENV_STAGE_COUNT);
}

typedef union {
    seq_filter_t filter;
    seq_env_t    env;
} param_block_t;

static float clamp_to_range(float value, const param_range_t *range)
{
    return SEQ_CLAMP_F32(value, range->min, range->max);
}

static bool is_melodic_layer(uint8_t layer)
{
    return layer < sequencer_core_get_num_layers()
        && sequencer_core_get_layer_type(layer) == SEQ_LAYER_MELODIC;
}

static uint8_t layer_track_count(uint8_t layer)
{
    uint8_t tracks = sequencer_core_get_layer_tracks(layer);
    return (tracks > SEQ_MAX_TRACKS) ? SEQ_MAX_TRACKS : tracks;
}

static mix_src_t track_source(uint8_t layer, uint8_t track)
{
    return (mix_src_t){ .kind = MIX_SRC_TRACK, .layer = layer, .track = track };
}

static bool get_track_envelope(uint8_t layer, uint8_t track, uint8_t eg, seq_env_t *env)
{
    return (eg == EG1) ? sequencer_core_get_melodic_eg1(layer, track, env)
                       : sequencer_core_get_melodic_eg0(layer, track, env);
}

static void set_track_envelope(uint8_t layer, uint8_t track, uint8_t eg, const seq_env_t *env)
{
    if (eg == EG1) sequencer_core_set_melodic_eg1(layer, track, env);
    else           sequencer_core_set_melodic_eg0(layer, track, env);
}

static bool get_filter(mix_src_t src, seq_filter_t *filter)
{
    switch (src.kind) {
        case MIX_SRC_TRACK: return sequencer_core_get_melodic_filter(src.layer, src.track, filter);
        case MIX_SRC_LAYER: return is_melodic_layer(src.layer)
                                && sequencer_core_get_melodic_filter(src.layer, LAYER_READ_TRACK, filter);
        case MIX_SRC_ARP:   arp_get_filter(filter);   return true;
        case MIX_SRC_DRONE: drone_get_filter(filter); return true;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            if (!live_play_is_ready()) return false;
            live_play_get_filter(filter);
            return true;
#endif
        default:
            return false;
    }
}

static void set_voice_filter(mix_src_t src, const seq_filter_t *filter)
{
    switch (src.kind) {
        case MIX_SRC_TRACK: sequencer_core_set_melodic_filter(src.layer, src.track, filter); break;
        case MIX_SRC_ARP:   arp_set_filter(filter);   break;
        case MIX_SRC_DRONE: drone_set_filter(filter); break;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:  live_play_set_filter(filter); break;
#endif
        default: break;
    }
}

static bool get_envelope(mix_src_t src, uint8_t eg, seq_env_t *env)
{
    switch (src.kind) {
        case MIX_SRC_TRACK: return get_track_envelope(src.layer, src.track, eg, env);
        case MIX_SRC_LAYER: return is_melodic_layer(src.layer)
                                && get_track_envelope(src.layer, LAYER_READ_TRACK, eg, env);
        case MIX_SRC_ARP:
            if (eg == EG1) arp_get_eg1(env); else arp_get_eg0(env);
            return true;
        case MIX_SRC_DRONE:
            if (eg == EG1) drone_get_eg1(env); else drone_get_eg0(env);
            return true;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            if (!live_play_is_ready()) return false;
            if (eg == EG1) live_play_get_eg1(env); else live_play_get_eg0(env);
            return true;
#endif
        default:
            return false;
    }
}

static void set_voice_envelope(mix_src_t src, uint8_t eg, const seq_env_t *env)
{
    switch (src.kind) {
        case MIX_SRC_TRACK: set_track_envelope(src.layer, src.track, eg, env); break;
        case MIX_SRC_ARP:
            if (eg == EG1) arp_set_eg1(env); else arp_set_eg0(env);
            break;
        case MIX_SRC_DRONE:
            if (eg == EG1) drone_set_eg1(env); else drone_set_eg0(env);
            break;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            if (eg == EG1) live_play_set_eg1(env); else live_play_set_eg0(env);
            break;
#endif
        default: break;
    }
}

static int filter_type_order_index(uint8_t filter_type)
{
    for (int i = 0; i < CTL_FILTER_TYPE_ORDER_COUNT; i++) {
        if (CTL_FILTER_TYPE_ORDER[i] == filter_type) return i;
    }
    return 0;
}

static float filter_param_value(const seq_filter_t *filter, ctl_param_id_t param)
{
    switch (param) {
        case CTL_CUTOFF:                  return filter->cutoff_hz;
        case CTL_Q:                       return filter->resonance;
        case CTL_FILTER_TYPE_ORDER_INDEX: return (float)filter_type_order_index(filter->filter_type);
        case CTL_FILTER_ON:               return filter->enabled ? 1.0f : 0.0f;
        case CTL_EG1_CUTOFF_DEPTH:        return filter->eg_depth[EG1][SEQ_EG_TARGET_CUTOFF];
        case CTL_KEY_TRACK:               return filter->key_track;
        default:                          return 0.0f;
    }
}

static void store_filter_param(seq_filter_t *filter, ctl_param_id_t param, float value)
{
    switch (param) {
        case CTL_CUTOFF:
            filter->cutoff_hz = clamp_to_range(value, &PARAM_RANGE_CUTOFF_HZ);
            break;
        case CTL_Q:
            filter->resonance = clamp_to_range(value, &PARAM_RANGE_Q);
            break;
        case CTL_FILTER_TYPE_ORDER_INDEX: {
            int order_index = SEQ_CLAMP_INT((int)lroundf(value), 0, CTL_FILTER_TYPE_ORDER_COUNT - 1);
            filter->filter_type = CTL_FILTER_TYPE_ORDER[order_index];
            break;
        }
        case CTL_FILTER_ON:
            filter->enabled = (value >= 0.5f);
            break;
        case CTL_EG1_CUTOFF_DEPTH: {
            float max_depth = seq_eg_depth_max(SEQ_EG_TARGET_CUTOFF);
            filter->eg_depth[EG1][SEQ_EG_TARGET_CUTOFF] =
                SEQ_CLAMP_F32(value, -max_depth, max_depth);
            break;
        }
        case CTL_KEY_TRACK:
            filter->key_track = clamp_to_range(value, &s_range_key_track);
            break;
        default:
            break;
    }
}

static float env_stage_value(const seq_env_t *env, env_stage_t stage)
{
    switch (stage) {
        case ENV_ATTACK:  return (float)env->attack_ms;
        case ENV_DECAY:   return (float)env->decay_ms;
        case ENV_SUSTAIN: return (float)env->sustain_pct;
        default:          return (float)env->release_ms;
    }
}

static void store_env_stage(seq_env_t *env, env_stage_t stage, float value)
{
    switch (stage) {
        case ENV_ATTACK:
            env->attack_ms = (uint32_t)lroundf(clamp_to_range(value, &PARAM_RANGE_ENV_ATTACK_MS));
            break;
        case ENV_DECAY:
            env->decay_ms = (uint32_t)lroundf(clamp_to_range(value, &PARAM_RANGE_ENV_DECAY_MS));
            break;
        case ENV_SUSTAIN:
            env->sustain_pct = (uint8_t)lroundf(clamp_to_range(value, &PARAM_RANGE_ENV_SUSTAIN_PCT));
            break;
        default:
            env->release_ms = (uint32_t)lroundf(clamp_to_range(value, &PARAM_RANGE_ENV_RELEASE_MS));
            break;
    }
}

static bool read_param_block(mix_src_t src, ctl_param_id_t param, param_block_t *block)
{
    return is_filter_param(param) ? get_filter(src, &block->filter)
                                  : get_envelope(src, eg_of_param(param), &block->env);
}

static void write_voice_param_block(mix_src_t src, ctl_param_id_t param, const param_block_t *block)
{
    if (is_filter_param(param)) set_voice_filter(src, &block->filter);
    else                        set_voice_envelope(src, eg_of_param(param), &block->env);
}

static float param_value(const param_block_t *block, ctl_param_id_t param)
{
    return is_filter_param(param) ? filter_param_value(&block->filter, param)
                                  : env_stage_value(&block->env, env_stage_of_param(param));
}

static void store_param(param_block_t *block, ctl_param_id_t param, float value)
{
    if (is_filter_param(param)) store_filter_param(&block->filter, param, value);
    else                        store_env_stage(&block->env, env_stage_of_param(param), value);
}

static bool set_voice_param(mix_src_t src, ctl_param_id_t param, float value)
{
    param_block_t block;
    if (!read_param_block(src, param, &block)) return false;
    store_param(&block, param, value);
    write_voice_param_block(src, param, &block);
    return true;
}

static bool set_every_track_to(uint8_t layer, ctl_param_id_t param, float value)
{
    param_block_t blocks[SEQ_MAX_TRACKS];
    uint8_t tracks = layer_track_count(layer);
    for (uint8_t track = 0; track < tracks; track++) {
        if (!read_param_block(track_source(layer, track), param, &blocks[track])) return false;
        store_param(&blocks[track], param, value);
    }
    for (uint8_t track = 0; track < tracks; track++)
        write_voice_param_block(track_source(layer, track), param, &blocks[track]);
    return tracks > 0;
}

bool ctl_param_has(mix_src_t src, ctl_param_id_t param)
{
    float unused_value;
    return ctl_param_get(src, param, &unused_value);
}

bool ctl_param_get(mix_src_t src, ctl_param_id_t param, float *value)
{
    param_block_t block;
    if (param >= CTL_COUNT || !read_param_block(src, param, &block)) return false;
    *value = param_value(&block, param);
    return true;
}

bool ctl_param_set(mix_src_t src, ctl_param_id_t param, float value)
{
    if (param >= CTL_COUNT) return false;
    if (src.kind != MIX_SRC_LAYER) return set_voice_param(src, param, value);
    return is_melodic_layer(src.layer) && set_every_track_to(src.layer, param, value);
}

bool ctl_param_set_norm(mix_src_t src, ctl_param_id_t param, float norm)
{
    const param_range_t *range = ctl_param_range(param);
    if (!range) return false;
    return ctl_param_set(src, param, param_range_from_norm(range, norm));
}

static float step_filter_param(ctl_param_id_t param, float value, int detents, bool fine)
{
    switch (param) {
        case CTL_CUTOFF: {
            float steps_per_octave = fine ? CUTOFF_FINE_STEPS_PER_OCTAVE : CUTOFF_STEPS_PER_OCTAVE;
            return value * exp2f((float)detents / steps_per_octave);
        }
        case CTL_Q: {
            float step_norm = fine ? Q_FINE_STEP_NORM : Q_STEP_NORM;
            float norm = param_range_to_norm(&PARAM_RANGE_Q, value) + (float)detents * step_norm;
            return param_range_from_norm(&PARAM_RANGE_Q, norm);
        }
        case CTL_FILTER_TYPE_ORDER_INDEX: {
            int order_index = ((int)value + detents) % CTL_FILTER_TYPE_ORDER_COUNT;
            if (order_index < 0) order_index += CTL_FILTER_TYPE_ORDER_COUNT;
            return (float)order_index;
        }
        case CTL_FILTER_ON:
            return (value >= 0.5f) ? 0.0f : 1.0f;
        case CTL_EG1_CUTOFF_DEPTH:
            return value + (float)detents * (fine ? CUTOFF_DEPTH_FINE_STEP_OCTAVES
                                                  : CUTOFF_DEPTH_STEP_OCTAVES);
        case CTL_KEY_TRACK:
            return value + (float)detents * (fine ? KEY_TRACK_FINE_STEP : KEY_TRACK_STEP);
        default:
            return value;
    }
}

static float step_env_time_by_ratio(float ms, const env_time_step_t *step, int detents)
{
    for (; detents > 0; detents--) ms = fmaxf(ms * step->ratio, ms + step->min_step_ms);
    for (; detents < 0; detents++) ms = fminf(ms / step->ratio, ms - step->min_step_ms);
    return ms;
}

static float step_env_stage(env_stage_t stage, float value, int detents, bool fine)
{
    if (stage == ENV_SUSTAIN)
        return value + (float)detents * (fine ? SUSTAIN_FINE_STEP_PCT : SUSTAIN_STEP_PCT);
    if (fine) return value + (float)detents * ENV_TIME_FINE_STEP_MS;
    return step_env_time_by_ratio(value, &s_env_time_steps[stage], detents);
}

bool ctl_param_step(mix_src_t src, ctl_param_id_t param, int detents, bool fine)
{
    float value;
    if (!ctl_param_get(src, param, &value)) return false;
    if (detents == 0) return true;
    value = is_filter_param(param)
          ? step_filter_param(param, value, detents, fine)
          : step_env_stage(env_stage_of_param(param), value, detents, fine);
    return ctl_param_set(src, param, value);
}

static void write_cutoff_text(float cutoff_hz, char text[CTL_PARAM_TEXT_SIZE])
{
    _Static_assert(CTL_PARAM_TEXT_SIZE == HZ_LABEL_SIZE, "the label fills the text");
    display_hz_label(text, cutoff_hz);
}

static void write_filter_param_text(const seq_filter_t *filter, ctl_param_id_t param,
                                    char text[CTL_PARAM_TEXT_SIZE])
{
    switch (param) {
        case CTL_CUTOFF:
            write_cutoff_text(filter->cutoff_hz, text);
            break;
        case CTL_Q:
            snprintf(text, CTL_PARAM_TEXT_SIZE, "%.2f", (double)filter->resonance);
            break;
        case CTL_FILTER_TYPE_ORDER_INDEX:
            snprintf(text, CTL_PARAM_TEXT_SIZE, "%s",
                     (filter->filter_type < SEQ_FILTER_COUNT)
                         ? s_filter_type_names[filter->filter_type] : "?");
            break;
        case CTL_FILTER_ON:
            snprintf(text, CTL_PARAM_TEXT_SIZE, "%s", filter->enabled ? "ON" : "OFF");
            break;
        case CTL_EG1_CUTOFF_DEPTH:
            snprintf(text, CTL_PARAM_TEXT_SIZE, "%+.1f",
                     (double)filter->eg_depth[EG1][SEQ_EG_TARGET_CUTOFF]);
            break;
        default:
            snprintf(text, CTL_PARAM_TEXT_SIZE, "%u%%",
                     (unsigned)lroundf(filter->key_track * 100.0f));
            break;
    }
}

static void write_env_time_text(unsigned ms, char text[CTL_PARAM_TEXT_SIZE])
{
    const unsigned longest_four_digit_ms = 9999;
    if (ms <= longest_four_digit_ms) {
        snprintf(text, CTL_PARAM_TEXT_SIZE, "%u", ms);
    } else {
        unsigned capped_ms = (ms > VOICE_ENV_TIME_MAX_MS) ? VOICE_ENV_TIME_MAX_MS : ms;
        snprintf(text, CTL_PARAM_TEXT_SIZE, "%us", capped_ms / 1000u);
    }
}

static void write_env_stage_text(const seq_env_t *env, env_stage_t stage,
                                 char text[CTL_PARAM_TEXT_SIZE])
{
    if (stage == ENV_SUSTAIN) snprintf(text, CTL_PARAM_TEXT_SIZE, "%u%%", env->sustain_pct);
    else                      write_env_time_text((unsigned)env_stage_value(env, stage), text);
}

void ctl_param_text(mix_src_t src, ctl_param_id_t param, char text[CTL_PARAM_TEXT_SIZE])
{
    param_block_t block;
    text[0] = '\0';
    if (param >= CTL_COUNT || !read_param_block(src, param, &block)) return;
    if (is_filter_param(param)) write_filter_param_text(&block.filter, param, text);
    else                        write_env_stage_text(&block.env, env_stage_of_param(param), text);
}

const char *ctl_param_label(ctl_param_id_t param)
{
    return (param < CTL_COUNT) ? s_labels[param] : "";
}

const param_range_t *ctl_param_range(ctl_param_id_t param)
{
    switch (param) {
        case CTL_CUTOFF:                            return &PARAM_RANGE_CUTOFF_HZ;
        case CTL_Q:                                 return &PARAM_RANGE_Q;
        case CTL_EG1_CUTOFF_DEPTH:                  return &s_range_cutoff_depth_octaves;
        case CTL_KEY_TRACK:                         return &s_range_key_track;
        case CTL_EG0_ATTACK: case CTL_EG1_ATTACK:   return &PARAM_RANGE_ENV_ATTACK_MS;
        case CTL_EG0_DECAY: case CTL_EG1_DECAY:     return &PARAM_RANGE_ENV_DECAY_MS;
        case CTL_EG0_SUSTAIN: case CTL_EG1_SUSTAIN: return &PARAM_RANGE_ENV_SUSTAIN_PCT;
        case CTL_EG0_RELEASE: case CTL_EG1_RELEASE: return &PARAM_RANGE_ENV_RELEASE_MS;
        default:                                    return NULL;
    }
}

void ctl_param_snapshot(mix_src_t src, ctl_snapshot_t *snapshot)
{
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->has_filter = get_filter(src, &snapshot->filter);
    snapshot->has_eg0    = get_envelope(src, EG0, &snapshot->eg0);
    snapshot->has_eg1    = get_envelope(src, EG1, &snapshot->eg1);
}

static void restore_voice(mix_src_t src, const ctl_snapshot_t *snapshot)
{
    if (snapshot->has_filter) set_voice_filter(src, &snapshot->filter);
    if (snapshot->has_eg0)    set_voice_envelope(src, EG0, &snapshot->eg0);
    if (snapshot->has_eg1)    set_voice_envelope(src, EG1, &snapshot->eg1);
}

static void restore_every_track(uint8_t layer, const ctl_snapshot_t *snapshot)
{
    uint8_t tracks = layer_track_count(layer);
    for (uint8_t track = 0; track < tracks; track++) restore_voice(track_source(layer, track), snapshot);
}

void ctl_param_restore(mix_src_t src, const ctl_snapshot_t *snapshot)
{
    if (src.kind != MIX_SRC_LAYER)        restore_voice(src, snapshot);
    else if (is_melodic_layer(src.layer)) restore_every_track(src.layer, snapshot);
}
