#include "sequencer_core/seq_core_internal.h"

bool sequencer_core_export_layer(uint8_t layer_idx, seq_layer_t *out)
{
    if (layer_idx >= s_num_layers || !out) return false;
    *out = s_layers[layer_idx];
    return true;
}

static void move_track_base_note(seq_layer_t *layer, uint8_t track, uint8_t new_note)
{
    uint8_t old_note = layer->track_base_note[track];
    if (old_note == new_note) return;
    layer->track_base_note[track] = new_note;
    uint8_t num_steps = layer->num_steps;
    if (num_steps > SEQ_MAX_STEPS) num_steps = SEQ_MAX_STEPS;
    for (uint8_t step = 0; step < num_steps; step++) {
        if (layer->step_note[track][step] == old_note) layer->step_note[track][step] = new_note;
    }
}

bool sequencer_core_export_layer_with_source_notes(uint8_t layer_idx, seq_layer_t *out)
{
    if (!sequencer_core_export_layer(layer_idx, out)) return false;
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        move_track_base_note(out, track, s_track_source_note[layer_idx][track]);
    }
    return true;
}

static void take_source_notes_from_layer(uint8_t layer_idx)
{
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        uint8_t note = s_layers[layer_idx].track_base_note[track];
        s_track_source_note[layer_idx][track] = note;
        if (!SEQ_NOTE_IS_CHORD_SLOT(note)) {
            s_track_last_plain_note[layer_idx][track] = note;
        }
    }
}

static void resolve_layer_notes(uint8_t layer_idx)
{
    seq_layer_t *layer = &s_layers[layer_idx];
    uint8_t resolved_note[SEQ_MAX_TRACKS];
    seq_resolve_layer_notes_off_render_task(layer_idx, layer->chord_root, layer->chord_type,
                                            resolved_note);
    for (uint8_t track = 0; track < layer->num_tracks; track++) {
        move_track_base_note(layer, track, resolved_note[track]);
    }
}

typedef struct {
    uint8_t  synth_id[SEQ_MAX_TRACKS];
    uint16_t pcm_preset[SEQ_MAX_TRACKS];
    uint8_t  pcm_mode[SEQ_MAX_TRACKS];
} loaded_synths_t;

static loaded_synths_t loaded_synths_of(const seq_layer_t *layer)
{
    loaded_synths_t loaded;
    memcpy(loaded.synth_id, layer->synth_id, sizeof loaded.synth_id);
    memcpy(loaded.pcm_preset, layer->track_pcm_preset, sizeof loaded.pcm_preset);
    memcpy(loaded.pcm_mode, layer->track_pcm_mode, sizeof loaded.pcm_mode);
    return loaded;
}

static void keep_loaded_synths(seq_layer_t *layer, const loaded_synths_t *loaded)
{
    memcpy(layer->synth_id, loaded->synth_id, sizeof loaded->synth_id);
    if (layer->type != SEQ_LAYER_DRUM) return;
    memcpy(layer->track_pcm_preset, loaded->pcm_preset, sizeof loaded->pcm_preset);
    memcpy(layer->track_pcm_mode, loaded->pcm_mode, sizeof loaded->pcm_mode);
}

static void load_drum_samples_of(uint8_t layer_idx, const seq_layer_t *src)
{
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        sequencer_core_set_drum_pcm_mode(layer_idx, track, src->track_pcm_mode[track]);
        sequencer_core_set_drum_pcm_preset(layer_idx, track, src->track_pcm_preset[track]);
    }
}

bool sequencer_core_import_layer(uint8_t layer_idx, const seq_layer_t *src)
{
    seq_assert_on_layer_edit_task();
    if (layer_idx >= s_num_layers || !src) return false;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != src->type) return false;

    uint8_t num_tracks = SEQ_CLAMP_U8(src->num_tracks, SEQ_TRACKS_DEFAULT, SEQ_MAX_TRACKS);
    for (uint8_t track = num_tracks; track < layer->num_tracks; track++) {
        seq_silence_and_free_track(layer_idx, track);
    }

    const loaded_synths_t loaded = loaded_synths_of(layer);

    seq_shut_out_layer_readers();
    *layer = *src;
    keep_loaded_synths(layer, &loaded);
    layer->num_tracks = num_tracks;
    take_source_notes_from_layer(layer_idx);
    resolve_layer_notes(layer_idx);
    seq_let_in_layer_readers();

    seq_configure_layer_synths(layer_idx);
    if (layer->type == SEQ_LAYER_DRUM) load_drum_samples_of(layer_idx, src);

    sequencer_core_trig_forget_all_history();
    seq_resync_layer(layer_idx);
    return true;
}
