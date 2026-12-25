#pragma once
#include <stdatomic.h>

#include "sequencer_core.h"
#include "custompatches/bass_presets.h"
#include "custompatches/fm_presets.h"
#include "custompatches/fm_voice.h"
#include "custompatches/additive_presets.h"
#include "custompatches/additive_voice.h"
#include "arp_core.h"
#include "amy.h"
#include "amy_helpers.h"
#include "sequencer.h"
#include "quantizer.h"
#include "seq_clamp.h"
#include "seq_defaults.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "diag_heap.h"
#include <string.h>
#include <math.h>
#include "freertos/semphr.h"
#include "amy_fx.h"
#include "patch_cycle.h"

#include "seq_core_config.h"

static const char * const TAG = "seq_core";

_Static_assert(SEQ_SWING_PCT_MAX < 100, "a swung step stays inside its own slot");
_Static_assert(SEQ_TICKS_PER_STEP <= SEQ_RATCHET_HIT_TICK_MASK + 1u,
               "a ratchet hit byte holds any tick of a step");
_Static_assert(SEQ_FILTER_NONE == FILTER_NONE && SEQ_FILTER_LPF == FILTER_LPF
               && SEQ_FILTER_BPF == FILTER_BPF && SEQ_FILTER_HPF == FILTER_HPF
               && SEQ_FILTER_LPF24 == FILTER_LPF24 && SEQ_FILTER_NOTCH == FILTER_NOTCH
               && SEQ_FILTER_PHASER == FILTER_PHASER, "filter types go to AMY unconverted");
_Static_assert(SEQ_DIST_STAGE_CLIP == DIST_CLIP && SEQ_DIST_STAGE_FOLD == DIST_FOLD
               && SEQ_DIST_STAGE_CRUSH == DIST_CRUSH, "distortion stages go to AMY unconverted");
_Static_assert(SEQ_ENV_TYPE_NORMAL == ENVELOPE_NORMAL, "envelope types go to AMY unconverted");

#define SEQ_ONE_SHOT      0u
#define SEQ_MIDI_NOTE_MAX 127
#define SEQ_MIDI_NOTE_C4  60

static inline uint32_t seq_layer_loop_ticks(const seq_layer_t *layer)
{
    return (uint32_t)layer->num_steps * SEQ_TICKS_PER_STEP;
}

static inline uint8_t seq_playhead_step(const seq_layer_t *layer, uint32_t ticks)
{
    uint32_t loop_ticks = seq_layer_loop_ticks(layer);
    if (loop_ticks == 0) return 0;
    return (uint8_t)(sequencer_core_loop_pos(ticks, loop_ticks) / SEQ_TICKS_PER_STEP);
}

#define SEQ_STEP_IS_OFFBEAT(step) (((step) & 1u) != 0u)

static inline uint32_t seq_step_swing_ticks(const seq_layer_t *layer, uint8_t step)
{
    if (!SEQ_STEP_IS_OFFBEAT(step) || layer->swing_pct == 0) return 0;
    return SEQ_SWING_TICKS(layer->swing_pct);
}

static inline uint32_t seq_track_loops_per_play(const seq_layer_t *layer, uint8_t track)
{
    return (layer->loops_per_play[track] >= SEQ_PLAY_1_IN_2)
         ? (uint32_t)layer->loops_per_play[track] : 1u;
}

uint32_t seq_step_hold_ticks(const seq_layer_t *layer, uint8_t track, uint8_t step);

typedef enum {
    SEQ_DRUM_ROLE_KICK,
    SEQ_DRUM_ROLE_SNARE,
    SEQ_DRUM_ROLE_HAT,
    SEQ_DRUM_ROLE_PERCUSSION,
    SEQ_DRUM_ROLE_COUNT,
} seq_drum_role_t;
_Static_assert(SEQ_DRUM_ROLE_COUNT == SEQ_TRACKS_DEFAULT, "one drum role per default track");

static inline seq_drum_role_t seq_track_drum_role(uint8_t track)
{
    return (track < SEQ_DRUM_ROLE_COUNT) ? (seq_drum_role_t)track : SEQ_DRUM_ROLE_PERCUSSION;
}

typedef struct {
    seq_prog_entry_t entries[PROG_GEN_MAX_ENTRIES];
    uint8_t          count;
    uint8_t          current;
    uint32_t         entry_start_bar;
    bool             enabled;
    bool             apply_at_bar;
} chord_progression_t;

extern seq_layer_t   *s_layers;
extern uint8_t        s_num_layers;
extern bool           s_playing;

static inline bool seq_track_exists(uint8_t layer_idx, uint8_t track)
{
    return layer_idx < s_num_layers && track < SEQ_MAX_TRACKS;
}

extern _Atomic uint32_t s_event_block_tick;
extern _Atomic bool     s_event_block_set;

