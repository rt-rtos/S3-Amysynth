#include "sequencer_core/seq_core_internal.h"
#include "custompatches/drum_cache.h"
#include "voice_config.h"
#include "lfo_bank.h"
#include "esp_heap_caps.h"
#include <assert.h>
#include <stdatomic.h>

#if CONFIG_SEQ_STATE_IN_PSRAM
seq_layer_t *s_layers = NULL;
#else
static seq_layer_t s_layers_storage[SEQ_MAX_LAYERS];
seq_layer_t *s_layers = s_layers_storage;
#endif
uint8_t       s_num_layers                = 0;
bool          s_playing                   = true;
uint16_t      s_last_chosen_melodic_patch = CONFIG_SEQ_MELODIC_PATCH;

static TaskHandle_t s_layer_edit_task = NULL;

static atomic_int s_layer_writers;
static atomic_int s_layer_readers;

void seq_layer_reader_leave(void)
{
    atomic_fetch_sub(&s_layer_readers, 1);
}

/* Each side raises its own count before it reads the other's, in the default seq_cst order: with either load
 * relaxed, or the read first, a reader and a writer can both go ahead. */
bool seq_layer_reader_enter(void)
{
    atomic_fetch_add(&s_layer_readers, 1);
    if (atomic_load(&s_layer_writers) == 0) return true;
    seq_layer_reader_leave();
    return false;
}

void seq_shut_out_layer_readers(void)
{
    atomic_fetch_add(&s_layer_writers, 1);
    while (atomic_load(&s_layer_readers) != 0) vTaskDelay(1);
}

void seq_let_in_layer_readers(void)
{
    atomic_fetch_sub(&s_layer_writers, 1);
}

void sequencer_core_set_layer_edit_task(TaskHandle_t layer_edit_task)
{
    s_layer_edit_task = layer_edit_task;
}

void seq_assert_on_layer_edit_task(void)
{
#if !defined(NDEBUG)
    configASSERT(s_layer_edit_task == NULL ||
                 xTaskGetCurrentTaskHandle() == s_layer_edit_task);
#endif
}

enum { NOTE_C4 = 60, NOTE_E4 = 64, NOTE_G4 = 67, NOTE_B4 = 71, NOTE_D5 = 74 };

static const uint8_t MELODIC_DEFAULT_NOTE[] = {NOTE_C4, NOTE_E4, NOTE_G4, NOTE_B4, NOTE_D5};
_Static_assert(sizeof(MELODIC_DEFAULT_NOTE) == SEQ_MAX_TRACKS,
               "one default melodic note per track");

static const seq_env_t MELODIC_ENV_IF_NOT_IN_FILE = {
    .eg_type = SEQ_ENV_TYPE_NORMAL,
    .attack_ms = 4, .decay_ms = 100, .sustain_pct = 60, .release_ms = 200,
};
#define MELODIC_PATCH_IF_NOT_IN_FILE    SEQ_PATCH_SINE
#define MELODIC_VOICES_IF_NOT_IN_FILE   1u
#define MELODIC_GATE_PCT_IF_NOT_IN_FILE 92u
#define GROOVE_FULL_PCT                 100u

static void set_track_note(seq_layer_t *layer, uint8_t track, uint8_t note)
{
    layer->track_base_note[track] = note;
    memset(layer->step_note[track], note, sizeof layer->step_note[track]);
}

void seq_layer_clear_track_steps_except_notes(seq_layer_t *layer, uint8_t track)
{
#define FILL_LANE(lane, cleared) memset(layer->lane[track], (cleared), sizeof layer->lane[track]);
    SEQ_STEP_LANES_EXCEPT_NOTES(FILL_LANE)
#undef FILL_LANE
}

static void copy_track_steps_except_notes(seq_layer_t *layer, uint8_t to, uint8_t from)
{
#define COPY_LANE(lane, cleared) memcpy(layer->lane[to], layer->lane[from], sizeof layer->lane[to]);
    SEQ_STEP_LANES_EXCEPT_NOTES(COPY_LANE)
#undef COPY_LANE
}

