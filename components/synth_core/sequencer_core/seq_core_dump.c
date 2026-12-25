#include "sequencer_core/seq_core_internal.h"
#include "drop_core.h"
#include "esp_app_desc.h"
#include <stdarg.h>
#include <stdio.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof(a)[0])

static const char *const PCM_MODE_NAMES[] = {
    [0]                = "DFLT",
    [PCM_PLAY]         = "PLAY",
    [PCM_LOOP]         = "LOOP",
    [PCM_LOOP_STOP]    = "LOOPST",
    [PCM_LOOP_FOREVER] = "FRVR",
};

static const char *const TRANSFORM_NAMES[SEQ_STEP_TRANSFORM_COUNT] = {
    [SEQ_STEP_TRANSFORM_NONE]      = "NONE",
    [SEQ_STEP_TRANSFORM_RANDOM]    = "RAND",
    [SEQ_STEP_TRANSFORM_RAMP_UP]   = "RAMPUP",
    [SEQ_STEP_TRANSFORM_RAMP_DOWN] = "RAMPDN",
};

static const char *pcm_mode_name(uint8_t mode)
{
    return (mode < ARRAY_LEN(PCM_MODE_NAMES)) ? PCM_MODE_NAMES[mode] : "?";
}

static const char *transform_name(uint8_t transform)
{
    return (transform < ARRAY_LEN(TRANSFORM_NAMES)) ? TRANSFORM_NAMES[transform] : "?";
}

__attribute__((format(printf, 2, 3)))
static void print_line(unsigned *line_count, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    printf("\n");
    (*line_count)++;
}

static void dump_filter(unsigned *line_count, const char *owner, const seq_filter_t *filter)
{
    const float *eg0 = filter->eg_depth[SEQ_EG0];
    const float *eg1 = filter->eg_depth[SEQ_EG1];
    print_line(line_count,
               "  %s flt type=%u en=%u cut=%.0f res=%.2f fb=%.2f dto=%.2f "
               "eg0=%.2f/%.2f/%.2f/%.2f/%.2f eg1=%.2f/%.2f/%.2f/%.2f/%.2f",
               owner, filter->filter_type, (unsigned)filter->enabled,
               (double)filter->cutoff_hz, (double)filter->resonance,
               (double)filter->ks_feedback, (double)filter->ks_pluck_duty_offset,
               (double)eg0[SEQ_EG_TARGET_PITCH], (double)eg0[SEQ_EG_TARGET_CUTOFF],
               (double)eg0[SEQ_EG_TARGET_DRIVE], (double)eg0[SEQ_EG_TARGET_MIX],
               (double)eg0[SEQ_EG_TARGET_SCAN],
               (double)eg1[SEQ_EG_TARGET_PITCH], (double)eg1[SEQ_EG_TARGET_CUTOFF],
               (double)eg1[SEQ_EG_TARGET_DRIVE], (double)eg1[SEQ_EG_TARGET_MIX],
               (double)eg1[SEQ_EG_TARGET_SCAN]);
}

static void dump_voice(unsigned *line_count, const char *owner, const voice_params_t *vp)
{
    print_line(line_count, "  %s eg0 a=%lu d=%lu s=%u r=%lu type=%u auth=%u",
               owner, (unsigned long)vp->eg0.attack_ms, (unsigned long)vp->eg0.decay_ms,
               vp->eg0.sustain_pct, (unsigned long)vp->eg0.release_ms, vp->eg0.eg_type,
               (unsigned)vp->eg0_authored);
    if (vp->eg1_authored) {
        print_line(line_count, "  %s eg1 a=%lu d=%lu s=%u r=%lu type=%u",
                   owner, (unsigned long)vp->eg1.attack_ms, (unsigned long)vp->eg1.decay_ms,
                   vp->eg1.sustain_pct, (unsigned long)vp->eg1.release_ms, vp->eg1.eg_type);
    }
    if (vp->filter_authored) dump_filter(line_count, owner, &vp->filter);
    if (vp->dist_authored || vp->lfo_authored) {
        print_line(line_count,
                   "  %s dist auth=%u type=%u drive=%u bits=%u rate=%u mix=%u lfo auth=%u",
                   owner, (unsigned)vp->dist_authored, vp->dist.stages, vp->dist.drive,
                   vp->dist.bits, vp->dist.rate, vp->dist.mix, (unsigned)vp->lfo_authored);
    }
    if (vp->lfo2_authored) {
        print_line(line_count, "  %s lfo2 en=%u wave=%u rate=%u depth=%u tgt=0x%02x",
                   owner, (unsigned)vp->lfo2.enabled, (unsigned)vp->lfo2.wave,
                   (unsigned)vp->lfo2.rate, vp->lfo2.depth, vp->lfo2.targets);
    }
    if (vp->amp_trim != 1.0f) {
        print_line(line_count, "  %s trim=%.2f", owner, (double)vp->amp_trim);
    }
}

