#include "sequencer_core/seq_core_internal.h"
#include "seq_clamp.h"
#include "voice_config.h"

#define KEY_TRACK_MAX        1.0f
#define KS_FEEDBACK_UNSET    0.0f
#define KS_FEEDBACK_MAX      1.0f

#define MIDI_NOTE_C4         60

static seq_filter_t filter_clamped(const seq_filter_t *filter)
{
    seq_filter_t clamped = {
        .filter_type          = filter->filter_type < SEQ_FILTER_COUNT ? filter->filter_type : FILTER_NONE,
        .cutoff_hz            = SEQ_CLAMP_F32(filter->cutoff_hz, VOICE_CUTOFF_MIN_HZ, VOICE_CUTOFF_MAX_HZ),
        .resonance            = SEQ_CLAMP_F32(filter->resonance, VOICE_FILTER_Q_MIN, VOICE_FILTER_Q_MAX),
        .enabled              = filter->enabled,
        .ks_feedback          = SEQ_CLAMP_F32(filter->ks_feedback, KS_FEEDBACK_UNSET, KS_FEEDBACK_MAX),
        .ks_pluck_duty_offset = SEQ_CLAMP_F32(filter->ks_pluck_duty_offset, -KS_PLUCK_DUTY_OFFSET_MAX,
                                              KS_PLUCK_DUTY_OFFSET_MAX),
        .key_track            = SEQ_CLAMP_F32(filter->key_track, 0.0f, KEY_TRACK_MAX),
    };
    for (uint8_t eg = 0; eg < SEQ_EG_COUNT; eg++)
        for (uint8_t target = 0; target < SEQ_EG_TARGET_COUNT; target++)
            clamped.eg_depth[eg][target] = SEQ_CLAMP_F32(filter->eg_depth[eg][target],
                                                         -seq_eg_depth_max(target),
                                                         seq_eg_depth_max(target));
    return clamped;
}

static void event_set_filter(amy_event *event, const seq_filter_t *filter)
{
    if (filter->enabled) {
        event->filter_type = filter->filter_type;
        event->filter_freq_coefs[COEF_CONST] = sequencer_core_filter_hz_at_zero_note(filter);
        event->resonance = filter->resonance;
    } else {
        event->filter_type = FILTER_NONE;
    }
}

static void event_set_ks_string(amy_event *event, const seq_filter_t *filter)
{
    if (filter->ks_feedback > KS_FEEDBACK_UNSET)
        event->feedback = SEQ_CLAMP_F32(filter->ks_feedback, KS_FEEDBACK_UNSET, KS_FEEDBACK_MAX);
    event->duty_coefs[COEF_CONST] = KS_PLUCK_DUTY_CENTER + filter->ks_pluck_duty_offset;
}

static void push_track_filter_to_osc(uint8_t layer_idx, uint8_t track,
                                     const seq_filter_t *filter, int osc_or_all)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    bool override_patch = seq_track_overrides_patch_eg_depths(layer_idx, track);
    amy_event *event = amy_helpers_event_begin();
    event->synth = layer->synth_id[track];
    bool every_osc = osc_or_all == SEQ_ALL_OSCS;
    if (!every_osc) event->osc = (uint8_t)osc_or_all;
    event_set_filter(event, filter);
    seq_event_set_eg_depths(event, filter, override_patch);
    if (layer->track_patch[track] == SEQ_PATCH_KS) event_set_ks_string(event, filter);
    amy_helpers_event_send(event);
    bool dist_eg_depths_need_an_event_for_osc0 = every_osc;
    if (dist_eg_depths_need_an_event_for_osc0)
        seq_push_dist_eg_depths_to_osc0(layer->synth_id[track], filter, override_patch);
}

static void push_track_scan_depths(uint8_t layer_idx, uint8_t track, const seq_filter_t *filter)
{
    seq_voice_layout_t layout;
    uint8_t scan_osc_mask = seq_track_voice_layout(layer_idx, track, &layout) ? layout.audible_osc_mask
                                                                              : VOICE_BASE_OSC_MASK;
    sequencer_core_push_eg_scan(s_layers[layer_idx].synth_id[track], scan_osc_mask, filter,
                                seq_track_overrides_patch_eg_depths(layer_idx, track));
}