static void set_drum_defaults(seq_layer_t *layer)
{
    layer->gate_pct   = SEQ_DRUM_GATE_DEFAULT_PCT;
    layer->num_voices = SEQ_DRUM_VOICES;
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        layer->track_patch[track] = seq_drum_default_patch(track);
        set_track_note(layer, track, seq_drum_default_note(track));
    }
    layer->patch = layer->track_patch[0];
}

static void set_melodic_envelope_defaults(voice_params_t *vp)
{
    vp->eg0 = MELODIC_ENV_IF_NOT_IN_FILE;
    vp->eg1 = seq_default_melodic_eg1();
}

static void set_melodic_defaults(seq_layer_t *layer)
{
    layer->gate_pct   = MELODIC_GATE_PCT_IF_NOT_IN_FILE;
    layer->num_voices = MELODIC_VOICES_IF_NOT_IN_FILE;
    layer->patch      = MELODIC_PATCH_IF_NOT_IN_FILE;
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        layer->track_patch[track] = MELODIC_PATCH_IF_NOT_IN_FILE;
        set_track_note(layer, track, MELODIC_DEFAULT_NOTE[track]);
        set_melodic_envelope_defaults(&layer->track_vp[track]);
    }
    set_melodic_envelope_defaults(&layer->layer_vp);
}

void seq_layer_file_defaults(seq_layer_type_t type, seq_layer_t *layer)
{
    memset(layer, 0, sizeof *layer);
    layer->type             = type;
    layer->num_steps        = SEQ_STEPS_DEFAULT;
    layer->num_tracks       = SEQ_TRACKS_DEFAULT;
    layer->groove_pct       = GROOVE_FULL_PCT;
    layer->fm_algo_override = SEQ_FM_ALGO_FROM_PATCH;

    voice_params_init_defaults(&layer->layer_vp);
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        voice_params_init_defaults(&layer->track_vp[track]);
        layer->track_unison[track] = voice_unison_defaults();
        seq_layer_clear_track_steps_except_notes(layer, track);
    }

    if (type == SEQ_LAYER_DRUM) set_drum_defaults(layer);
    else                        set_melodic_defaults(layer);
}

static void allocate_layers_or_abort(void)
{
#if CONFIG_SEQ_STATE_IN_PSRAM
    if (s_layers != NULL) return;
    const size_t bytes = SEQ_MAX_LAYERS * sizeof(seq_layer_t);
    s_layers = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (s_layers == NULL) {
        ESP_LOGW(TAG, "s_layers: PSRAM alloc failed, using internal heap");
        s_layers = heap_caps_malloc(bytes, MALLOC_CAP_DEFAULT);
    }
    if (s_layers == NULL) {
        ESP_LOGE(TAG, "s_layers: allocation failed (%u B)", (unsigned)bytes);
        abort();
    }
#endif
}

static void forget_lfo_bank_refs(uint8_t layer_idx)
{
#if CONFIG_SEQ_LFO_SHARED
    memset(s_held_lfo1_synth[layer_idx], LFO_BANK_NONE, sizeof(s_held_lfo1_synth[layer_idx]));
    memset(s_held_lfo2_synth[layer_idx], LFO_BANK_NONE, sizeof(s_held_lfo2_synth[layer_idx]));
#else
    (void)layer_idx;
#endif
}

#define PER_LAYER_TABLES(X)    \
    X(s_layers)                \
    X(s_last_playhead_step)    \
    X(s_track_source_note)     \
    X(s_track_last_plain_note) \
    X(s_built_voice_count)     \
    X(s_software_lfo_phase)    \
    X(s_software_lfo_hz)       \
    X(s_software_lfo_held_random)

static void clear_per_layer_tables(void)
{
#define CLEAR_TABLE(table) memset((table), 0, SEQ_MAX_LAYERS * sizeof((table)[0]));
    PER_LAYER_TABLES(CLEAR_TABLE)
#undef CLEAR_TABLE
    for (uint8_t li = 0; li < SEQ_MAX_LAYERS; li++) forget_lfo_bank_refs(li);
}

