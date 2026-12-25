#include "sequencer_core/seq_core_internal.h"
#include "lfo_targets.h"
#include "voice_config.h"

uint8_t seq_track_unison_head_osc_mask(uint8_t layer_idx, uint8_t track)
{
    seq_voice_layout_t layout;
    if (!seq_track_voice_layout(layer_idx, track, &layout)) return 0u;
    return layout.unison_head_osc_mask;
}

static const uint8_t EG_COEF_SLOT[] = {COEF_EG0, COEF_EG1};
_Static_assert(sizeof(EG_COEF_SLOT) / sizeof(EG_COEF_SLOT[0]) == SEQ_EG_COUNT,
               "one AMY coef slot per envelope");

static void set_coef(float *coef, float value, bool override_patch)
{
    if (override_patch || value != 0.0f) *coef = value;
}

static void set_dist_eg_coefs(amy_event *e, const seq_filter_t *filter, bool override_patch)
{
    for (uint8_t eg = 0; eg < SEQ_EG_COUNT; eg++) {
        const float *depth = filter->eg_depth[eg];
        set_coef(&e->dist_drive_coefs[EG_COEF_SLOT[eg]], depth[SEQ_EG_TARGET_DRIVE],
                 override_patch);
        set_coef(&e->dist_mix_coefs[EG_COEF_SLOT[eg]], depth[SEQ_EG_TARGET_MIX], override_patch);
    }
}

void seq_event_set_eg_depths(amy_event *e, const seq_filter_t *filter, bool override_patch)
{
    for (uint8_t eg = 0; eg < SEQ_EG_COUNT; eg++) {
        const float *depth = filter->eg_depth[eg];
        set_coef(&e->freq_coefs[EG_COEF_SLOT[eg]], depth[SEQ_EG_TARGET_PITCH], override_patch);
        if (filter->enabled) {
            set_coef(&e->filter_freq_coefs[EG_COEF_SLOT[eg]], depth[SEQ_EG_TARGET_CUTOFF],
                     override_patch);
        }
    }
    if (filter->enabled) {
        set_coef(&e->filter_freq_coefs[COEF_NOTE], filter->key_track, override_patch);
    }
    bool oscless_event_would_address_bus_dist = AMY_IS_UNSET(e->osc);
    if (!oscless_event_would_address_bus_dist) set_dist_eg_coefs(e, filter, override_patch);
}

static bool has_dist_eg_depth(const seq_filter_t *filter)
{
    for (uint8_t eg = 0; eg < SEQ_EG_COUNT; eg++) {
        if (filter->eg_depth[eg][SEQ_EG_TARGET_DRIVE] != 0.0f) return true;
        if (filter->eg_depth[eg][SEQ_EG_TARGET_MIX] != 0.0f) return true;
    }
    return false;
}

void seq_push_dist_eg_depths_to_osc0(uint8_t synth, const seq_filter_t *filter, bool override_patch)
{
    if (!override_patch && !has_dist_eg_depth(filter)) return;
    amy_event *e = amy_helpers_event_begin();
    e->synth = synth;
    e->osc   = VOICE_BASE_OSC;
    set_dist_eg_coefs(e, filter, override_patch);
    amy_helpers_event_send(e);
}

#define SCAN_FIRST_FRAME  0.0f
#define SCAN_MIDDLE_FRAME 0.5f
#define SCAN_LAST_FRAME   1.0f

static float scan_resting_position(const seq_filter_t *filter)
{
    float eg0_depth = filter->eg_depth[SEQ_EG0][SEQ_EG_TARGET_SCAN];
    float eg1_depth = filter->eg_depth[SEQ_EG1][SEQ_EG_TARGET_SCAN];
    if (eg0_depth > 0.0f || eg1_depth > 0.0f) return SCAN_FIRST_FRAME;
    if (eg0_depth < 0.0f || eg1_depth < 0.0f) return SCAN_LAST_FRAME;
    return SCAN_MIDDLE_FRAME;
}

static inline bool is_wt_frame(uint8_t frame)
{
    return frame >= SEQ_WT_FRAME_FIRST && frame <= SEQ_WT_FRAME_LAST;
}

static inline float wt_frame_to_duty(uint8_t frame)
{
    return (float)(frame - SEQ_WT_FRAME_FIRST) / (float)(SEQ_WT_FRAME_LAST - SEQ_WT_FRAME_FIRST);
}

