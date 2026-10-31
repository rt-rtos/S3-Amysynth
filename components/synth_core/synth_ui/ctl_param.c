#include "ctl_param.h"
#include "synth_ui/ui_mixer_quick.h"      /* PARAM_RANGE_CUTOFF_HZ, PARAM_RANGE_Q */
#include "sequencer_core.h"
#include "arp_core.h"
#include "custompatches/drone_core.h"
#include "voice_config.h"                 /* VOICE_ENV_*, PARAM_RANGE_ENV_* */
#include "display_text.h"                 /* display_hz_label */
#include "seq_clamp.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Filter and envelope parameters by target: contract in ctl_param.h. */

const uint8_t CTL_FILTER_TYPE_ORDER[CTL_FILTER_TYPE_ORDER_COUNT] = {
    SEQ_FILTER_LPF24, SEQ_FILTER_LPF, SEQ_FILTER_PHASER,
    SEQ_FILTER_NOTCH, SEQ_FILTER_HPF, SEQ_FILTER_BPF,
};

/* Four-character type names by SEQ_FILTER_* value. */
static const char *const s_type_short[SEQ_FILTER_COUNT] = {
    [SEQ_FILTER_NONE]  = "NONE", [SEQ_FILTER_LPF]   = "LPF",  [SEQ_FILTER_BPF]    = "BPF",
    [SEQ_FILTER_HPF]   = "HPF",  [SEQ_FILTER_LPF24] = "LP24", [SEQ_FILTER_NOTCH]  = "NTCH",
    [SEQ_FILTER_PHASER] = "PHAS",
};

static const char *const s_labels[CTL_COUNT] = {
    [CTL_CUTOFF] = "CUT", [CTL_Q] = "Q", [CTL_FILT_TYPE] = "TYP", [CTL_FILT_ON] = "ON",
    [CTL_EG_DEPTH_CUT] = "DEP", [CTL_KEY_TRACK] = "KEY",
    [CTL_EG0_A] = "A", [CTL_EG0_D] = "D", [CTL_EG0_S] = "S", [CTL_EG0_R] = "R",
    [CTL_EG1_A] = "A", [CTL_EG1_D] = "D", [CTL_EG1_S] = "S", [CTL_EG1_R] = "R",
};

/* seq_eg_depth_max(SEQ_EGT_CUTOFF) octaves either way. */
static const param_range_t s_range_eg_depth = { -8.0f, 8.0f, PARAM_LIN };
static const param_range_t s_range_key_track = { 0.0f, 1.0f, PARAM_LIN };

#define Q_STEP_NORM       0.02f
#define Q_FINE_NORM       0.005f
#define DEPTH_STEP        0.25f
#define DEPTH_FINE        0.05f
#define KEY_STEP          0.05f
#define KEY_FINE          0.01f
#define SUSTAIN_STEP      5
#define SUSTAIN_FINE      1

/* Envelope fields in A, D, S, R order. */
enum { ENV_A = 0, ENV_D, ENV_S, ENV_R };

/* The ADSR editor's time stride per field (grx_ratio / grx_stride in
 * ui_editors.c); S is not a time. */
static const float s_env_ratio[4]  = { 1.04f, 1.08f, 1.0f, 1.10f };
static const float s_env_stride[4] = { 1.0f,  1.0f,  1.0f, 2.0f  };

static bool is_filter_param(ctl_param_id_t p) { return p <= CTL_KEY_TRACK; }
static uint8_t env_of(ctl_param_id_t p)       { return (p >= CTL_EG1_A) ? 1 : 0; }
static uint8_t env_field(ctl_param_id_t p)    { return (uint8_t)((p - CTL_EG0_A) & 3u); }

static bool is_melodic_layer(uint8_t layer)
{
    return layer < sequencer_core_get_num_layers()
        && sequencer_core_get_layer_type(layer) == SEQ_LAYER_MELODIC;
}

static uint8_t layer_rows(uint8_t layer)
{
    uint8_t tracks = sequencer_core_get_layer_tracks(layer);
    return (tracks > SEQ_TRACKS) ? SEQ_TRACKS : tracks;
}

#if CONFIG_SYNTH_WIRELESS
#define LIVE_READY() live_play_is_ready()
#else
#define LIVE_READY() false
#endif

