#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "arp_core.h"
#include "drop_core.h"
#include "custompatches/drone_core.h"
#include "patch_names.h"
#include "patch_cycle.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#include "esp_log.h"

static const char *TAG = "synth_ui";

#if CONFIG_SEQ_PATCH_BROWSE_FULL_RANGE
#define BROWSABLE_PATCHES .list = NULL, .full_max = SEQ_PATCH_MAX
#else
enum {
    PATCH_JUNO_PIANO_1        = 7,
    PATCH_JUNO_EPIANO_TREMOLO = 104,
    PATCH_DX7_PIANO_1         = 135,
    PATCH_DX7_EPIANO_1        = 138,
    PATCH_DX7_SYN_LEAD_1      = 141,
    PATCH_DX7_FLUTE_1         = 151,
    PATCH_BUILTIN_PIANO       = 256,
};

static const uint16_t s_preselected_patches[] = {
    PATCH_DX7_EPIANO_1,
    PATCH_DX7_PIANO_1,
    PATCH_DX7_SYN_LEAD_1,
    PATCH_DX7_FLUTE_1,
    PATCH_JUNO_PIANO_1,
    PATCH_JUNO_EPIANO_TREMOLO,
    PATCH_BUILTIN_PIANO,
    SEQ_PATCH_SINE,
    SEQ_PATCH_SAW_DOWN,
    SEQ_PATCH_SAW_UP,
    SEQ_PATCH_PULSE,
    SEQ_PATCH_TRIANGLE,
    SEQ_PATCH_NOISE,
    SEQ_PATCH_KS,
    SEQ_PATCH_BASS_1,
    SEQ_PATCH_BASS_2,
    SEQ_PATCH_BASS_3,
    SEQ_PATCH_WAVETABLE_0,
    SEQ_PATCH_WAVETABLE_1,
    SEQ_PATCH_WAVETABLE_2,
    SEQ_PATCH_WAVETABLE_3,
    SEQ_PATCH_WAVETABLE_4,
    SEQ_PATCH_FM_BASS,
    SEQ_PATCH_FM_EPIANO,
    SEQ_PATCH_FM_BELL,
    SEQ_PATCH_FM_LEAD,
    SEQ_PATCH_FM_CUSTOM,
    SEQ_PATCH_ADDITIVE_ORGAN,
    SEQ_PATCH_ADDITIVE_BELL,
    SEQ_PATCH_ADDITIVE_CUSTOM,
    SEQ_PATCH_WAVETABLE_APP_BASE,
    SEQ_PATCH_WAVETABLE_APP_BASE + 1,
    SEQ_PATCH_WAVETABLE_APP_BASE + 2,
    SEQ_PATCH_WAVETABLE_APP_BASE + 3,
    SEQ_PATCH_WAVETABLE_APP_BASE + 4,
    SEQ_PATCH_WAVETABLE_APP_BASE + 5,
    SEQ_PATCH_WAVETABLE_APP_BASE + 6,
    SEQ_PATCH_WAVETABLE_APP_BASE + 7,
    SEQ_PATCH_WAVETABLE_CUSTOM,
};
_Static_assert(SEQ_PATCH_WAVETABLE_APP_SLOTS == 8, "s_preselected_patches lists every slot");
#define PRESELECTED_PATCH_COUNT (sizeof(s_preselected_patches) / sizeof(s_preselected_patches[0]))
#define BROWSABLE_PATCHES .list = s_preselected_patches, .count = PRESELECTED_PATCH_COUNT
#endif

static const patch_domain_t s_melodic_domain = {
    BROWSABLE_PATCHES, .excluded = sequencer_core_patch_unavailable
};

static const patch_domain_t s_drone_domain = {
    BROWSABLE_PATCHES, .excluded = drone_cannot_play_patch
};

static bool layer_is(uint8_t layer_idx, seq_layer_type_t type)
{
    return layer_idx < ui_state.num_layers && ui_state.layers[layer_idx].type == type;
}

static void mirror_track_patch(uint8_t layer_idx, uint8_t track, uint16_t patch)
{
    seq_layer_t *layer = &ui_state.layers[layer_idx];
    layer->track_patch[track] = patch;
    if (track == 0) layer->patch = patch;
}

static void mirror_layer_patch(uint8_t layer_idx, uint16_t patch)
{
    seq_layer_t *layer = &ui_state.layers[layer_idx];
    layer->patch = patch;
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        layer->track_patch[track] = patch;
    }
}

static void log_voice_patch(const char *voice, uint16_t patch)
{
    const char *name = patch_name_for(patch);
    if (name) {
        ESP_LOGI(TAG, "%s patch cycle -> %u (%s)", voice, (unsigned)patch, name);
    } else {
        ESP_LOGI(TAG, "%s patch cycle -> %u", voice, (unsigned)patch);
    }
}

static void log_drum_sound(uint8_t layer_idx, uint8_t track, const char *kind,
                           uint16_t number, const char *name)
{
    if (name) {
        ESP_LOGI(TAG, "drum %s cycle L%u T%u -> %u (%s)",
                 kind, layer_idx + 1u, track + 1u, (unsigned)number, name);
    } else {
        ESP_LOGI(TAG, "drum %s cycle L%u T%u -> %u",
                 kind, layer_idx + 1u, track + 1u, (unsigned)number);
    }
}