static void dump_layer_header(unsigned *line_count, uint8_t layer_idx)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type == SEQ_LAYER_DRUM) {
        print_line(line_count, "L%u DRUM steps=%u swing=%u groove=%u",
                   layer_idx + 1u, layer->num_steps, layer->swing_pct, layer->groove_pct);
        return;
    }
    print_line(line_count,
               "L%u MELODIC steps=%u patch=%u scope=%s rows=%u/%u/%u/%u"
               " voices=%u swing=%u gate=%u"
               " porta=%u groove=%u chord=%s root=%u type=%u",
               layer_idx + 1u, layer->num_steps, layer->patch,
               layer->patch_scope == SEQ_PATCH_SCOPE_TRACK ? "TRACK" : "LAYER",
               layer->track_patch[0], layer->track_patch[1],
               layer->track_patch[2], layer->track_patch[3],
               layer->num_voices, layer->swing_pct,
               layer->gate_pct, layer->portamento_ms, layer->groove_pct,
               layer->chord_mode ? "on" : "off", layer->chord_root,
               (unsigned)layer->chord_type);
}

static void dump_track_header(unsigned *line_count, uint8_t layer_idx, uint8_t track)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type == SEQ_LAYER_DRUM) {
        uint8_t pcm_mode = sequencer_core_get_drum_pcm_mode(layer_idx, track);
        print_line(line_count,
                   "  T%u note=%u patch=%u pcm=%u mode=%u(%s) rep=%u mute=%u solo=%u",
                   track + 1u, layer->track_base_note[track], layer->track_patch[track],
                   sequencer_core_get_drum_pcm_preset(layer_idx, track),
                   pcm_mode, pcm_mode_name(pcm_mode), layer->loops_per_play[track],
                   (unsigned)layer->mute[track], (unsigned)layer->solo[track]);
    } else {
        print_line(line_count, "  T%u note=%u rep=%u mute=%u solo=%u",
                   track + 1u, layer->track_base_note[track], layer->loops_per_play[track],
                   (unsigned)layer->mute[track], (unsigned)layer->solo[track]);
    }
}

static void dump_track_own_voice(unsigned *line_count, const seq_layer_t *layer, uint8_t track)
{
    if (layer->vp_source[track] == SEQ_VP_SRC_LAYER) {
        print_line(line_count, "  T%u src=LAYER", track + 1u);
    }
    char owner[4];
    snprintf(owner, sizeof owner, "T%u", track + 1u);
    dump_voice(line_count, owner, &layer->track_vp[track]);
}

static void dump_track_grid(unsigned *line_count, const seq_layer_t *layer, uint8_t track)
{
    char grid[SEQ_MAX_STEPS + 1];
    for (uint8_t step = 0; step < layer->num_steps; step++)
        grid[step] = layer->grid[track][step] ? 'X' : '.';
    grid[layer->num_steps] = '\0';
    print_line(line_count, "  T%u |%s|", track + 1u, grid);
}

typedef struct {
    char text[192];
    int  length;
} text_line_t;

__attribute__((format(printf, 2, 3)))
static void append(text_line_t *line, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    line->length += vsnprintf(line->text + line->length,
                              sizeof line->text - (size_t)line->length, format, args);
    va_end(args);
}

static void append_ratchet_hits(text_line_t *line, const seq_ratchet_hit_t hits[SEQ_MAX_RATCHET])
{
    if (!(hits[0] & SEQ_RATCHET_HIT_USED)) return;
    append(line, " rh=");
    for (uint8_t i = 0; i < SEQ_MAX_RATCHET && (hits[i] & SEQ_RATCHET_HIT_USED); i++) {
        append(line, "%s%u:%d", i ? "," : "",
               SEQ_RATCHET_HIT_TICK(hits[i]), SEQ_RATCHET_HIT_PITCH(hits[i]));
    }
}

static void append_non_default_step_params(text_line_t *line, const seq_layer_t *layer,
                                           uint8_t track, uint8_t step)
{
    uint8_t note           = layer->step_note[track][step];
    int8_t  pitch_ofs      = layer->step_pitch_ofs[track][step];
    uint8_t prob_pct       = layer->step_prob[track][step];
    uint8_t ratchet        = layer->step_ratchet[track][step];
    int8_t  ratchet_taper  = layer->step_ratchet_taper[track][step];
    uint8_t every          = layer->step_every_n_loops[track][step];
    uint8_t transform      = layer->step_transform[track][step];
    int8_t  nudge          = layer->step_nudge[track][step];
    int8_t  velocity_adj   = layer->step_velocity_adj[track][step];
    uint8_t wt_frame       = layer->step_wt_frame[track][step];

    if (note != layer->track_base_note[track])      append(line, " note=%u", note);
    if (pitch_ofs != 0)                             append(line, " pofs=%+d", pitch_ofs);
    if (prob_pct != SEQ_STEP_PROB_ALWAYS_PCT)       append(line, " prob=%u", prob_pct);
    if (ratchet != SEQ_STEP_SINGLE_HIT)             append(line, " rat=%u", ratchet);
    if (ratchet_taper != 0)                         append(line, " taper=%d", ratchet_taper);
    if (every > SEQ_STEP_EVERY_LOOP)                append(line, " every=%u", every);
    if (layer->step_needs_prev_passed[track][step]) append(line, " prev");
    if (transform != SEQ_STEP_TRANSFORM_NONE)       append(line, " xform=%s", transform_name(transform));
    if (layer->step_quant_bypass[track][step])      append(line, " qbyp");
    if (nudge != 0)                                 append(line, " nudge=%d", nudge);
    if (velocity_adj != 0)                          append(line, " vel=%d", velocity_adj);
    if (wt_frame != SEQ_WT_FRAME_UNSET)             append(line, " frm=%u", wt_frame - SEQ_WT_FRAME_FIRST);
    append_ratchet_hits(line, layer->step_ratchet_hit[track][step]);
}

