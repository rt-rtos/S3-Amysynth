#include "synth_ui/ui_mixer_quick.h"
#include "synth_ui/synth_ui_internal.h"
#include "sequencer_core.h"
#include "seq_core_config.h"
#include "arp_core.h"
#include "custompatches/drone_core.h"
#include "custompatches/drone_common.h"
#include "display_text.h"
#include "seq_clamp.h"
#include "voice_config.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SWING_STEP_PERCENT   2
#define GLIDE_STEP_MS        5

typedef enum {
    QUICK_NONE = 0,
    QUICK_CUTOFF,
    QUICK_GATE,
    QUICK_SWING,
    QUICK_OCTAVES,
    QUICK_GLIDE,
    QUICK_PATTERN,
    QUICK_ROOT_NOTE,
    QUICK_REPEAT_RATE,
    QUICK_PARAM_COUNT
} quick_param_t;

static const char *const k_param_labels[QUICK_PARAM_COUNT] = {
    [QUICK_NONE]        = "",
    [QUICK_CUTOFF]      = "CUT",
    [QUICK_GATE]        = "GAT",
    [QUICK_SWING]       = "SWG",
    [QUICK_OCTAVES]     = "OCT",
    [QUICK_GLIDE]       = "GLD",
    [QUICK_PATTERN]     = "PAT",
    [QUICK_ROOT_NOTE]   = "RT",
    [QUICK_REPEAT_RATE] = "RPT",
};

static const char *const k_pattern_labels[DRONE_PAT_COUNT] = {
    [DRONE_PAT_FULL]    = "FULL",
    [DRONE_PAT_FOUR]    = "FOUR",
    [DRONE_PAT_OFFBEAT] = "OFFB",
    [DRONE_PAT_GALLOP]  = "GALP",
    [DRONE_PAT_DUB]     = "DUB",
};

typedef struct {
    quick_param_t slot[MIXER_QUICK_SLOT_COUNT];
} quick_params_t;

static const quick_params_t k_no_params            = {{ QUICK_NONE }};
static const quick_params_t k_melodic_layer_params = {{ QUICK_CUTOFF, QUICK_GATE }};
static const quick_params_t k_drum_layer_params    = {{ QUICK_SWING }};
static const quick_params_t k_track_params         = {{ QUICK_REPEAT_RATE }};
static const quick_params_t k_arp_params           = {{ QUICK_OCTAVES, QUICK_GLIDE, QUICK_REPEAT_RATE }};
static const quick_params_t k_drone_params         = {{ QUICK_ROOT_NOTE, QUICK_CUTOFF, QUICK_PATTERN }};
#if CONFIG_SYNTH_WIRELESS
static const quick_params_t k_live_params          = {{ QUICK_GLIDE, QUICK_CUTOFF }};
#endif

static const quick_params_t *layer_params(uint8_t layer)
{
    if (layer >= sequencer_core_get_num_layers()) return &k_no_params;
    return sequencer_core_get_layer_type(layer) == SEQ_LAYER_DRUM ? &k_drum_layer_params
                                                                  : &k_melodic_layer_params;
}

static const quick_params_t *source_params(mix_src_t src)
{
    switch (src.kind) {
        case MIX_SRC_LAYER: return layer_params(src.layer);
        case MIX_SRC_TRACK: return &k_track_params;
        case MIX_SRC_ARP:   return &k_arp_params;
        case MIX_SRC_DRONE: return &k_drone_params;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:  return &k_live_params;
#endif
        default:            return &k_no_params;
    }
}

static quick_param_t param_in_slot(mix_src_t src, uint8_t slot)
{
    return (slot < MIXER_QUICK_SLOT_COUNT) ? source_params(src)->slot[slot] : QUICK_NONE;
}

bool mixer_quick_has(mix_src_t src, uint8_t slot)
{
    return param_in_slot(src, slot) != QUICK_NONE;
}

const char *mixer_quick_label(mix_src_t src, uint8_t slot)
{
    return k_param_labels[param_in_slot(src, slot)];
}