static inline bool seq_event_is_blocked(uint32_t fire_tick)
{
    if (!atomic_load_explicit(&s_event_block_set, memory_order_acquire)) return false;
    uint32_t first_blocked_tick = atomic_load_explicit(&s_event_block_tick, memory_order_relaxed);
    return (int32_t)(fire_tick - first_blocked_tick) >= 0;
}

extern uint16_t       s_last_chosen_melodic_patch;
bool seq_layer_reader_enter(void);
void seq_layer_reader_leave(void);
void seq_shut_out_layer_readers(void);
void seq_let_in_layer_readers(void);
extern bool           s_preroll_is_silent;

extern uint8_t        s_last_playhead_step[SEQ_MAX_LAYERS];
extern uint8_t        s_track_source_note[][SEQ_MAX_TRACKS];
extern uint32_t       s_first_bar_tick;
extern uint8_t        s_track_last_plain_note[][SEQ_MAX_TRACKS];
extern uint8_t        s_built_voice_count[][SEQ_MAX_TRACKS];

extern seq_drum_engine_t s_drum_engine;

/* SYNTH_FLAGS_IGNORE_NOTE_OFFS is no substitute: AMY then drops the stop, mute and solo kills too. */
static inline bool seq_note_off_cuts_sample(const seq_layer_t *layer)
{
    return layer->type == SEQ_LAYER_DRUM && s_drum_engine == SEQ_DRUM_PCM;
}

extern uint16_t          s_bpm;
extern quantizer_state_t s_quantizer;

extern float          s_software_lfo_phase[][SEQ_MAX_TRACKS];
extern float          s_software_lfo_hz[][SEQ_MAX_TRACKS];
extern float          s_software_lfo_held_random[][SEQ_MAX_TRACKS];
#if CONFIG_SEQ_LFO_SHARED
extern uint8_t        s_held_lfo1_synth[][SEQ_MAX_TRACKS];
extern uint8_t        s_held_lfo2_synth[][SEQ_MAX_TRACKS];
#endif

extern chord_progression_t s_prog;
extern volatile bool       s_chord_apply_requested;
extern volatile bool       s_chord_apply_skips_bar_wait;

extern bool           s_track_prev_step_passed[][SEQ_MAX_TRACKS];

void     seq_emit_step_leaving_previous_note_off(uint8_t layer_idx, uint8_t track, uint8_t step);
void     seq_emit_track(uint8_t layer_idx, uint8_t track);
void     seq_emit_clear_tag(uint32_t tag);
void     seq_resync_layer(uint8_t layer_idx);
void     seq_clear_layer_step_tags(uint8_t layer_idx);
void     seq_clear_layer_schedule(uint8_t layer_idx);
void     seq_clear_track_tags(uint8_t layer_idx, uint8_t track);
void     seq_silence_and_free_track(uint8_t layer_idx, uint8_t track);
void     seq_refresh_melodic_layers(void);
void     sequencer_core_kill_sequenced_voices(void);
uint32_t seq_bars_elapsed(void);
uint32_t seq_bars_elapsed_ahead(uint32_t ahead_ticks);

void seq_progression_init(void);

int     seq_track_transpose_semitones(const seq_layer_t *layer, uint8_t track, uint8_t root);
uint8_t seq_track_fire_notes(const seq_layer_t *layer, uint8_t track,
                             uint8_t stored_note, uint8_t out[SEQ_CHORD_MAX_NOTES]);
uint8_t seq_track_fire_notes_for_root(const seq_layer_t *layer, uint8_t track,
                                      uint8_t stored_note, uint8_t root,
                                      uint8_t out[SEQ_CHORD_MAX_NOTES]);

void      seq_layer_clear_track_steps_except_notes(seq_layer_t *layer, uint8_t track);
void      seq_configure_layer_synths(uint8_t layer_idx);
void      seq_configure_layer_synths_up_to(uint8_t layer_idx, uint8_t num_tracks);
uint8_t   seq_drum_default_note(uint8_t track);
uint16_t  seq_drum_default_patch(uint8_t track);
uint16_t  seq_drum_default_pcm_preset(uint8_t track);
void      seq_kill_synth_voices(uint8_t synth_id);
void      seq_free_synth(uint8_t synth_id);
bool      seq_layer_needs_voice_rebuild(uint8_t layer_idx);
void      seq_rebuild_layer(uint8_t layer_idx);
void      sequencer_core_push_melodic_portamento(uint8_t layer_idx);
seq_env_t *seq_track_eg0(uint8_t layer_idx, uint8_t track);
seq_env_t *seq_track_eg1(uint8_t layer_idx, uint8_t track);
voice_params_t *seq_track_active_vp(uint8_t layer_idx, uint8_t track);

static inline bool seq_track_overrides_patch_eg_depths(uint8_t layer_idx, uint8_t track)
{
    return s_layers[layer_idx].type == SEQ_LAYER_DRUM ||
           seq_track_active_vp(layer_idx, track)->filter_authored;
}

bool seq_track_voice_layout(uint8_t layer_idx, uint8_t track,
                            seq_voice_layout_t *out);