static void dump_track_non_default_steps(unsigned *line_count, const seq_layer_t *layer,
                                         uint8_t track)
{
    for (uint8_t step = 0; step < layer->num_steps; step++) {
        if (!layer->grid[track][step]) continue;
        text_line_t line = { .length = 0 };
        append(&line, "  T%u s%u", track + 1u, step + 1u);
        int label_length = line.length;
        append_non_default_step_params(&line, layer, track, step);
        if (line.length > label_length) print_line(line_count, "%s", line.text);
    }
}

static void dump_layer_voice(unsigned *line_count, const voice_params_t *vp)
{
    print_line(line_count, "  LAYER-BLK eg0=%u eg1=%u flt=%u lfo=%u lfo2=%u dist=%u",
               (unsigned)vp->eg0_authored, (unsigned)vp->eg1_authored,
               (unsigned)vp->filter_authored, (unsigned)vp->lfo_authored,
               (unsigned)vp->lfo2_authored, (unsigned)vp->dist_authored);
    dump_voice(line_count, "LB", vp);
}

static void dump_layer(unsigned *line_count, uint8_t layer_idx)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    dump_layer_header(line_count, layer_idx);
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        dump_track_header(line_count, layer_idx, track);
        dump_track_own_voice(line_count, layer, track);
        dump_track_grid(line_count, layer, track);
        dump_track_non_default_steps(line_count, layer, track);
    }
    if (layer->type != SEQ_LAYER_DRUM) dump_layer_voice(line_count, &layer->layer_vp);
}

static void dump_drop_tags(unsigned *line_count)
{
    const uint16_t notes_emitted[DROP_VOICE_COUNT] = {
        [DROP_VOICE_MAIN] = drop_scheduled_impact_count(),
        [DROP_VOICE_SUB]  = drop_scheduled_jackpot_count(),
    };
    unsigned mismatches = 0;
    for (uint32_t i = 0; i < SEQ_DROP_TAG_COUNT; i++) {
        uint32_t tag     = SEQ_DROP_TAG_BASE + i;
        uint16_t stored  = sequencer_tag_count(tag);
        uint16_t emitted = notes_emitted[i / SEQ_TAGS_PER_NOTE];
        if (stored != emitted) mismatches++;
        print_line(line_count, "DROP-TAG tag=%u events=%u emitted=%u",
                   (unsigned)tag, (unsigned)stored, (unsigned)emitted);
    }
    print_line(line_count, "drop tags off their emitted count: %u", mismatches);
}

static bool tag_may_hold_many_events(uint32_t tag)
{
    return (tag >= SEQ_DROP_TAG_BASE && tag <= SEQ_DROP_TAG_MAX)
        || (tag >= SEQ_TRIG_TAG_BASE && tag <= SEQ_TRIG_TAG_MAX)
        || (tag >= SEQ_CHORD_TAG_BASE && tag <= SEQ_CHORD_TAG_MAX);
}

static void dump_tags_resent_without_clear(unsigned *line_count)
{
    unsigned stacked_tags = 0;
    for (uint32_t tag = 0; tag < SEQ_TAG_COUNT; tag++) {
        if (tag_may_hold_many_events(tag)) continue;
        uint16_t events = sequencer_tag_count(tag);
        if (events > 1) {
            print_line(line_count, "STACKED tag=%u events=%u", (unsigned)tag, (unsigned)events);
            stacked_tags++;
        }
    }
    print_line(line_count, "tags holding more than one event: %u", stacked_tags);
}

void sequencer_core_dump_state(void)
{
    unsigned line_count = 0;

    print_line(&line_count, "==== SEQDUMP BEGIN fw=%s layers=%u engine=%s ====",
               esp_app_get_description()->version, (unsigned)s_num_layers,
               sequencer_core_get_drum_engine() == SEQ_DRUM_PCM ? "PCM" : "SYNTH");

    for (uint8_t layer_idx = 0; layer_idx < s_num_layers; layer_idx++) {
        dump_layer(&line_count, layer_idx);
    }
    line_count += drop_core_dump();
    dump_drop_tags(&line_count);
    dump_tags_resent_without_clear(&line_count);

    print_line(&line_count, "==== SEQDUMP END layers=%u lines=%u ====",
               (unsigned)s_num_layers, line_count + 1u);
    fflush(stdout);
}