static void remove_from_per_layer_tables(uint8_t layer_idx)
{
    const size_t layers_above = s_num_layers - layer_idx - 1u;
#define CLOSE_GAP(table) \
    memmove(&(table)[layer_idx], &(table)[layer_idx + 1], layers_above * sizeof((table)[0]));
    PER_LAYER_TABLES(CLOSE_GAP)
#if CONFIG_SEQ_LFO_SHARED
    CLOSE_GAP(s_held_lfo1_synth)
    CLOSE_GAP(s_held_lfo2_synth)
#endif
#undef CLOSE_GAP
    uint8_t vacated_idx = (uint8_t)(s_num_layers - 1u);
    forget_lfo_bank_refs(vacated_idx);
}

static void apply_kconfig_quantizer(void)
{
    s_quantizer.enabled     = CONFIG_SEQ_QUANTIZER_DEFAULT_ENABLED;
    s_quantizer.root_note   = CONFIG_SEQ_QUANTIZER_DEFAULT_ROOT_NOTE;
    s_quantizer.scale_index = CONFIG_SEQ_QUANTIZER_DEFAULT_SCALE;
    if (s_quantizer.scale_index >= QUANTIZER_SCALE_COUNT) {
        s_quantizer.scale_index = 0;
    }
}

void sequencer_core_init(void)
{
    amy_helpers_init();
    sequencer_core_trig_pump_init();
    lfo_bank_init();
    s_num_layers = 0;
    allocate_layers_or_abort();
    clear_per_layer_tables();
    s_playing                   = true;
    s_bpm                       = SEQ_DEFAULT_BPM;
    s_last_chosen_melodic_patch = CONFIG_SEQ_MELODIC_PATCH;
    seq_progression_init();
    apply_kconfig_quantizer();
    DIAG_HEAP_CHECK("core_init: before push_tempo");
    sequencer_push_tempo(s_bpm);
    DIAG_HEAP_CHECK("core_init: after push_tempo");
    ESP_LOGI(TAG, "sequencer_core initialized");
}

static bool synth_block_in_use(uint8_t base)
{
    for (uint8_t li = 0; li < s_num_layers; li++) {
        if (s_layers[li].type == SEQ_LAYER_MELODIC && s_layers[li].synth_id[0] == base) return true;
    }
    return false;
}

_Static_assert(SEQ_MEL_SYNTH_BASE + (SEQ_MAX_LAYERS - 1) * SEQ_MAX_TRACKS - 1 <= SEQ_LAST_SYNTH,
               "every layer above the drums has a synth block of its own");

static uint8_t claim_free_melodic_synth_block(void)
{
    uint8_t base = SEQ_MEL_SYNTH_BASE;
    while (synth_block_in_use(base)) base += SEQ_MAX_TRACKS;
    return base;
}

static void apply_new_melodic_layer_voicing(seq_layer_t *layer)
{
    layer->patch        = s_last_chosen_melodic_patch;
    layer->num_voices   = CONFIG_SEQ_MEL_VOICES;
    layer->gate_pct     = SEQ_MELODIC_GATE_DEFAULT_PCT;
    layer->layer_vp.eg0 = seq_default_melodic_eg0();
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        layer->track_patch[track]  = s_last_chosen_melodic_patch;
        layer->track_vp[track].eg0 = seq_default_melodic_eg0();
    }
}

static void set_default_drum_samples(seq_layer_t *layer)
{
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        layer->track_pcm_preset[track] = seq_drum_default_pcm_preset(track);
    }
}

static void set_track_source_note(uint8_t layer_idx, uint8_t track, uint8_t note)
{
    s_track_source_note[layer_idx][track]     = note;
    s_track_last_plain_note[layer_idx][track] = note;
}

static void expose_new_layer_to_tick(void)
{
    s_num_layers++;
}

