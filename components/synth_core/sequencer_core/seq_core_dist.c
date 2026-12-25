#include "sequencer_core/seq_core_internal.h"
#include "voice_config.h"

static void resend_track_eg_depths(uint8_t layer_idx, uint8_t track, int osc_or_all)
{
    uint8_t synth = s_layers[layer_idx].synth_id[track];
    const seq_filter_t *pitch_cutoff_and_dist_eg_depths = &seq_track_active_vp(layer_idx, track)->filter;
    const bool override_patch = true;
    sequencer_core_push_eg_depths(synth, osc_or_all, pitch_cutoff_and_dist_eg_depths,
                                  override_patch);
}

static void apply_dist_to_base_osc(uint8_t layer_idx, uint8_t track, const seq_dist_t *dist)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    bool override_patch_eg_depths = seq_track_overrides_patch_eg_depths(layer_idx, track);

    voice_apply_dist_base_osc(layer->synth_id[track], dist);
    if (override_patch_eg_depths) {
        int osc_or_all = sequencer_core_patch_voice_osc_or_all(layer->track_patch[track]);
        resend_track_eg_depths(layer_idx, track, osc_or_all);
    }
}

static void apply_dist_to_each_unison_head(uint8_t layer_idx, uint8_t track,
                                           uint8_t head_osc_mask, const seq_dist_t *dist)
{
    uint8_t synth = s_layers[layer_idx].synth_id[track];
    bool override_patch_eg_depths = seq_track_overrides_patch_eg_depths(layer_idx, track);

    for (uint8_t osc = 0; head_osc_mask >> osc != 0; osc++) {
        if (!(head_osc_mask & (1u << osc))) continue;
        voice_apply_dist_osc(synth, osc, dist);
        if (override_patch_eg_depths) resend_track_eg_depths(layer_idx, track, osc);
    }
}

void seq_track_apply_dist(uint8_t layer_idx, uint8_t track,
                          const seq_dist_t *dist)
{
    uint8_t unison_head_osc_mask = seq_track_unison_head_osc_mask(layer_idx, track);
    bool has_unison_heads = unison_head_osc_mask != 0;

    if (has_unison_heads)
        apply_dist_to_each_unison_head(layer_idx, track, unison_head_osc_mask, dist);
    else
        apply_dist_to_base_osc(layer_idx, track, dist);
}

void sequencer_push_track_dist(uint8_t layer_idx, uint8_t track)
{
    seq_track_apply_dist(layer_idx, track, &seq_track_active_vp(layer_idx, track)->dist);
}

bool sequencer_core_get_melodic_dist(uint8_t layer_idx, uint8_t track,
                                     seq_dist_t *out)
{
    if (!out || !seq_track_exists(layer_idx, track)) return false;
    *out = seq_track_active_vp(layer_idx, track)->dist;
    return true;
}

void sequencer_core_set_melodic_dist(uint8_t layer_idx, uint8_t track,
                                     const seq_dist_t *dist)
{
    if (!dist || !seq_track_exists(layer_idx, track)) return;
    voice_params_t *vp = seq_track_active_vp(layer_idx, track);

    vp->dist = *dist;
    voice_dist_clamp(&vp->dist);
    vp->dist_authored = true;
    seq_push_tracks_sharing_vp(layer_idx, track, sequencer_push_track_dist);
    ESP_LOGI(TAG, "dist L%u T%u [%s] -> type%u drv%u bit%u rte%u mix%u (authored)",
             layer_idx + 1u, track + 1u, seq_vp_source_name(layer_idx, track),
             vp->dist.stages, vp->dist.drive, vp->dist.bits, vp->dist.rate,
             vp->dist.mix);
}

void sequencer_core_preview_melodic_dist(uint8_t layer_idx, uint8_t track,
                                         const seq_dist_t *dist)
{
    if (!dist || !seq_track_exists(layer_idx, track)) return;
    seq_track_apply_dist(layer_idx, track, dist);
}

void sequencer_core_reapply_melodic_dist(uint8_t layer_idx, uint8_t track)
{
    if (seq_track_exists(layer_idx, track)) sequencer_push_track_dist(layer_idx, track);
}