/* ── Block access: the filter, EG0 or EG1 of one target ── */

static bool row_env_get(uint8_t l, uint8_t r, uint8_t eg, seq_env_t *e)
{
    return eg ? sequencer_core_get_melodic_envelope2(l, r, e)
              : sequencer_core_get_melodic_envelope(l, r, e);
}

static void row_env_set(uint8_t l, uint8_t r, uint8_t eg, const seq_env_t *e)
{
    if (eg) sequencer_core_set_melodic_envelope2(l, r, e);
    else    sequencer_core_set_melodic_envelope(l, r, e);
}

static bool filt_get(mix_src_t t, seq_filter_t *f)
{
    switch (t.kind) {
        case MIX_SRC_TRACK:
            return sequencer_core_get_melodic_filter(t.a, t.b, f);
        case MIX_SRC_LAYER: {
            if (!is_melodic_layer(t.a)) return false;
            uint8_t rows = layer_rows(t.a);
            for (uint8_t r = 0; r < rows; r++) {
                if (sequencer_core_get_melodic_filter(t.a, r, f)) return true;
            }
            return false;
        }
        case MIX_SRC_ARP:   arp_get_filter(f);   return true;
        case MIX_SRC_DRONE: drone_get_filter(f); return true;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            if (!live_play_is_ready()) return false;
            live_play_get_filter(f);
            return true;
#endif
        default:
            return false;
    }
}

/* A whole block onto a single-instance target or a TRACK row. */
static void filt_set_one(mix_src_t t, const seq_filter_t *f)
{
    switch (t.kind) {
        case MIX_SRC_TRACK: sequencer_core_set_melodic_filter(t.a, t.b, f); break;
        case MIX_SRC_ARP:   arp_set_filter(f);   break;
        case MIX_SRC_DRONE: drone_set_filter(f); break;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:  live_play_set_filter(f); break;
#endif
        default: break;
    }
}

static bool env_get(mix_src_t t, uint8_t eg, seq_env_t *e)
{
    switch (t.kind) {
        case MIX_SRC_TRACK:
            return row_env_get(t.a, t.b, eg, e);
        case MIX_SRC_LAYER: {
            if (!is_melodic_layer(t.a)) return false;
            uint8_t rows = layer_rows(t.a);
            for (uint8_t r = 0; r < rows; r++) {
                if (row_env_get(t.a, r, eg, e)) return true;
            }
            return false;
        }
        case MIX_SRC_ARP:
            if (eg) arp_get_envelope2(e); else arp_get_envelope(e);
            return true;
        case MIX_SRC_DRONE:
            if (eg) drone_get_envelope2(e); else drone_get_envelope(e);
            return true;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            if (!live_play_is_ready()) return false;
            if (eg) live_play_get_envelope2(e); else live_play_get_envelope(e);
            return true;
#endif
        default:
            return false;
    }
}

static void env_set_one(mix_src_t t, uint8_t eg, const seq_env_t *e)
{
    switch (t.kind) {
        case MIX_SRC_TRACK: row_env_set(t.a, t.b, eg, e); break;
        case MIX_SRC_ARP:
            if (eg) arp_set_envelope2(e); else arp_set_envelope(e);
            break;
        case MIX_SRC_DRONE:
            if (eg) drone_set_envelope2(e); else drone_set_envelope(e);
            break;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            if (eg) live_play_set_envelope2(e); else live_play_set_envelope(e);
            break;
#endif
        default: break;
    }
}

/* ── One field: read, replace with clamp, write ── */

static int type_index(uint8_t type)
{
    for (int i = 0; i < CTL_FILTER_TYPE_ORDER_COUNT; i++) {
        if (CTL_FILTER_TYPE_ORDER[i] == type) return i;
    }
    return 0;   /* an unknown stored type resolves to the first, as the editor */
}

static float filt_field(const seq_filter_t *f, ctl_param_id_t p)
{
    switch (p) {
        case CTL_CUTOFF:       return f->cutoff_hz;
        case CTL_Q:            return f->resonance;
        case CTL_FILT_TYPE:    return (float)type_index(f->filter_type);
        case CTL_FILT_ON:      return f->enabled ? 1.0f : 0.0f;
        case CTL_EG_DEPTH_CUT: return f->eg_depth[1][SEQ_EGT_CUTOFF];
        case CTL_KEY_TRACK:    return f->key_track;
        default:               return 0.0f;
    }
}