static float displayed_cutoff_hz(mix_src_t src)
{
    seq_filter_t filter = { 0 };
    switch (src.kind) {
        case MIX_SRC_LAYER: sequencer_core_get_melodic_filter(src.layer, 0, &filter); break;
        case MIX_SRC_DRONE: drone_get_filter(&filter); break;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:  live_play_get_filter(&filter); break;
#endif
        default: break;
    }
    return filter.cutoff_hz;
}

static void scale_cutoff(seq_filter_t *filter, float ratio)
{
    filter->cutoff_hz = SEQ_CLAMP_F32(filter->cutoff_hz * ratio, PARAM_RANGE_CUTOFF_HZ.min,
                                      PARAM_RANGE_CUTOFF_HZ.max);
}

static void scale_layer_cutoffs(uint8_t layer, float ratio)
{
    seq_filter_t filters[SEQ_MAX_TRACKS];
    bool has_filter[SEQ_MAX_TRACKS];
    uint8_t tracks = sequencer_core_get_layer_tracks(layer);
    if (tracks > SEQ_MAX_TRACKS) tracks = SEQ_MAX_TRACKS;

    /* Read every track before writing any: in LAYER scope they share one filter, scaled once per write. */
    for (uint8_t track = 0; track < tracks; track++)
        has_filter[track] = sequencer_core_get_melodic_filter(layer, track, &filters[track]);
    for (uint8_t track = 0; track < tracks; track++) {
        if (!has_filter[track]) continue;
        scale_cutoff(&filters[track], ratio);
        sequencer_core_set_melodic_filter(layer, track, &filters[track]);
    }
}

static void step_cutoff(mix_src_t src, int semitones)
{
    float ratio = exp2f((float)semitones / (float)SEMITONES_PER_OCTAVE);
    seq_filter_t filter;
    switch (src.kind) {
        case MIX_SRC_LAYER:
            scale_layer_cutoffs(src.layer, ratio);
            break;
        case MIX_SRC_DRONE:
            drone_get_filter(&filter);
            scale_cutoff(&filter, ratio);
            drone_set_filter(&filter);
            break;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            live_play_get_filter(&filter);
            scale_cutoff(&filter, ratio);
            live_play_set_filter(&filter);
            break;
#endif
        default: break;
    }
}

static void step_gate(uint8_t layer, int detents)
{
    int dir = (detents > 0) ? 1 : -1;
    for (int n = abs(detents); n > 0; n--) {
        uint16_t gate_percent = sequencer_core_get_layer_gate_pct(layer);
        sequencer_core_set_layer_gate_pct(layer, ui_gate_ladder_step(gate_percent, dir));
    }
}

static void step_swing(uint8_t layer, int detents)
{
    int change = (detents > 0) ? SWING_STEP_PERCENT : -SWING_STEP_PERCENT;
    for (int n = abs(detents); n > 0; n--) {
        int swing_percent = sequencer_core_get_layer_swing_pct(layer) + change;
        sequencer_core_set_layer_swing_pct(layer,
                                           SEQ_CLAMP_U8(swing_percent, 0, SEQ_SWING_PCT_MAX));
    }
}

static int glide_ms(mix_src_t src)
{
#if CONFIG_SYNTH_WIRELESS
    if (src.kind == MIX_SRC_LIVE) return live_play_get_glide_ms();
#endif
    return arp_get_portamento_ms();
}

static void step_glide(mix_src_t src, int detents)
{
    uint16_t stepped_ms = SEQ_CLAMP_U16(glide_ms(src) + detents * GLIDE_STEP_MS, 0, GLIDE_MAX_MS);
#if CONFIG_SYNTH_WIRELESS
    if (src.kind == MIX_SRC_LIVE) {
        live_play_set_glide_ms(stepped_ms);
        return;
    }
#endif
    arp_set_portamento_ms(stepped_ms);
}

