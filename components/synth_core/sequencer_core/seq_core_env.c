#include "sequencer_core/seq_core_internal.h"
#include "voice_config.h"
#include "seq_clamp.h"

static seq_env_t eg_clamped(const seq_env_t *env)
{
    return (seq_env_t){
        .attack_ms   = SEQ_CLAMP_U32(env->attack_ms,
                                     VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS),
        .decay_ms    = SEQ_CLAMP_U32(env->decay_ms, 0, VOICE_ENV_TIME_MAX_MS),
        .sustain_pct = SEQ_CLAMP_U8(env->sustain_pct, 0, VOICE_ENV_SUSTAIN_MAX_PCT),
        .release_ms  = SEQ_CLAMP_U32(env->release_ms,
                                     VOICE_ENV_RELEASE_MIN_MS, VOICE_ENV_TIME_MAX_MS),
        .eg_type     = env->eg_type,
    };
}

static void seq_track_apply_eg0(uint8_t layer_idx, uint8_t track, const seq_env_t *env)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    int voice_osc_or_all = sequencer_core_patch_voice_osc_or_all(layer->track_patch[track]);
    sequencer_core_push_eg0_osc(layer->synth_id[track], voice_osc_or_all, env);
}

void seq_track_apply_eg1(uint8_t layer_idx, uint8_t track,
                         const seq_env_t *env)
{
    uint8_t synth = s_layers[layer_idx].synth_id[track];
    seq_voice_layout_t layout;
    if (!seq_track_voice_layout(layer_idx, track, &layout)) {
        sequencer_core_push_eg1(synth, VOICE_BASE_OSC, env);
        return;
    }
    for (uint8_t osc = 0; layout.filter_amp_osc_mask >> osc != 0; osc++) {
        if (layout.filter_amp_osc_mask & (1u << osc))
            sequencer_core_push_eg1(synth, osc, env);
    }
}

void sequencer_push_track_eg0(uint8_t layer_idx, uint8_t track)
{
#if CONFIG_SEQ_MELODIC_ENVELOPE_ENABLED
    seq_track_apply_eg0(layer_idx, track, seq_track_eg0(layer_idx, track));
#else
    (void)layer_idx; (void)track;
#endif
}

bool sequencer_core_get_melodic_eg0(uint8_t layer_idx, uint8_t track,
                                    seq_env_t *out)
{
    if (!out || !seq_track_exists(layer_idx, track)) return false;
    *out = *seq_track_eg0(layer_idx, track);
    return true;
}

void sequencer_core_set_melodic_eg0(uint8_t layer_idx, uint8_t track,
                                    const seq_env_t *env)
{
    if (!env || !seq_track_exists(layer_idx, track)) return;
    voice_params_t *vp = seq_track_active_vp(layer_idx, track);

    vp->eg0 = eg_clamped(env);
    vp->eg0_authored = true;
    seq_push_tracks_sharing_vp(layer_idx, track, sequencer_push_track_eg0);
    ESP_LOGI(TAG, "env L%u T%u [%s] -> A%u D%u S%u%% R%u (authored)",
             layer_idx + 1u, track + 1u, seq_vp_source_name(layer_idx, track),
             (unsigned)vp->eg0.attack_ms, (unsigned)vp->eg0.decay_ms,
             (unsigned)vp->eg0.sustain_pct, (unsigned)vp->eg0.release_ms);
#if CONFIG_SEQ_ENV_DEBUG_DUMP
    ESP_LOGW(TAG, "ENVDUMP sent to synth %u: eg_type=%u bp0=[%ums,1.0] "
                  "bp1=[%ums,%.3f] bp2=[%ums,0.0]",
             (unsigned)s_layers[layer_idx].synth_id[track], (unsigned)vp->eg0.eg_type,
             (unsigned)vp->eg0.attack_ms,
             (unsigned)vp->eg0.decay_ms, (double)vp->eg0.sustain_pct / 100.0,
             (unsigned)vp->eg0.release_ms);
#endif
}

void sequencer_push_track_eg1(uint8_t layer_idx, uint8_t track)
{
    seq_track_apply_eg1(layer_idx, track, seq_track_eg1(layer_idx, track));
}

bool sequencer_core_get_melodic_eg1(uint8_t layer_idx, uint8_t track,
                                    seq_env_t *out)
{
    if (!out || !seq_track_exists(layer_idx, track)) return false;
    *out = *seq_track_eg1(layer_idx, track);
    return true;
}

void sequencer_core_set_melodic_eg1(uint8_t layer_idx, uint8_t track,
                                    const seq_env_t *env)
{
    if (!env || !seq_track_exists(layer_idx, track)) return;
    voice_params_t *vp = seq_track_active_vp(layer_idx, track);

    vp->eg1 = eg_clamped(env);
    vp->eg1_authored = true;
    seq_push_tracks_sharing_vp(layer_idx, track, sequencer_push_track_eg1);
    ESP_LOGI(TAG, "env1 L%u T%u [%s] -> A%u D%u S%u%% R%u (authored)",
             layer_idx + 1u, track + 1u, seq_vp_source_name(layer_idx, track),
             (unsigned)vp->eg1.attack_ms, (unsigned)vp->eg1.decay_ms,
             (unsigned)vp->eg1.sustain_pct, (unsigned)vp->eg1.release_ms);
}

void sequencer_core_preview_melodic_eg0(uint8_t layer_idx, uint8_t track,
                                        const seq_env_t *env)
{
    if (!env || !seq_track_exists(layer_idx, track)) return;
    seq_track_apply_eg0(layer_idx, track, env);
}

static void preview_eg1_on_base_osc_only(uint8_t synth, const seq_env_t *env)
{
    sequencer_core_push_eg1(synth, VOICE_BASE_OSC, env);
}

void sequencer_core_preview_melodic_eg1(uint8_t layer_idx, uint8_t track,
                                        const seq_env_t *env)
{
    if (!env || !seq_track_exists(layer_idx, track)) return;
    preview_eg1_on_base_osc_only(s_layers[layer_idx].synth_id[track], env);
}

bool sequencer_core_melodic_eg_authored(uint8_t layer_idx, uint8_t track,
                                        uint8_t eg_index)
{
    return sequencer_core_melodic_group_authored(
        layer_idx, track, (eg_index == SEQ_EG1) ? SEQ_VP_GROUP_EG1 : SEQ_VP_GROUP_EG0);
}

float sequencer_core_get_melodic_amp_trim(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return 1.0f;
    return seq_track_amp_trim(&s_layers[layer_idx], track);
}

void sequencer_core_set_melodic_amp_trim(uint8_t layer_idx, uint8_t track,
                                         float amp_trim)
{
    if (!seq_track_exists(layer_idx, track)) return;
    s_layers[layer_idx].track_vp[track].amp_trim = SEQ_CLAMP_F32(amp_trim, 0.0f, 1.0f);
    seq_emit_track(layer_idx, track);
}