static uint16_t cycle_melodic_track(uint8_t layer_idx, uint8_t track, int direction)
{
    const uint16_t current = sequencer_core_get_melodic_track_patch(layer_idx, track);
    sequencer_core_set_melodic_track_patch(
        layer_idx, track, patch_domain_step(&s_melodic_domain, current, direction));

    const uint16_t applied = sequencer_core_get_melodic_track_patch(layer_idx, track);
    mirror_track_patch(layer_idx, track, applied);
    return applied;
}

static uint16_t cycle_melodic_layer(uint8_t layer_idx, int direction)
{
    const uint16_t current = sequencer_core_get_layer_patch(layer_idx);
    sequencer_core_set_layer_patch(
        layer_idx, patch_domain_step(&s_melodic_domain, current, direction));

    const uint16_t applied = sequencer_core_get_layer_patch(layer_idx);
    mirror_layer_patch(layer_idx, applied);
    return applied;
}

void synth_ui_cycle_melodic_patch(int direction)
{
    const uint8_t layer_idx = ui_state.active_layer_idx;
    if (direction == 0 || !layer_is(layer_idx, SEQ_LAYER_MELODIC)) return;

    uint16_t applied;
    if (sequencer_core_get_patch_scope(layer_idx) == SEQ_PATCH_SCOPE_TRACK) {
        const uint8_t track = ui_state.selected_track;
        if (track >= SEQ_MAX_TRACKS) return;
        applied = cycle_melodic_track(layer_idx, track, direction);
    } else {
        applied = cycle_melodic_layer(layer_idx, direction);
    }

    const char *name = patch_name_for(applied);
    if (name) {
        ESP_LOGI(TAG, "L%u melodic patch -> %u (%s)", layer_idx + 1u, (unsigned)applied, name);
    } else {
        ESP_LOGI(TAG, "L%u melodic patch -> %u", layer_idx + 1u, (unsigned)applied);
    }
}

void synth_ui_cycle_drum_patch(int direction)
{
    const uint8_t layer_idx = ui_state.active_layer_idx;
    if (direction == 0 || !layer_is(layer_idx, SEQ_LAYER_DRUM)) return;

    const uint8_t track = ui_state.selected_track;
    if (track >= SEQ_MAX_TRACKS) return;

    if (sequencer_core_get_drum_engine() == SEQ_DRUM_PCM) {
        const uint16_t preset = sequencer_core_cycle_drum_pcm_preset(layer_idx, track, direction);
        ui_state.layers[layer_idx].track_pcm_preset[track] = preset;
        log_drum_sound(layer_idx, track, "PCM preset", preset, pcm_preset_name_for(preset));
    } else {
        const uint16_t patch = sequencer_core_cycle_drum_patch(layer_idx, track, direction);
        mirror_track_patch(layer_idx, track, patch);
        log_drum_sound(layer_idx, track, "patch", patch, patch_name_for(patch));
    }
}

void synth_ui_cycle_fm_algo(int direction)
{
    const uint8_t layer_idx = ui_state.active_layer_idx;
    if (direction == 0 || !layer_is(layer_idx, SEQ_LAYER_MELODIC)) return;

    const int algorithm = sequencer_core_cycle_layer_fm_algo(layer_idx, direction);
    const bool is_fm_layer = algorithm >= 0;
    ui_state.banner_code = is_fm_layer ? (uint8_t)algorithm : DISPLAY_BANNER_NOT_FM;
    ui_state.banner_frames_left = UI_BANNER_FRAMES;
    ui_force_redraw = true;
}

void synth_ui_drop_cycle_patch(int direction)
{
    if (direction == 0) return;
    const drop_voice_id_t voice = drop_get_focus();
    const uint16_t patch = patch_domain_step(&s_melodic_domain, drop_get_patch(voice), direction);
    drop_set_patch(voice, patch);
    synth_ui_drop_mark_focus_hold_turned();
    ESP_LOGI(TAG, "drop %s patch cycle -> %u", voice == DROP_VOICE_SUB ? "sub" : "main",
             (unsigned)patch);
}

void synth_ui_arp_cycle_patch(int direction)
{
    if (direction == 0) return;
    const uint16_t patch = patch_domain_step(&s_melodic_domain, arp_get_patch(), direction);
    arp_set_patch(patch);
    log_voice_patch("arp", patch);
}

#if CONFIG_SYNTH_WIRELESS
static bool excluded_from_live_waves(uint16_t patch)
{
    return !SEQ_PATCH_IS_CYCLED_WITH_WAVES(patch) || sequencer_core_patch_unavailable(patch);
}

static bool excluded_from_live_presets(uint16_t patch)
{
    return SEQ_PATCH_IS_CYCLED_WITH_WAVES(patch) || sequencer_core_patch_unavailable(patch);
}

static const patch_domain_t s_live_wave_domain = {
    BROWSABLE_PATCHES, .excluded = excluded_from_live_waves
};
static const patch_domain_t s_live_preset_domain = {
    BROWSABLE_PATCHES, .excluded = excluded_from_live_presets
};

void synth_ui_cycle_live_patch(int direction)
{
    if (direction == 0) return;
    const patch_domain_t *domain = live_play_get_wave_group_selected() ? &s_live_wave_domain
                                                             : &s_live_preset_domain;
    const uint16_t patch = patch_domain_step(domain, live_play_get_patch(), direction);
    live_play_set_patch(patch);
    log_voice_patch("live", patch);
}
#endif

void synth_ui_drone_cycle_patch(int direction)
{
    if (direction == 0) return;
    const uint16_t patch = patch_domain_step(&s_drone_domain, drone_get_patch(), direction);
    drone_set_patch(patch);
    log_voice_patch("drone", patch);
    ui_force_redraw = true;
}