static void filt_put(seq_filter_t *f, ctl_param_id_t p, float v)
{
    switch (p) {
        case CTL_CUTOFF:
            f->cutoff_hz = SEQ_CLAMP_F32(v, PARAM_RANGE_CUTOFF_HZ.min, PARAM_RANGE_CUTOFF_HZ.max);
            break;
        case CTL_Q:
            f->resonance = SEQ_CLAMP_F32(v, PARAM_RANGE_Q.min, PARAM_RANGE_Q.max);
            break;
        case CTL_FILT_TYPE: {
            int i = SEQ_CLAMP_INT((int)lroundf(v), 0, CTL_FILTER_TYPE_ORDER_COUNT - 1);
            f->filter_type = CTL_FILTER_TYPE_ORDER[i];
            break;
        }
        case CTL_FILT_ON:
            f->enabled = (v >= 0.5f);
            break;
        case CTL_EG_DEPTH_CUT: {
            float m = seq_eg_depth_max(SEQ_EGT_CUTOFF);
            f->eg_depth[1][SEQ_EGT_CUTOFF] = SEQ_CLAMP_F32(v, -m, m);
            break;
        }
        case CTL_KEY_TRACK:
            f->key_track = SEQ_CLAMP_F32(v, s_range_key_track.min, s_range_key_track.max);
            break;
        default:
            break;
    }
}

static float env_value(const seq_env_t *e, uint8_t k)
{
    switch (k) {
        case ENV_A: return (float)e->attack_ms;
        case ENV_D: return (float)e->decay_ms;
        case ENV_S: return (float)e->sustain_pct;
        default:    return (float)e->release_ms;
    }
}

static void env_put(seq_env_t *e, uint8_t k, float v)
{
    switch (k) {
        case ENV_A:
            e->attack_ms = (uint32_t)lroundf(SEQ_CLAMP_F32(v, (float)VOICE_ENV_ATTACK_MIN_MS,
                                                          (float)VOICE_ENV_TIME_MAX_MS));
            break;
        case ENV_D:
            e->decay_ms = (uint32_t)lroundf(SEQ_CLAMP_F32(v, 0.0f, (float)VOICE_ENV_TIME_MAX_MS));
            break;
        case ENV_S:
            e->sustain_pct = (uint8_t)lroundf(SEQ_CLAMP_F32(v, 0.0f, (float)VOICE_ENV_SUSTAIN_MAX_PCT));
            break;
        default:
            e->release_ms = (uint32_t)lroundf(SEQ_CLAMP_F32(v, (float)VOICE_ENV_RELEASE_MIN_MS,
                                                           (float)VOICE_ENV_TIME_MAX_MS));
            break;
    }
}

static bool filt_edit(mix_src_t t, ctl_param_id_t p, float v)
{
    if (t.kind == MIX_SRC_LAYER) {
        if (!is_melodic_layer(t.a)) return false;
        /* Read every row before writing any: in LAYER patch scope the rows
         * share one block and a set fans out to the peers. */
        uint8_t rows = layer_rows(t.a);
        seq_filter_t fs[SEQ_TRACKS];
        bool have[SEQ_TRACKS];
        bool any = false;
        for (uint8_t r = 0; r < rows; r++) {
            have[r] = sequencer_core_get_melodic_filter(t.a, r, &fs[r]);
            if (have[r]) filt_put(&fs[r], p, v);
        }
        for (uint8_t r = 0; r < rows; r++) {
            if (have[r]) { sequencer_core_set_melodic_filter(t.a, r, &fs[r]); any = true; }
        }
        return any;
    }
    seq_filter_t f;
    if (!filt_get(t, &f)) return false;
    filt_put(&f, p, v);
    filt_set_one(t, &f);
    return true;
}