uint8_t seq_track_unison_copies(uint8_t layer_idx, uint8_t track);

void sequencer_push_track_eg0(uint8_t layer_idx, uint8_t track);
void sequencer_push_track_eg1(uint8_t layer_idx, uint8_t track);
void seq_track_apply_eg1(uint8_t layer_idx, uint8_t track, const seq_env_t *env);

void sequencer_push_track_filter(uint8_t layer_idx, uint8_t track);
void seq_track_apply_filter(uint8_t layer_idx, uint8_t track, const seq_filter_t *filter);
void sequencer_commit_track_filter(uint8_t layer_idx, uint8_t track);

uint8_t seq_track_unison_head_osc_mask(uint8_t layer_idx, uint8_t track);
void seq_event_set_eg_depths(amy_event *event, const seq_filter_t *filter, bool override_patch);
void seq_push_dist_eg_depths_to_osc0(uint8_t synth, const seq_filter_t *filter,
                                     bool override_patch);
void seq_push_tracks_sharing_vp(uint8_t layer_idx, uint8_t track,
                                void (*push)(uint8_t layer_idx, uint8_t track));
const char *seq_vp_source_name(uint8_t layer_idx, uint8_t track);

float seq_step_wavetable_duty(const seq_layer_t *layer, uint8_t track, uint8_t step);

void sequencer_push_track_dist(uint8_t layer_idx, uint8_t track);
void seq_track_apply_dist(uint8_t layer_idx, uint8_t track, const seq_dist_t *dist);

void sequencer_configure_melodic_lfo(uint8_t layer_idx, uint8_t num_tracks);
void melodic_retune_software_lfos(void);
void melodic_retune_own_osc_lfos(void);
void melodic_drop_layer_lfo_refs(uint8_t layer_idx);
void melodic_drop_track_lfo_refs(uint8_t layer_idx, uint8_t track);
void melodic_preview_publish_filter(uint8_t layer_idx, uint8_t track, const seq_filter_t *filter);
void melodic_apply_lfo1(uint8_t layer_idx, uint8_t track,
                        const seq_lfo_t *lfo);
enum { LFO1_IDX, LFO2_IDX };
seq_lfo_t melodic_effective_lfo(uint8_t layer_idx, uint8_t track,
                                uint8_t lfo_idx);
bool melodic_lfo2_replaces_patch_lfo(uint8_t layer_idx, uint8_t track);
void melodic_reapply_lfo1_track(uint8_t layer_idx, uint8_t track);
void melodic_reapply_lfo2_track(uint8_t layer_idx, uint8_t track);
void melodic_disconnect_lfo2_track(uint8_t layer_idx, uint8_t track);

void sequencer_push_tempo(uint16_t bpm);

bool sequencer_core_progression_chord_due_by(uint32_t fire_tick, uint8_t *root,
                                             chord_type_t *chord_type);

float seq_step_velocity(const seq_layer_t *layer, uint8_t track, uint8_t step);

static inline float seq_track_amp_trim(const seq_layer_t *layer, uint8_t track)
{
    return layer->track_vp[track].amp_trim;
}

static inline float seq_trimmed_step_velocity(const seq_layer_t *layer, uint8_t track, uint8_t step)
{
    float velocity = seq_step_velocity(layer, track, step) * seq_track_amp_trim(layer, track);
    velocity += (float)layer->step_velocity_adj[track][step] * 0.01f;
    return SEQ_CLAMP_F32(velocity, 0.0f, 1.0f);
}

bool seq_track_audible(const seq_layer_t *layer, uint8_t track);

uint8_t seq_clamp_layer_note(const seq_layer_t *layer, uint8_t note);
uint8_t seq_resolve_track_note_for_chord(const seq_layer_t *layer,
                                         uint8_t source_note, uint8_t root,
                                         chord_type_t chord_type);
uint8_t seq_resolve_scale_note(const seq_layer_t *layer, uint8_t note);
void seq_resolve_layer_notes_off_render_task(uint8_t layer_idx, uint8_t root,
                                             chord_type_t type, uint8_t out_notes[SEQ_MAX_TRACKS]);

bool sequencer_core_step_needs_one_shots(const seq_layer_t *layer, uint8_t track, uint8_t step);
void sequencer_core_trig_forget_layer_history(uint8_t layer_idx);
void sequencer_core_trig_cancel_layer(uint8_t layer_idx);
void sequencer_core_trig_forget_all_history(void);
void sequencer_core_trig_cancel_track_chord_tones(uint8_t layer_idx, uint8_t track);
void sequencer_core_trig_cancel_track(uint8_t layer_idx, uint8_t track);
void trig_fire_step_on_pump_task(uint8_t layer_idx, const seq_layer_t *layer,
                                 uint8_t track, uint8_t step, uint32_t grid_tick);

void sequencer_core_trig_pump_init(void);
void sequencer_core_trig_enqueue(uint8_t layer_idx, uint8_t track, uint8_t step,
                                 uint32_t grid_tick);
