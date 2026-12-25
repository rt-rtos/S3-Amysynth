#include "sdkconfig.h"
#include "synth_ui/ui_voice_target.h"
#include "synth_ui/synth_ui_internal.h"
#include "sequencer_core.h"
#include "seq_core_config.h"
#include "voice_config.h"
#include "arp_core.h"
#include "drop_core.h"
#include "custompatches/drone_core.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif

#define NO_PATCH UINT16_MAX

uint8_t vt_active_melodic_layer(void)
{
    uint8_t layer = ui_state.active_layer_idx;
    if (layer >= ui_state.num_layers) return NO_MELODIC_LAYER;
    if (ui_state.layers[layer].type != SEQ_LAYER_MELODIC) return NO_MELODIC_LAYER;
    return layer;
}

static bool has_editable_synth(voice_target_kind_t kind)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        return vt_active_melodic_layer() != NO_MELODIC_LAYER;
    case VT_ARP:
    case VT_DROP:
    case VT_DRONE:
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
#endif
        return true;
    default:
        return false;
    }
}

static bool is_sequenced(voice_target_kind_t kind)
{
    return kind == VT_SELECTED_TRACK || kind == VT_ARP || kind == VT_DROP;
}

float vt_get_level(voice_target_kind_t kind)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        return sequencer_core_get_melodic_amp_trim(ui_state.active_layer_idx,
                                                   ui_state.selected_track);
    case VT_ARP:
        return arp_get_amp_trim();
    case VT_DROP:
        return drop_get_amp_trim(drop_get_focus());
    case VT_DRONE:
        return drone_get_amp_trim();
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
        return live_play_get_amp_trim();
#endif
    default:
        return 1.0f;
    }
}

void vt_set_level(voice_target_kind_t kind, float level)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        sequencer_core_set_melodic_amp_trim(ui_state.active_layer_idx,
                                            ui_state.selected_track, level);
        break;
    case VT_ARP:
        arp_set_amp_trim(level);
        break;
    case VT_DROP:
        drop_set_amp_trim(drop_get_focus(), level);
        break;
    case VT_DRONE:
        drone_set_amp_trim(level);
        break;
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
        live_play_set_amp_trim(level);
        break;
#endif
    default:
        break;
    }
}

bool vt_has_filter(voice_target_kind_t kind)
{
    return has_editable_synth(kind);
}

bool vt_get_filter(voice_target_kind_t kind, seq_filter_t *out)
{
    switch (kind) {
    case VT_SELECTED_TRACK: {
        uint8_t layer = vt_active_melodic_layer();
        if (layer == NO_MELODIC_LAYER) return false;
        return sequencer_core_get_melodic_filter(layer, ui_state.selected_track, out);
    }
    case VT_ARP:
        arp_get_filter(out);
        return true;
    case VT_DROP:
        drop_get_filter(drop_get_focus(), out);
        return true;
    case VT_DRONE:
        drone_get_filter(out);
        return true;
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
        live_play_get_filter(out);
        return true;
#endif
    default:
        return false;
    }
}

void vt_set_filter(voice_target_kind_t kind, const seq_filter_t *filter)
{
    switch (kind) {
    case VT_SELECTED_TRACK: {
        uint8_t layer = vt_active_melodic_layer();
        if (layer == NO_MELODIC_LAYER) return;
        sequencer_core_set_melodic_filter(layer, ui_state.selected_track, filter);
        break;
    }
    case VT_ARP:
        arp_set_filter(filter);
        break;
    case VT_DROP:
        drop_set_filter(drop_get_focus(), filter);
        break;
    case VT_DRONE:
        drone_set_filter(filter);
        break;
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
        live_play_set_filter(filter);
        break;
#endif
    default:
        break;
    }
}

bool vt_has_mute(voice_target_kind_t kind)
{
    return is_sequenced(kind);
}