float seq_step_wavetable_duty(const seq_layer_t *layer, uint8_t track, uint8_t step)
{
    if (track >= SEQ_MAX_TRACKS || !sequencer_core_is_wavetable_patch(layer->track_patch[track]))
        return AMY_UNSET_FLOAT;
    if (step < SEQ_MAX_STEPS) {
        uint8_t step_wt_frame = layer->step_wt_frame[track][step];
        if (is_wt_frame(step_wt_frame)) return wt_frame_to_duty(step_wt_frame);
    }
    uint8_t track_frame = layer->track_wt_frame[track];
    if (is_wt_frame(track_frame)) return wt_frame_to_duty(track_frame);
    const voice_params_t *vp = (layer->vp_source[track] == SEQ_VP_SRC_LAYER)
                             ? &layer->layer_vp : &layer->track_vp[track];
    return scan_resting_position(&vp->filter);
}

void sequencer_core_push_eg_scan(uint8_t synth, uint8_t osc_mask,
                                 const seq_filter_t *filter, bool override_patch)
{
    if (!filter) return;
    for (uint8_t osc = 0; (osc_mask >> osc) != 0; osc++) {
        if (!(osc_mask & (1u << osc))) continue;
        amy_event *e = amy_helpers_event_begin();
        e->synth = synth;
        e->osc   = osc;
        e->duty_coefs[COEF_CONST] = scan_resting_position(filter);
        for (uint8_t eg = 0; eg < SEQ_EG_COUNT; eg++) {
            set_coef(&e->duty_coefs[EG_COEF_SLOT[eg]], filter->eg_depth[eg][SEQ_EG_TARGET_SCAN],
                     override_patch);
        }
        amy_helpers_event_send(e);
    }
}

void sequencer_core_push_eg_depths(uint8_t synth, int osc_or_all,
                                   const seq_filter_t *filter, bool override_patch)
{
    if (!filter) return;
    bool all_oscs = osc_or_all == SEQ_ALL_OSCS;
    amy_event *e = amy_helpers_event_begin();
    e->synth = synth;
    if (!all_oscs) e->osc = (uint8_t)osc_or_all;
    seq_event_set_eg_depths(e, filter, override_patch);
    amy_helpers_event_send(e);
    if (all_oscs) seq_push_dist_eg_depths_to_osc0(synth, filter, override_patch);
}

uint8_t sequencer_core_tracks_sharing_vp(uint8_t layer_idx, uint8_t track,
                                         uint8_t tracks_on_same_block[SEQ_MAX_TRACKS])
{
    if (!tracks_on_same_block || !seq_track_exists(layer_idx, track)) return 0;
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->vp_source[track] != SEQ_VP_SRC_LAYER) {
        tracks_on_same_block[0] = track;
        return 1;
    }
    uint8_t count = 0;
    for (uint8_t t = 0; t < layer->num_tracks; ++t)
        if (layer->vp_source[t] == SEQ_VP_SRC_LAYER) tracks_on_same_block[count++] = t;
    return count;
}

void seq_push_tracks_sharing_vp(uint8_t layer_idx, uint8_t track,
                                void (*push_track)(uint8_t layer_idx, uint8_t track))
{
    uint8_t tracks[SEQ_MAX_TRACKS];
    uint8_t count = sequencer_core_tracks_sharing_vp(layer_idx, track, tracks);
    for (uint8_t i = 0; i < count; ++i) push_track(layer_idx, tracks[i]);
}

const char *seq_vp_source_name(uint8_t layer_idx, uint8_t track)
{
    return (s_layers[layer_idx].vp_source[track] == SEQ_VP_SRC_LAYER) ? "layer" : "track";
}

bool sequencer_core_melodic_group_authored(uint8_t layer_idx, uint8_t track,
                                           seq_vp_group_t group)
{
    if (!seq_track_exists(layer_idx, track)) return false;
    const voice_params_t *vp = seq_track_active_vp(layer_idx, track);
    switch (group) {
        case SEQ_VP_GROUP_EG0:    return vp->eg0_authored;
        case SEQ_VP_GROUP_EG1:    return vp->eg1_authored;
        case SEQ_VP_GROUP_FILTER: return vp->filter_authored;
        case SEQ_VP_GROUP_LFO:    return vp->lfo_authored;
        case SEQ_VP_GROUP_LFO2:   return vp->lfo2_authored;
        case SEQ_VP_GROUP_DIST:   return vp->dist_authored;
        default:                  return false;
    }
}

seq_vp_src_t sequencer_core_get_melodic_vp_source(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return SEQ_VP_SRC_TRACK;
    return (seq_vp_src_t)s_layers[layer_idx].vp_source[track];
}