uint8_t sequencer_core_add_layer(seq_layer_type_t type, uint8_t num_steps)
{
    seq_assert_on_layer_edit_task();
    if (s_num_layers >= SEQ_MAX_LAYERS) {
        ESP_LOGW(TAG, "sequencer_core_add_layer: max layers (%d) reached", SEQ_MAX_LAYERS);
        return SEQ_NO_LAYER;
    }
    uint8_t new_idx = s_num_layers;
    seq_layer_t *layer = &s_layers[new_idx];
    seq_layer_file_defaults(type, layer);
    layer->num_steps = (num_steps == SEQ_MAX_STEPS) ? SEQ_MAX_STEPS : SEQ_STEPS_DEFAULT;

    uint8_t synth_base = SEQ_DRUM_SYNTH_BASE;
    if (type == SEQ_LAYER_DRUM) {
        set_default_drum_samples(layer);
    } else {
        apply_new_melodic_layer_voicing(layer);
        synth_base = claim_free_melodic_synth_block();
    }
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        layer->synth_id[track] = (uint8_t)(synth_base + track);
        set_track_source_note(new_idx, track, layer->track_base_note[track]);
    }
    forget_lfo_bank_refs(new_idx);

    DIAG_HEAP_CHECK("add_layer: before configure_synth");
    seq_configure_layer_synths(new_idx);
    DIAG_HEAP_CHECK("add_layer: after configure_synth");
    expose_new_layer_to_tick();
    assert(s_layers[SEQ_DRUM_LAYER_IDX].type == SEQ_LAYER_DRUM);
    sequencer_core_trig_forget_all_history();
    ESP_LOGI(TAG, "add_layer[L%d]: type=%d synth0=%d patch=%d steps=%d",
             new_idx + 1, type, layer->synth_id[0], layer->patch, layer->num_steps);
    return new_idx;
}

static void cancel_schedules_keyed_by_layer_index(void)
{
    for (uint8_t li = 0; li < s_num_layers; li++) seq_clear_layer_schedule(li);
}

static void release_layer_synths(uint8_t layer_idx)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    for (uint8_t track = 0; track < layer->num_tracks; track++) {
        seq_free_synth(layer->synth_id[track]);
    }
    melodic_drop_layer_lfo_refs(layer_idx);
}

bool sequencer_core_delete_layer(uint8_t layer_idx)
{
    seq_assert_on_layer_edit_task();
    if (layer_idx >= s_num_layers) return false;
    if (layer_idx == SEQ_DRUM_LAYER_IDX) return false;
    if (s_layers[layer_idx].type == SEQ_LAYER_DRUM) return false;

    cancel_schedules_keyed_by_layer_index();
    release_layer_synths(layer_idx);

    seq_shut_out_layer_readers();
    remove_from_per_layer_tables(layer_idx);
    s_num_layers--;
    seq_let_in_layer_readers();
    sequencer_core_trig_forget_all_history();
    drum_cache_load_used_release_unused_presets();

    if (s_playing) {
        for (uint8_t li = 0; li < s_num_layers; li++) {
            seq_resync_layer(li);
        }
    }

    ESP_LOGI(TAG, "delete_layer[L%u]: %u layers remain", layer_idx + 1u, s_num_layers);
    return true;
}

static void copy_track_voice(uint8_t layer_idx, uint8_t to, uint8_t from)
{
    seq_layer_t *layer = &s_layers[layer_idx];
    layer->track_vp[to]       = layer->track_vp[from];
    layer->vp_source[to]      = layer->vp_source[from];
    layer->track_wt_frame[to] = layer->track_wt_frame[from];
    s_software_lfo_phase[layer_idx][to]       = s_software_lfo_phase[layer_idx][from];
    s_software_lfo_hz[layer_idx][to]          = s_software_lfo_hz[layer_idx][from];
    s_software_lfo_held_random[layer_idx][to] = s_software_lfo_held_random[layer_idx][from];
}

static void reset_track_playback(seq_layer_t *layer, uint8_t track)
{
    layer->loops_per_play[track] = SEQ_PLAY_UNSET;
    layer->mute[track]           = false;
    layer->solo[track]           = false;
    layer->follow[track]         = SEQ_FOLLOW_CHORD;
}

static void add_melodic_track(uint8_t layer_idx, uint8_t new_track, uint8_t top_track)
{
    seq_layer_t *layer = &s_layers[layer_idx];
    uint8_t note = MELODIC_DEFAULT_NOTE[new_track];
    set_track_note(layer, new_track, note);
    set_track_source_note(layer_idx, new_track, note);
    layer->track_patch[new_track] = (layer->patch_scope == SEQ_PATCH_SCOPE_TRACK)
                                ? layer->track_patch[top_track] : layer->patch;
    layer->track_unison[new_track] = layer->track_unison[top_track];
    copy_track_voice(layer_idx, new_track, top_track);
    copy_track_steps_except_notes(layer, new_track, top_track);
    reset_track_playback(layer, new_track);
}