void seq_track_apply_filter(uint8_t layer_idx, uint8_t track, const seq_filter_t *filter)
{
    uint16_t patch = s_layers[layer_idx].track_patch[track];
    uint8_t unison_head_osc_mask = seq_track_unison_head_osc_mask(layer_idx, track);
    if (unison_head_osc_mask == 0u) {
        push_track_filter_to_osc(layer_idx, track, filter, sequencer_core_patch_voice_osc_or_all(patch));
    } else {
        for (uint8_t osc = 0; (uint8_t)(unison_head_osc_mask >> osc) != 0u; osc++)
            if (unison_head_osc_mask & (uint8_t)(1u << osc))
                push_track_filter_to_osc(layer_idx, track, filter, (int)osc);
    }

    if (seq_filter_routes_eg1(filter))
        seq_track_apply_eg1(layer_idx, track, seq_track_eg1(layer_idx, track));
    if (sequencer_core_is_wavetable_patch(patch))
        push_track_scan_depths(layer_idx, track, filter);
}

void sequencer_push_track_filter(uint8_t layer_idx, uint8_t track)
{
    seq_track_apply_filter(layer_idx, track, &seq_track_active_vp(layer_idx, track)->filter);
}

void sequencer_commit_track_filter(uint8_t layer_idx, uint8_t track)
{
    sequencer_push_track_filter(layer_idx, track);
    bool scheduled_notes_carry_scan_rest =
        sequencer_core_is_wavetable_patch(s_layers[layer_idx].track_patch[track]);
    if (scheduled_notes_carry_scan_rest) seq_emit_track(layer_idx, track);
}

bool sequencer_core_get_melodic_filter(uint8_t layer_idx, uint8_t track,
                                       seq_filter_t *out)
{
    if (!out || !seq_track_exists(layer_idx, track)) return false;
    *out = seq_track_active_vp(layer_idx, track)->filter;
    return true;
}

void sequencer_core_set_melodic_filter(uint8_t layer_idx, uint8_t track,
                                       const seq_filter_t *filter)
{
    if (!filter || !seq_track_exists(layer_idx, track)) return;
    voice_params_t *vp = seq_track_active_vp(layer_idx, track);
    vp->filter = filter_clamped(filter);
    vp->filter_authored = true;
    seq_push_tracks_sharing_vp(layer_idx, track, sequencer_commit_track_filter);
    ESP_LOGI(TAG, "filter L%u T%u [%s] -> type%u %.0fHz Q%.2f (authored)",
             layer_idx + 1u, track + 1u, seq_vp_source_name(layer_idx, track),
             vp->filter.filter_type, (double)vp->filter.cutoff_hz, (double)vp->filter.resonance);
}

float sequencer_core_filter_hz_at_zero_note(const seq_filter_t *filter)
{
    if (filter->key_track == 0.0f) return filter->cutoff_hz;
    int root_pitch_class = (int)(sequencer_core_get_quantizer_root_note() % SEMITONES_PER_OCTAVE);
    int cutoff_note = MIDI_NOTE_C4 + root_pitch_class;
    int semitones_to_amy_zero = ZERO_MIDI_NOTE - cutoff_note;
    return filter->cutoff_hz *
           exp2f(filter->key_track * (float)semitones_to_amy_zero / (float)SEMITONES_PER_OCTAVE);
}

void sequencer_core_filter_seed_default(seq_filter_t *filter)
{
    bool already_seeded = filter->cutoff_hz > 0.0f;
    if (already_seeded) return;
    filter->filter_type = SEQ_FILTER_LPF24;
    filter->cutoff_hz   = 800.0f;
    filter->resonance   = 1.0f;
    filter->enabled     = false;
}

void sequencer_core_push_filter(uint8_t synth, const seq_filter_t *filter, bool is_ks)
{
    if (!filter) return;
    amy_event *event = amy_helpers_event_begin();
    event->synth = synth;
    event_set_filter(event, filter);
    if (is_ks) event_set_ks_string(event, filter);
    amy_helpers_event_send(event);
}

void sequencer_core_preview_melodic_filter(uint8_t layer_idx, uint8_t track,
                                           const seq_filter_t *filter)
{
    if (!filter || !seq_track_exists(layer_idx, track)) return;
    seq_filter_t previewed = filter_clamped(filter);
    melodic_preview_publish_filter(layer_idx, track, &previewed);
    seq_track_apply_filter(layer_idx, track, &previewed);
}

bool sequencer_core_melodic_filter_authored(uint8_t layer_idx, uint8_t track)
{
    return sequencer_core_melodic_group_authored(layer_idx, track, SEQ_VP_GROUP_FILTER);
}