static bool env_edit(mix_src_t t, uint8_t eg, uint8_t k, float v)
{
    if (t.kind == MIX_SRC_LAYER) {
        if (!is_melodic_layer(t.a)) return false;
        uint8_t rows = layer_rows(t.a);
        seq_env_t es[SEQ_TRACKS];
        bool have[SEQ_TRACKS];
        bool any = false;
        for (uint8_t r = 0; r < rows; r++) {
            have[r] = row_env_get(t.a, r, eg, &es[r]);
            if (have[r]) env_put(&es[r], k, v);
        }
        for (uint8_t r = 0; r < rows; r++) {
            if (have[r]) { row_env_set(t.a, r, eg, &es[r]); any = true; }
        }
        return any;
    }
    seq_env_t e;
    if (!env_get(t, eg, &e)) return false;
    env_put(&e, k, v);
    env_set_one(t, eg, &e);
    return true;
}

/* ── Public ── */

bool ctl_param_has(mix_src_t t, ctl_param_id_t p)
{
    float v;
    return ctl_param_get(t, p, &v);
}

bool ctl_param_get(mix_src_t t, ctl_param_id_t p, float *out)
{
    if (p >= CTL_COUNT) return false;
    if (is_filter_param(p)) {
        seq_filter_t f;
        if (!filt_get(t, &f)) return false;
        *out = filt_field(&f, p);
        return true;
    }
    seq_env_t e;
    if (!env_get(t, env_of(p), &e)) return false;
    *out = env_value(&e, env_field(p));
    return true;
}

bool ctl_param_set(mix_src_t t, ctl_param_id_t p, float v)
{
    if (p >= CTL_COUNT) return false;
    if (is_filter_param(p)) return filt_edit(t, p, v);
    return env_edit(t, env_of(p), env_field(p), v);
}

bool ctl_param_set_norm(mix_src_t t, ctl_param_id_t p, float norm)
{
    const param_range_t *r = ctl_param_range(p);
    if (!r) return false;
    return ctl_param_set(t, p, param_range_from_norm(r, norm));
}

/* The ADSR editor's stride: per detent the larger (up) or smaller (down) of
 * a ratio and a minimum ms step. */
static float env_time_step(float ms, uint8_t k, int detents)
{
    float ratio  = s_env_ratio[k];
    float stride = s_env_stride[k];
    for (int n = detents; n > 0; --n) {
        float g = ms * ratio;
        ms = (g > ms + stride) ? g : ms + stride;
    }
    for (int n = detents; n < 0; ++n) {
        float g = ms / ratio;
        ms = (g < ms - stride) ? g : ms - stride;
    }
    return ms;
}

bool ctl_param_step(mix_src_t t, ctl_param_id_t p, int detents, bool fine)
{
    float v;
    if (!ctl_param_get(t, p, &v)) return false;
    if (detents == 0) return true;
    float d = (float)detents;
    switch (p) {
        case CTL_CUTOFF:
            v *= exp2f(d / (fine ? 24.0f : 12.0f));
            break;
        case CTL_Q: {
            float n = param_range_to_norm(&PARAM_RANGE_Q, v) + d * (fine ? Q_FINE_NORM : Q_STEP_NORM);
            v = param_range_from_norm(&PARAM_RANGE_Q, n);
            break;
        }
        case CTL_FILT_TYPE: {
            int i = ((int)v + detents) % CTL_FILTER_TYPE_ORDER_COUNT;
            if (i < 0) i += CTL_FILTER_TYPE_ORDER_COUNT;
            v = (float)i;
            break;
        }
        case CTL_FILT_ON:
            v = (v >= 0.5f) ? 0.0f : 1.0f;
            break;
        case CTL_EG_DEPTH_CUT:
            v += d * (fine ? DEPTH_FINE : DEPTH_STEP);
            break;
        case CTL_KEY_TRACK:
            v += d * (fine ? KEY_FINE : KEY_STEP);
            break;
        default: {
            uint8_t k = env_field(p);
            if (k == ENV_S)  v += d * (float)(fine ? SUSTAIN_FINE : SUSTAIN_STEP);
            else if (fine)   v += d;
            else             v = env_time_step(v, k, detents);
            break;
        }
    }
    return ctl_param_set(t, p, v);
}