static void add_drum_track(uint8_t layer_idx, uint8_t new_track, uint8_t top_track)
{
    seq_layer_t *layer = &s_layers[layer_idx];
    set_track_note(layer, new_track, layer->track_base_note[top_track]);
    s_track_source_note[layer_idx][new_track]     = s_track_source_note[layer_idx][top_track];
    s_track_last_plain_note[layer_idx][new_track] = s_track_last_plain_note[layer_idx][top_track];
    layer->track_patch[new_track] = layer->track_patch[top_track];
    layer->track_pcm_preset[new_track] = layer->track_pcm_preset[top_track];
    layer->track_pcm_mode[new_track]   = layer->track_pcm_mode[top_track];
    copy_track_voice(layer_idx, new_track, top_track);
    seq_layer_clear_track_steps_except_notes(layer, new_track);
    reset_track_playback(layer, new_track);
}

static void expose_tracks_to_tick(seq_layer_t *layer, uint8_t num_tracks)
{
    layer->num_tracks = num_tracks;
}

static void grow_layer(uint8_t layer_idx, uint8_t num_tracks)
{
    seq_layer_t *layer = &s_layers[layer_idx];
    uint8_t top_track = (uint8_t)(layer->num_tracks - 1);
    for (uint8_t new_track = layer->num_tracks; new_track < num_tracks; new_track++) {
        if (layer->type == SEQ_LAYER_DRUM) add_drum_track(layer_idx, new_track, top_track);
        else                               add_melodic_track(layer_idx, new_track, top_track);
        s_track_prev_step_passed[layer_idx][new_track] = false;
    }
    seq_clear_layer_schedule(layer_idx);
    seq_configure_layer_synths_up_to(layer_idx, num_tracks);
    expose_tracks_to_tick(layer, num_tracks);
    seq_resync_layer(layer_idx);
}

void seq_silence_and_free_track(uint8_t layer_idx, uint8_t track)
{
    const uint8_t synth_id = s_layers[layer_idx].synth_id[track];
    seq_clear_track_tags(layer_idx, track);
    sequencer_core_trig_cancel_track(layer_idx, track);
    seq_kill_synth_voices(synth_id);
    seq_free_synth(synth_id);
}

static void shrink_layer(uint8_t layer_idx, uint8_t num_tracks)
{
    seq_layer_t *layer = &s_layers[layer_idx];
    for (uint8_t track = num_tracks; track < layer->num_tracks; track++) {
        seq_silence_and_free_track(layer_idx, track);
        melodic_drop_track_lfo_refs(layer_idx, track);
    }
    layer->num_tracks = num_tracks;
    if (layer->type == SEQ_LAYER_DRUM) drum_cache_load_used_release_unused_presets();
}

bool sequencer_core_set_layer_tracks(uint8_t layer_idx, uint8_t num_tracks)
{
    seq_assert_on_layer_edit_task();
    if (layer_idx >= s_num_layers) return false;
    if (num_tracks < SEQ_TRACKS_DEFAULT || num_tracks > SEQ_MAX_TRACKS) return false;
    uint8_t old_num_tracks = s_layers[layer_idx].num_tracks;
    if (num_tracks == old_num_tracks) return true;

    if (num_tracks > old_num_tracks) grow_layer(layer_idx, num_tracks);
    else                             shrink_layer(layer_idx, num_tracks);
    ESP_LOGI(TAG, "L%u rows %u -> %u", layer_idx + 1u, old_num_tracks, num_tracks);
    return true;
}

uint8_t sequencer_core_get_layer_tracks(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return SEQ_TRACKS_DEFAULT;
    return s_layers[layer_idx].num_tracks;
}

uint8_t sequencer_core_get_num_layers(void)
{
    return s_num_layers;
}

seq_layer_type_t sequencer_core_get_layer_type(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return SEQ_LAYER_DRUM;
    return s_layers[layer_idx].type;
}