bool vt_get_mute(voice_target_kind_t kind)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        return sequencer_core_get_track_mute(ui_state.active_layer_idx,
                                             ui_state.selected_track);
    case VT_ARP:
        return arp_get_muted();
    case VT_DROP:
        return drop_get_muted(drop_get_focus());
    default:
        return false;
    }
}

void vt_set_mute(voice_target_kind_t kind, bool muted)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        sequencer_core_set_track_mute(ui_state.active_layer_idx,
                                      ui_state.selected_track, muted);
        break;
    case VT_ARP:
        arp_set_muted(muted);
        break;
    case VT_DROP:
        drop_set_muted(drop_get_focus(), muted);
        break;
    default:
        break;
    }
}

bool vt_has_solo(voice_target_kind_t kind)
{
    return is_sequenced(kind);
}

bool vt_get_solo(voice_target_kind_t kind)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        return sequencer_core_get_track_solo(ui_state.active_layer_idx,
                                             ui_state.selected_track);
    case VT_ARP:
        return sequencer_core_get_arp_solo();
    case VT_DROP:
        return sequencer_core_get_drop_solo((uint8_t)drop_get_focus());
    default:
        return false;
    }
}

void vt_set_solo(voice_target_kind_t kind, bool solo)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        sequencer_core_set_track_solo(ui_state.active_layer_idx,
                                      ui_state.selected_track, solo);
        break;
    case VT_ARP:
        sequencer_core_set_arp_solo(solo);
        break;
    case VT_DROP:
        sequencer_core_set_drop_solo((uint8_t)drop_get_focus(), solo);
        break;
    default:
        break;
    }
}

bool vt_has_gate(voice_target_kind_t kind)
{
    return is_sequenced(kind);
}

uint16_t vt_get_gate_pct(voice_target_kind_t kind)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        return sequencer_core_get_layer_gate_pct(ui_state.active_layer_idx);
    case VT_ARP:
        return arp_get_gate_pct();
    case VT_DROP:
        return drop_get_gate_pct(drop_get_focus());
    default:
        return 0;
    }
}

static uint8_t gate_pct_up_to_one_step(uint16_t gate_pct)
{
    return (uint8_t)(gate_pct > GATE_FULL_STEP_PCT ? GATE_FULL_STEP_PCT : gate_pct);
}

void vt_set_gate_pct(voice_target_kind_t kind, uint16_t gate_pct)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        sequencer_core_set_layer_gate_pct(ui_state.active_layer_idx, gate_pct);
        break;
    case VT_ARP:
        arp_set_gate_pct(gate_pct_up_to_one_step(gate_pct));
        break;
    case VT_DROP:
        drop_set_gate_pct(drop_get_focus(), gate_pct_up_to_one_step(gate_pct));
        break;
    default:
        break;
    }
}

bool vt_has_glide(voice_target_kind_t kind)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
    case VT_ARP:
    case VT_DROP:
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
#endif
        return true;
    default:
        return false;
    }
}

uint16_t vt_get_glide_ms(voice_target_kind_t kind)
{
    switch (kind) {
    case VT_SELECTED_TRACK: {
        uint8_t layer = vt_active_melodic_layer();
        return (layer == NO_MELODIC_LAYER) ? 0u : sequencer_core_get_melodic_portamento_ms(layer);
    }
    case VT_ARP:
        return arp_get_portamento_ms();
    case VT_DROP:
        return drop_get_portamento_ms(drop_get_focus());
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
        return live_play_get_glide_ms();
#endif
    default:
        return 0;
    }
}