void ctl_param_text(mix_src_t t, ctl_param_id_t p, char out[5])
{
    out[0] = '\0';
    if (p >= CTL_COUNT) return;
    if (is_filter_param(p)) {
        seq_filter_t f;
        if (!filt_get(t, &f)) return;
        switch (p) {
            case CTL_CUTOFF: {
                char hz[6];
                display_hz_label(hz, f.cutoff_hz);
                memcpy(out, hz, 4);   /* at most four characters by construction */
                out[4] = '\0';
                break;
            }
            case CTL_Q:
                snprintf(out, 5, "%.2f", (double)f.resonance);
                break;
            case CTL_FILT_TYPE:
                snprintf(out, 5, "%s",
                         (f.filter_type < SEQ_FILTER_COUNT) ? s_type_short[f.filter_type] : "?");
                break;
            case CTL_FILT_ON:
                snprintf(out, 5, "%s", f.enabled ? "ON" : "OFF");
                break;
            case CTL_EG_DEPTH_CUT:
                snprintf(out, 5, "%+.1f", (double)f.eg_depth[1][SEQ_EGT_CUTOFF]);
                break;
            default:   /* CTL_KEY_TRACK */
                snprintf(out, 5, "%u%%", (unsigned)lroundf(f.key_track * 100.0f));
                break;
        }
        return;
    }
    seq_env_t e;
    if (!env_get(t, env_of(p), &e)) return;
    uint8_t k = env_field(p);
    unsigned v = (unsigned)lroundf(env_value(&e, k));
    if (k == ENV_S)       snprintf(out, 5, "%u%%", v);
    else if (v < 10000u)  snprintf(out, 5, "%u", v);
    else snprintf(out, 5, "%us", ((v > VOICE_ENV_TIME_MAX_MS) ? VOICE_ENV_TIME_MAX_MS : v) / 1000u);
}

const char *ctl_param_label(ctl_param_id_t p)
{
    return (p < CTL_COUNT) ? s_labels[p] : "";
}

const param_range_t *ctl_param_range(ctl_param_id_t p)
{
    switch (p) {
        case CTL_CUTOFF:       return &PARAM_RANGE_CUTOFF_HZ;
        case CTL_Q:            return &PARAM_RANGE_Q;
        case CTL_EG_DEPTH_CUT: return &s_range_eg_depth;
        case CTL_KEY_TRACK:    return &s_range_key_track;
        case CTL_EG0_A: case CTL_EG1_A: return &PARAM_RANGE_ENV_ATTACK_MS;
        case CTL_EG0_D: case CTL_EG1_D: return &PARAM_RANGE_ENV_DECAY_MS;
        case CTL_EG0_S: case CTL_EG1_S: return &PARAM_RANGE_ENV_SUSTAIN_PCT;
        case CTL_EG0_R: case CTL_EG1_R: return &PARAM_RANGE_ENV_RELEASE_MS;
        default:               return NULL;
    }
}

void ctl_param_snapshot(mix_src_t t, ctl_snapshot_t *s)
{
    memset(s, 0, sizeof(*s));
    s->has_f  = filt_get(t, &s->f);
    s->has_e0 = env_get(t, 0, &s->e0);
    s->has_e1 = env_get(t, 1, &s->e1);
}

static void restore_layer(uint8_t l, const ctl_snapshot_t *s)
{
    uint8_t rows = layer_rows(l);
    for (uint8_t r = 0; r < rows; r++) {
        seq_filter_t f;
        seq_env_t e;
        if (s->has_f && sequencer_core_get_melodic_filter(l, r, &f))
            sequencer_core_set_melodic_filter(l, r, &s->f);
        if (s->has_e0 && row_env_get(l, r, 0, &e)) row_env_set(l, r, 0, &s->e0);
        if (s->has_e1 && row_env_get(l, r, 1, &e)) row_env_set(l, r, 1, &s->e1);
    }
}

void ctl_param_restore(mix_src_t t, const ctl_snapshot_t *s)
{
    if (t.kind == MIX_SRC_LAYER) {
        if (is_melodic_layer(t.a)) restore_layer(t.a, s);
        return;
    }
    if (t.kind == MIX_SRC_LIVE && !LIVE_READY()) return;
    if (s->has_f)  filt_set_one(t, &s->f);
    if (s->has_e0) env_set_one(t, 0, &s->e0);
    if (s->has_e1) env_set_one(t, 1, &s->e1);
}