static uint8_t loops_per_play(mix_src_t src)
{
    return (src.kind == MIX_SRC_TRACK) ? (uint8_t)sequencer_core_get_track_loops_per_play(src.layer, src.track)
                                       : arp_get_loops_per_play();
}

static void step_loops_per_play(mix_src_t src, int detents)
{
    int rate = loops_per_play(src);
    for (; detents > 0 && rate < SEQ_PLAY_1_IN_8; detents--) rate *= 2;
    for (; detents < 0 && rate > SEQ_PLAY_1_IN_1; detents++) rate /= 2;

    if (src.kind == MIX_SRC_TRACK)
        sequencer_core_set_track_loops_per_play(src.layer, src.track, (seq_loops_per_play_t)rate);
    else
        arp_set_loops_per_play((uint8_t)rate);
}

static void step_octaves(int detents)
{
    arp_set_octaves(SEQ_CLAMP_U8(arp_get_octaves() + detents, 1, ARP_OCT_MAX));
}

static void step_pattern(int detents)
{
    int pattern = (int)drone_get_pattern() + detents;
    drone_set_pattern((drone_pattern_t)SEQ_CLAMP_INT(pattern, 0, DRONE_PAT_COUNT - 1));
}

static void step_root_note(int detents)
{
    drone_set_root_note(SEQ_CLAMP_U8(drone_get_root_note() + detents, DRONE_ROOT_MIN, DRONE_ROOT_MAX));
}

static void format_cutoff(char out[CTL_PARAM_TEXT_SIZE], float cutoff_hz)
{
    _Static_assert(CTL_PARAM_TEXT_SIZE == HZ_LABEL_SIZE, "the label fills the text");
    display_hz_label(out, cutoff_hz);
}

static const char *pattern_label(drone_pattern_t pattern)
{
    return (pattern < DRONE_PAT_COUNT) ? k_pattern_labels[pattern] : "?";
}

void mixer_quick_text(mix_src_t src, uint8_t slot, char out[CTL_PARAM_TEXT_SIZE])
{
    const size_t size = CTL_PARAM_TEXT_SIZE;
    out[0] = '\0';
    switch (param_in_slot(src, slot)) {
        case QUICK_CUTOFF:
            format_cutoff(out, displayed_cutoff_hz(src));
            break;
        case QUICK_GATE:
            ui_gate_format(out, size, sequencer_core_get_layer_gate_pct(src.layer));
            break;
        case QUICK_SWING:
            snprintf(out, size, "%u%%", (unsigned)sequencer_core_get_layer_swing_pct(src.layer));
            break;
        case QUICK_OCTAVES:
            snprintf(out, size, "%u", (unsigned)arp_get_octaves());
            break;
        case QUICK_GLIDE:
            snprintf(out, size, "%u", (unsigned)SEQ_CLAMP_U8(glide_ms(src), 0, GLIDE_MAX_MS));
            break;
        case QUICK_PATTERN:
            snprintf(out, size, "%s", pattern_label(drone_get_pattern()));
            break;
        case QUICK_ROOT_NOTE: {
            char note[4];
            ui_note_name(drone_get_root_note(), note);
            snprintf(out, size, "%s", note);
            break;
        }
        case QUICK_REPEAT_RATE:
            snprintf(out, size, "%u", (unsigned)loops_per_play(src));
            break;
        default:
            break;
    }
}

void mixer_quick_step(mix_src_t src, uint8_t slot, int detents)
{
    if (detents == 0) return;
    switch (param_in_slot(src, slot)) {
        case QUICK_CUTOFF:      step_cutoff(src, detents); break;
        case QUICK_GATE:        step_gate(src.layer, detents); break;
        case QUICK_SWING:       step_swing(src.layer, detents); break;
        case QUICK_OCTAVES:     step_octaves(detents); break;
        case QUICK_GLIDE:       step_glide(src, detents); break;
        case QUICK_PATTERN:     step_pattern(detents); break;
        case QUICK_ROOT_NOTE:   step_root_note(detents); break;
        case QUICK_REPEAT_RATE: step_loops_per_play(src, detents); break;
        default: break;
    }
}