static void detach_lfos_of_selected_block(uint8_t layer_idx, uint8_t track,
                                          bool *lfo2_had_displaced_patch_lfo)
{
    seq_lfo_t parked_lfo1 = melodic_effective_lfo(layer_idx, track, LFO1_IDX);
    parked_lfo1.enabled = false;
    melodic_apply_lfo1(layer_idx, track, &parked_lfo1);

    bool lfo2_was_open = melodic_lfo2_replaces_patch_lfo(layer_idx, track);
    if (lfo2_was_open) melodic_disconnect_lfo2_track(layer_idx, track);
    *lfo2_had_displaced_patch_lfo =
        lfo2_was_open && lfo_targets_patch_has_own_lfo(s_layers[layer_idx].track_patch[track]);
}

static void attach_lfos_and_restore_target_neutrals(uint8_t layer_idx, uint8_t track)
{
    melodic_reapply_lfo1_track(layer_idx, track);
    melodic_reapply_lfo2_track(layer_idx, track);
}

static void load_patch_or_block_over_target_neutrals(uint8_t layer_idx, uint8_t track,
                                                     bool lfo2_had_displaced_patch_lfo)
{
    const voice_params_t *vp = seq_track_active_vp(layer_idx, track);
    bool must_restore_patch_values = !vp->eg0_authored || !vp->eg1_authored ||
                                     !vp->filter_authored || !vp->dist_authored;
    bool must_restore_patch_lfo = lfo2_had_displaced_patch_lfo && !vp->lfo2_authored;
    if (must_restore_patch_values || must_restore_patch_lfo) {
        seq_rebuild_layer(layer_idx);
        return;
    }
    sequencer_push_track_eg0(layer_idx, track);
    sequencer_push_track_eg1(layer_idx, track);
    sequencer_commit_track_filter(layer_idx, track);
    sequencer_push_track_dist(layer_idx, track);
}

bool sequencer_core_set_melodic_vp_source(uint8_t layer_idx, uint8_t track,
                                          seq_vp_src_t src)
{
    if (!seq_track_exists(layer_idx, track)) return false;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return false;
    if (layer->vp_source[track] == (uint8_t)src) return true;

    bool lfo2_had_displaced_patch_lfo;
    detach_lfos_of_selected_block(layer_idx, track, &lfo2_had_displaced_patch_lfo);
    layer->vp_source[track] = (uint8_t)src;
    attach_lfos_and_restore_target_neutrals(layer_idx, track);
    load_patch_or_block_over_target_neutrals(layer_idx, track, lfo2_had_displaced_patch_lfo);
    ESP_LOGI(TAG, "L%u T%u voice source -> %s", layer_idx + 1u, track + 1u,
             seq_vp_source_name(layer_idx, track));
    return true;
}

static void undo_lfo1_wiring_kept_by_reload(uint8_t layer_idx, uint8_t track)
{
    seq_push_tracks_sharing_vp(layer_idx, track, melodic_reapply_lfo1_track);
}

static void undo_lfo2_wiring_kept_by_reload(uint8_t layer_idx, uint8_t track)
{
    seq_push_tracks_sharing_vp(layer_idx, track, melodic_disconnect_lfo2_track);
}

void sequencer_core_release_melodic_group(uint8_t layer_idx, uint8_t track,
                                          seq_vp_group_t group)
{
    if (!seq_track_exists(layer_idx, track)) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_MELODIC) return;
    voice_params_t *vp = seq_track_active_vp(layer_idx, track);
    switch (group) {
        case SEQ_VP_GROUP_EG0:    vp->eg0_authored    = false; break;
        case SEQ_VP_GROUP_EG1:    vp->eg1_authored    = false; break;
        case SEQ_VP_GROUP_FILTER: vp->filter_authored = false; break;
        case SEQ_VP_GROUP_LFO:
            vp->lfo_authored = false;
            undo_lfo1_wiring_kept_by_reload(layer_idx, track);
            break;
        case SEQ_VP_GROUP_LFO2:
            vp->lfo2_authored = false;
            undo_lfo2_wiring_kept_by_reload(layer_idx, track);
            break;
        case SEQ_VP_GROUP_DIST:   vp->dist_authored   = false; break;
        default: return;
    }
    seq_rebuild_layer(layer_idx);
    ESP_LOGI(TAG, "L%u T%u [%s] group %d released to patch", layer_idx + 1u,
             track + 1u, seq_vp_source_name(layer_idx, track), (int)group);
}
