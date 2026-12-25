#include "sequencer_core/seq_core_internal.h"
#include "custompatches/clip_player.h"
#include "custompatches/drone_core.h"
#include "drop_core.h"
#include "lfo_bank.h"
#include "seq_clamp.h"
#include "amy_fx.h"
#include "bus_dyn.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif

uint16_t s_bpm = SEQ_DEFAULT_BPM;
quantizer_state_t s_quantizer = {
    .root_note   = CONFIG_SEQ_QUANTIZER_DEFAULT_ROOT_NOTE,
    .scale_index = CONFIG_SEQ_QUANTIZER_DEFAULT_SCALE,
    .enabled     = CONFIG_SEQ_QUANTIZER_DEFAULT_ENABLED,
};

void sequencer_push_tempo(uint16_t bpm)
{
    amy_event *tempo_event = amy_helpers_event_begin();
    tempo_event->tempo = bpm;
    amy_helpers_event_send(tempo_event);
}

void sequencer_core_set_bpm(uint16_t new_bpm)
{
    s_bpm = SEQ_CLAMP_U16(new_bpm, SEQ_MIN_BPM, SEQ_MAX_BPM);
    sequencer_push_tempo(s_bpm);
    melodic_retune_software_lfos();
    arp_core_refresh_lfo_freq();
    drone_core_refresh_lfo_freq();
    melodic_retune_own_osc_lfos();
#if CONFIG_SYNTH_WIRELESS
    live_play_refresh_lfo_freq();
#endif
    lfo_bank_set_bpm(s_bpm);
    clip_player_on_tempo_change(s_bpm);
    amy_fx_on_tempo_change();
    bus_dyn_on_tempo_change();
}

uint16_t sequencer_core_get_bpm(void) { return s_bpm; }

static void quantizer_changed_refresh_followers(void)
{
    seq_refresh_melodic_layers();
    if (arp_get_quant_mode() != ARP_QUANT_OWN) arp_core_request_reschedule();
    if (drop_get_quant_mode() != ARP_QUANT_OWN) drop_core_request_reschedule();
}

static void repush_key_tracked_filters(void)
{
    for (uint8_t layer_idx = 0; layer_idx < s_num_layers; layer_idx++) {
        for (uint8_t track = 0; track < s_layers[layer_idx].num_tracks; track++) {
            if (seq_track_active_vp(layer_idx, track)->filter.key_track != 0.0f)
                sequencer_push_track_filter(layer_idx, track);
        }
    }
    arp_core_refresh_key_track();
#if CONFIG_SYNTH_WIRELESS
    live_play_refresh_key_track();
#endif
}

void sequencer_core_set_quantizer_enabled(bool enabled)
{
    if (s_quantizer.enabled == enabled) return;
    s_quantizer.enabled = enabled;
    quantizer_changed_refresh_followers();
    ESP_LOGI(TAG, "quantizer %s", enabled ? "enabled" : "disabled");
}

void sequencer_core_set_quantizer_root_note(uint8_t root_note)
{
    s_quantizer.root_note = root_note;
    quantizer_changed_refresh_followers();
    repush_key_tracked_filters();
    ESP_LOGI(TAG, "quantizer root -> %u", root_note);
}

void sequencer_core_set_quantizer_scale(uint8_t scale_index)
{
    s_quantizer.scale_index = (scale_index >= QUANTIZER_SCALE_COUNT) ? 0 : scale_index;
    quantizer_changed_refresh_followers();
    ESP_LOGI(TAG, "quantizer scale -> %u", s_quantizer.scale_index);
}

bool sequencer_core_get_quantizer_enabled(void)
{
    return s_quantizer.enabled;
}

uint8_t sequencer_core_get_quantizer_root_note(void)
{
    return s_quantizer.root_note;
}

uint8_t sequencer_core_get_quantizer_scale(void)
{
    return s_quantizer.scale_index;
}