void vt_set_glide_ms(voice_target_kind_t kind, uint16_t glide_ms)
{
    switch (kind) {
    case VT_SELECTED_TRACK: {
        uint8_t layer = vt_active_melodic_layer();
        if (layer == NO_MELODIC_LAYER) return;
        if (glide_ms > SEQ_MELODIC_PORTAMENTO_MAX_MS) glide_ms = SEQ_MELODIC_PORTAMENTO_MAX_MS;
        sequencer_core_set_melodic_portamento_ms(layer, glide_ms);
        break;
    }
    case VT_ARP:
        if (glide_ms > ARP_PORTAMENTO_MAX_MS) glide_ms = ARP_PORTAMENTO_MAX_MS;
        arp_set_portamento_ms(glide_ms);
        break;
    case VT_DROP:
        if (glide_ms > DROP_PORTAMENTO_MAX_MS) glide_ms = DROP_PORTAMENTO_MAX_MS;
        drop_set_portamento_ms(drop_get_focus(), glide_ms);
        break;
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
        if (glide_ms > LIVE_PLAY_GLIDE_MAX_MS) glide_ms = LIVE_PLAY_GLIDE_MAX_MS;
        live_play_set_glide_ms(glide_ms);
        break;
#endif
    default:
        break;
    }
}

bool vt_has_unison(voice_target_kind_t kind)
{
    return has_editable_synth(kind);
}

void vt_get_unison(voice_target_kind_t kind, voice_unison_t *out)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        *out = sequencer_core_get_track_unison(vt_active_melodic_layer(),
                                               ui_state.selected_track);
        break;
    case VT_ARP:
        arp_get_unison(out);
        break;
    case VT_DROP:
        drop_get_unison(drop_get_focus(), out);
        break;
    case VT_DRONE:
        drone_get_unison(out);
        break;
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
        live_play_get_unison(out);
        break;
#endif
    default:
        *out = voice_unison_defaults();
        break;
    }
}

uint8_t vt_unison_max_copies(voice_target_kind_t kind)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        return sequencer_core_track_unison_max(vt_active_melodic_layer(),
                                               ui_state.selected_track);
    case VT_ARP:
        return arp_unison_max();
    case VT_DROP:
        return drop_unison_max(drop_get_focus());
    case VT_DRONE:
        return drone_unison_max();
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
        return live_play_unison_max();
#endif
    default:
        return 0u;
    }
}

static uint16_t current_patch(voice_target_kind_t kind)
{
    switch (kind) {
    case VT_SELECTED_TRACK:
        return sequencer_core_get_melodic_track_patch(vt_active_melodic_layer(),
                                                      ui_state.selected_track);
    case VT_ARP:
        return arp_get_patch();
    case VT_DROP:
        return drop_get_patch(drop_get_focus());
    case VT_DRONE:
        return drone_get_patch();
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
        return live_play_get_patch();
#endif
    default:
        return NO_PATCH;
    }
}

bool vt_unison_mono_only(voice_target_kind_t kind)
{
    return sequencer_core_is_juno_patch(current_patch(kind));
}

bool vt_unison_frame_applies(voice_target_kind_t kind)
{
    return sequencer_core_is_wavetable_patch(current_patch(kind));
}

void vt_set_unison(voice_target_kind_t kind, const voice_unison_t *unison)
{
    switch (kind) {
    case VT_SELECTED_TRACK: {
        uint8_t layer = vt_active_melodic_layer();
        if (layer == NO_MELODIC_LAYER) return;
        if (sequencer_core_get_patch_scope(layer) == SEQ_PATCH_SCOPE_TRACK)
            sequencer_core_set_track_unison(layer, ui_state.selected_track, unison);
        else
            sequencer_core_set_layer_unison(layer, unison);
        break;
    }
    case VT_ARP:
        arp_set_unison(unison);
        break;
    case VT_DROP:
        drop_set_unison(drop_get_focus(), unison);
        break;
    case VT_DRONE:
        drone_set_unison(unison);
        break;
#if CONFIG_SYNTH_WIRELESS
    case VT_LIVE:
        live_play_set_unison(unison);
        break;
#endif
    default:
        break;
    }
}

const char *vt_title(voice_target_kind_t kind)
{
    switch (kind) {
    case VT_ARP:       return "ARP";
    case VT_DROP:      return drop_get_focus() == DROP_VOICE_SUB ? "SUB" : "DROP";
    case VT_LIVE:      return "LIVE";
    case VT_DRONE:     return "DRONE";
    default:           return NULL;
    }
}
