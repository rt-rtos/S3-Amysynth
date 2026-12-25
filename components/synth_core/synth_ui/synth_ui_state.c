#include "synth_ui/synth_ui_internal.h"
#include "sequencer_core.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static const char *TAG = "synth_ui";

#define SEMITONES_PER_OCTAVE 12
#define MIDI_LOWEST_OCTAVE   (-1)

#if CONFIG_SEQ_STATE_IN_PSRAM
synth_ui_state_t *ui_state_ptr = NULL;

static void allocate_state(void)
{
    if (ui_state_ptr != NULL) return;
    ui_state_ptr = heap_caps_calloc(1, sizeof(synth_ui_state_t), MALLOC_CAP_SPIRAM);
    if (ui_state_ptr != NULL) return;
    ESP_LOGW(TAG, "ui_state: PSRAM alloc failed, using internal heap");
    ui_state_ptr = heap_caps_calloc(1, sizeof(synth_ui_state_t), MALLOC_CAP_DEFAULT);
    if (ui_state_ptr != NULL) return;
    ESP_LOGE(TAG, "ui_state: allocation failed (%u B)", (unsigned)sizeof(synth_ui_state_t));
    abort();
}
#else
static synth_ui_state_t s_static_state;
synth_ui_state_t *ui_state_ptr = &s_static_state;

static void allocate_state(void) {}
#endif

void synth_ui_state_init(void)
{
    allocate_state();
    ui_state.playing      = true;
    ui_state.ui_mode      = UI_MODE_SEQUENCER;
    ui_state.menu_open    = false;
    ui_state.menu_cursor  = 0;
    ui_state.menu_editing = false;
}

void synth_ui_reload_mirror_from_core(bool keep_cursor)
{
    ui_state.num_layers = sequencer_core_get_num_layers();
    for (uint8_t layer_idx = 0; layer_idx < ui_state.num_layers; layer_idx++) {
        sequencer_core_export_layer(layer_idx, &ui_state.layers[layer_idx]);
    }
    if (!keep_cursor || ui_state.active_layer_idx >= ui_state.num_layers) {
        ui_state.active_layer_idx = 0;
        ui_state.selected_track   = 0;
        ui_state.selected_step    = 0;
    }
    ui_clamp_index(&ui_state.selected_track,
                   ui_state.layers[ui_state.active_layer_idx].num_tracks);
    ui_clamp_index(&ui_adsr_layer, ui_state.num_layers);
    ui_state.playing = sequencer_core_get_playing();
    ui_force_redraw = true;
    ESP_LOGI(TAG, "UI mirror reloaded from core: %u layer(s)", ui_state.num_layers);
}

const char *ui_solo_banner_text(void)
{
    if (ui_state.banner_frames_left == 0) return NULL;
    switch (ui_state.banner_code) {
        case DISPLAY_BANNER_SOLO_ON:      return "SOLO";
        case DISPLAY_BANNER_SOLO_OFF:     return "SOLO OFF";
        case DISPLAY_BANNER_SOLO_CLEARED: return "SOLO CLR";
        default:                          return NULL;
    }
}

void ui_note_name(uint8_t midi_note, char name_out[UI_NOTE_NAME_SIZE])
{
    if (SEQ_NOTE_IS_CHORD_SLOT(midi_note)) {
        unsigned chord_number = SEQ_CHORD_SLOT_OF_NOTE(midi_note) + 1u;
        snprintf(name_out, UI_NOTE_NAME_SIZE, "CH%u", chord_number);
        return;
    }
    static const char *const pitch_names[SEMITONES_PER_OCTAVE] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    int octave = midi_note / SEMITONES_PER_OCTAVE + MIDI_LOWEST_OCTAVE;
    snprintf(name_out, UI_NOTE_NAME_SIZE, "%s%d",
             pitch_names[midi_note % SEMITONES_PER_OCTAVE], octave);
}

static void refresh_drum_pcm_mirror(void)
{
    ui_state.drum_pcm = sequencer_core_get_drum_engine() == SEQ_DRUM_PCM;

    const uint8_t layer_idx = ui_state.active_layer_idx;
    seq_layer_t *layer = &ui_state.layers[layer_idx];
    if (ui_state.num_layers == 0 || layer->type != SEQ_LAYER_DRUM) return;
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        layer->track_pcm_preset[track] = sequencer_core_get_drum_pcm_preset(layer_idx, track);
        layer->track_pcm_mode[track]   = sequencer_core_get_drum_pcm_mode(layer_idx, track);
    }
}

static uint32_t hash_displayed_layer(uint32_t hash, const seq_layer_t *layer)
{
    if (layer->type == SEQ_LAYER_DRUM) {
        hash = FNV1A_VALUE(hash, layer->track_pcm_preset);
        hash = FNV1A_VALUE(hash, layer->track_pcm_mode);
    }
    hash = FNV1A_VALUE(hash, layer->type);
    hash = FNV1A_VALUE(hash, layer->patch);
    hash = FNV1A_VALUE(hash, layer->track_patch);
    hash = FNV1A_VALUE(hash, layer->patch_scope);
    hash = FNV1A_VALUE(hash, layer->num_steps);
    hash = FNV1A_VALUE(hash, layer->num_tracks);
    hash = FNV1A_VALUE(hash, layer->track_base_note);
    hash = FNV1A_VALUE(hash, layer->grid);
    return hash;
}

uint32_t seq_view_refresh_and_hash(void)
{
    refresh_drum_pcm_mirror();
    const uint16_t bpm = sequencer_core_get_bpm();

    uint32_t hash = FNV1A_OFFSET;
    hash = FNV1A_VALUE(hash, ui_state.active_layer_idx);
    hash = FNV1A_VALUE(hash, bpm);
    hash = FNV1A_VALUE(hash, ui_state.playing);
    hash = FNV1A_VALUE(hash, ui_state.current_step);
    hash = FNV1A_VALUE(hash, ui_state.selected_track);
    hash = FNV1A_VALUE(hash, ui_state.selected_step);
    hash = FNV1A_VALUE(hash, ui_state.pitch_edit_held);
    hash = FNV1A_VALUE(hash, ui_state.patch_select_held);
    hash = FNV1A_VALUE(hash, ui_state.drum_pcm);
    if (ui_state.num_layers == 0) return hash;
    return hash_displayed_layer(hash, &ui_state.layers[ui_state.active_layer_idx]);
}

uint16_t seq_get_bpm(void)
{
    return sequencer_core_get_bpm();
}

uint8_t seq_get_active_layer_idx(void)
{
    return ui_state.active_layer_idx;
}
