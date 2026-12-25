#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"
#include "seq_model.h"
#include "chord_types.h"
#include "seq_chords.h"
#include "prog_gen.h"
#include "quantizer.h"
#include "custompatches/fm_voice.h"
#include "custompatches/wavetable_bank.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Patch numbers are saved in project files: append new ranges, never renumber. */
#define SEQ_PATCH_DX7_BASE    128
#define SEQ_PATCH_DX7_MAX     255

#define SEQ_PATCH_WAVE_BASE   257
#define SEQ_PATCH_SINE        257
#define SEQ_PATCH_SAW_DOWN    258
#define SEQ_PATCH_SAW_UP      259
#define SEQ_PATCH_PULSE       260
#define SEQ_PATCH_TRIANGLE    261
#define SEQ_PATCH_NOISE       262
#define SEQ_PATCH_KS          263
#define SEQ_PATCH_WAVE_MAX    263

#define SEQ_PATCH_BASS_BASE   264
#define SEQ_PATCH_BASS_1      264
#define SEQ_PATCH_BASS_2      265
#define SEQ_PATCH_BASS_3      266
#define SEQ_PATCH_BASS_MAX    266

#define SEQ_PATCH_WAVETABLE_AMY_BASE  267
#define SEQ_PATCH_WAVETABLE_0         267
#define SEQ_PATCH_WAVETABLE_1         268
#define SEQ_PATCH_WAVETABLE_2         269
#define SEQ_PATCH_WAVETABLE_3         270
#define SEQ_PATCH_WAVETABLE_4         271
#define SEQ_PATCH_WAVETABLE_AMY_MAX   271

#define SEQ_PATCH_FM_BASE     272
#define SEQ_PATCH_FM_BASS     272
#define SEQ_PATCH_FM_EPIANO   273
#define SEQ_PATCH_FM_BELL     274
#define SEQ_PATCH_FM_LEAD     275
#define SEQ_PATCH_FM_CUSTOM   276
#define SEQ_PATCH_FM_MAX      276

#define SEQ_PATCH_ADDITIVE_BASE    277
#define SEQ_PATCH_ADDITIVE_ORGAN   277
#define SEQ_PATCH_ADDITIVE_BELL    278
#define SEQ_PATCH_ADDITIVE_CUSTOM  279
#define SEQ_PATCH_ADDITIVE_MAX     279

#define SEQ_PATCH_WAVETABLE_APP_BASE  280
#define SEQ_PATCH_WAVETABLE_APP_SLOTS 8
#define SEQ_PATCH_WAVETABLE_APP_MAX   (SEQ_PATCH_WAVETABLE_APP_BASE + SEQ_PATCH_WAVETABLE_APP_SLOTS - 1)

#define SEQ_PATCH_WAVETABLE_CUSTOM    288

#define SEQ_PATCH_MAX SEQ_PATCH_WAVETABLE_CUSTOM

static inline bool sequencer_core_is_juno_patch(uint16_t patch)
{
    return patch < SEQ_PATCH_DX7_BASE;
}

static inline bool sequencer_core_is_bass_patch(uint16_t patch)
{
    return patch >= SEQ_PATCH_BASS_BASE && patch <= SEQ_PATCH_BASS_MAX;
}

static inline bool sequencer_core_is_fm_patch(uint16_t patch)
{
    return patch >= SEQ_PATCH_FM_BASE && patch <= SEQ_PATCH_FM_MAX;
}

static inline bool sequencer_core_is_additive_patch(uint16_t patch)
{
    return patch >= SEQ_PATCH_ADDITIVE_BASE && patch <= SEQ_PATCH_ADDITIVE_MAX;
}

static inline bool sequencer_core_is_wavetable_patch(uint16_t patch)
{
    return (patch >= SEQ_PATCH_WAVETABLE_AMY_BASE && patch <= SEQ_PATCH_WAVETABLE_AMY_MAX)
        || (patch >= SEQ_PATCH_WAVETABLE_APP_BASE && patch <= SEQ_PATCH_WAVETABLE_APP_MAX)
        || patch == SEQ_PATCH_WAVETABLE_CUSTOM;
}

#define SEQ_PATCH_IS_CYCLED_WITH_WAVES(patch) \
    (((patch) >= SEQ_PATCH_WAVE_BASE && (patch) <= SEQ_PATCH_WAVETABLE_AMY_MAX) || \
     ((patch) >= SEQ_PATCH_WAVETABLE_APP_BASE && (patch) <= SEQ_PATCH_WAVETABLE_CUSTOM))
_Static_assert(SEQ_PATCH_WAVETABLE_AMY_BASE == SEQ_PATCH_BASS_MAX + 1 &&
               SEQ_PATCH_WAVETABLE_CUSTOM == SEQ_PATCH_WAVETABLE_APP_MAX + 1,
               "the wave group is two unbroken ranges");

static inline bool sequencer_core_is_wave_patch(uint16_t patch)
{
    if (patch >= SEQ_PATCH_WAVE_BASE && patch <= SEQ_PATCH_WAVE_MAX) return true;
#if CONFIG_AMY_WAVETABLE
    if (sequencer_core_is_wavetable_patch(patch)) return true;
#endif
    return false;
}

static inline bool sequencer_core_patch_unavailable(uint16_t patch)
{
#if CONFIG_AMY_WAVETABLE
    bool is_empty_app_slot = patch >= SEQ_PATCH_WAVETABLE_APP_BASE &&
                             patch <= SEQ_PATCH_WAVETABLE_APP_MAX &&
                             patch - SEQ_PATCH_WAVETABLE_APP_BASE >= wavetable_bank_count();
    if (is_empty_app_slot) return true;
#else
    if (sequencer_core_is_wavetable_patch(patch)) return true;
#endif
#if !CONFIG_SYNTH_CUSTOM_FM
    if (sequencer_core_is_fm_patch(patch)) return true;
#endif
#if !CONFIG_SYNTH_ADDITIVE
    if (sequencer_core_is_additive_patch(patch)) return true;
#endif
#if !CONFIG_SYNTH_CUSTOM_WT
    if (patch == SEQ_PATCH_WAVETABLE_CUSTOM) return true;
#endif
    return false;
}

#define SEQ_WAVE_AUDIBLE_OSC_MASK 0x01u
#define SEQ_BASS_AUDIBLE_OSC_MASK 0x03u

static inline bool sequencer_core_has_voice_layout(uint16_t patch,
                                                   uint8_t *audible_osc_mask)
{
    if (sequencer_core_is_wave_patch(patch)) {
        if (audible_osc_mask) *audible_osc_mask = SEQ_WAVE_AUDIBLE_OSC_MASK;
        return true;
    }
    if (sequencer_core_is_bass_patch(patch)) {
        if (audible_osc_mask) *audible_osc_mask = SEQ_BASS_AUDIBLE_OSC_MASK;
        return true;
    }
    return false;
}

#if !CONFIG_SEQ_LFO_SHARED
#define SEQ_WAVE_LFO_CARRIER_OSC 1u
#define SEQ_BASS_LFO_CARRIER_OSC 2u

static inline bool sequencer_core_has_native_lfo_carrier(uint16_t patch,
                                                         uint8_t *lfo_carrier_osc)
{
    if (!sequencer_core_has_voice_layout(patch, NULL)) return false;
    if (lfo_carrier_osc) {
        *lfo_carrier_osc = sequencer_core_is_bass_patch(patch) ? SEQ_BASS_LFO_CARRIER_OSC
                                                               : SEQ_WAVE_LFO_CARRIER_OSC;
    }
    return true;
}
#endif

#define SEQ_DEFAULT_BPM 108

#define SEQ_LOOP_POS_OF_STEP_0 1

#define SEQ_LFO_SW_UPDATE_HZ             20.0f
#define SEQ_LFO_SW_MIN_UPDATES_PER_CYCLE 4.0f
#define SEQ_LFO_SW_MAX_HZ                (SEQ_LFO_SW_UPDATE_HZ / SEQ_LFO_SW_MIN_UPDATES_PER_CYCLE)

float lfo_rate_to_capped_hz(note_div_t rate, uint16_t bpm);

static inline float lfo_rate_to_software_hz(note_div_t rate, uint16_t bpm)
{
    float hz = lfo_rate_to_capped_hz(rate, bpm);
    return (hz > SEQ_LFO_SW_MAX_HZ) ? SEQ_LFO_SW_MAX_HZ : hz;
}

float lfo_random_bipolar(void);
void  lfo_push_target_neutral(uint8_t synth_id, lfo_target_t target);

void sequencer_core_init(void);
void sequencer_core_set_playing(bool playing);
bool sequencer_core_get_playing(void);

void sequencer_core_set_silent_preroll(bool silent_preroll);
bool sequencer_core_get_silent_preroll(void);
bool sequencer_core_in_silent_preroll(void);

typedef void (*seq_transport_change_cb_t)(bool playing);
void sequencer_core_set_transport_change_cb(seq_transport_change_cb_t cb);

#define SEQ_TICK_NOW 0u
uint32_t sequencer_core_next_bar_tick(void);
uint32_t sequencer_core_next_period_tick(uint32_t period_ticks);

uint32_t sequencer_core_tick_to_amy_ms(uint32_t tick);

uint32_t sequencer_core_first_bar_tick(void);
int32_t sequencer_core_ticks_since_first_bar(void);
uint32_t sequencer_core_loop_pos(uint32_t tick, uint32_t period_ticks);

void sequencer_core_block_events_from(uint32_t first_blocked_tick);
void sequencer_core_unblock_events(void);
void sequencer_core_kill_sequenced_voices_enqueue(void);

void sequencer_core_mute_all_tracks(void);
void sequencer_core_get_mute_masks(uint8_t muted_tracks_by_layer[SEQ_MAX_LAYERS]);
void sequencer_core_set_mute_masks(const uint8_t muted_tracks_by_layer[SEQ_MAX_LAYERS]);

uint8_t sequencer_core_pattern_period_bars(void);

void sequencer_core_set_bpm(uint16_t bpm);
uint16_t sequencer_core_get_bpm(void);

#define SEQ_QUANTIZER_ENABLED_IF_NOT_IN_FILE   false
#define SEQ_QUANTIZER_ROOT_NOTE_IF_NOT_IN_FILE 60
#define SEQ_QUANTIZER_SCALE_IF_NOT_IN_FILE     QUANTIZER_SCALE_DORIAN

void sequencer_core_set_quantizer_enabled(bool enabled);
void sequencer_core_set_quantizer_root_note(uint8_t root_note);
void sequencer_core_set_quantizer_scale(uint8_t scale_index);
bool sequencer_core_get_quantizer_enabled(void);
uint8_t sequencer_core_get_quantizer_root_note(void);
uint8_t sequencer_core_get_quantizer_scale(void);

void     sequencer_core_set_layer_patch(uint8_t layer_idx, uint16_t patch_number);
uint16_t sequencer_core_get_layer_patch(uint8_t layer_idx);
void     sequencer_core_set_melodic_track_patch(uint8_t layer_idx, uint8_t track,
                                                uint16_t patch_number);
uint16_t sequencer_core_get_melodic_track_patch(uint8_t layer_idx, uint8_t track);
void     sequencer_core_set_patch_scope(uint8_t layer_idx, seq_patch_scope_t scope);
seq_patch_scope_t sequencer_core_get_patch_scope(uint8_t layer_idx);

void sequencer_core_fm_voice_changed(fm_push_scope_t fm_push_scope);

#define SEQ_FM_ALGO_NONE   (-1)
#define SEQ_FM_ALGO_CUSTOM 0xFE

int sequencer_core_cycle_layer_fm_algo(uint8_t layer_idx, int dir);

void sequencer_core_additive_voice_changed(void);

void     sequencer_core_set_drum_patch(uint8_t layer_idx, uint8_t track,
                                       uint16_t patch_number);
uint16_t sequencer_core_get_drum_patch(uint8_t layer_idx, uint8_t track);
uint16_t sequencer_core_cycle_drum_patch(uint8_t layer_idx, uint8_t track,
                                         int dir);

#define SEQ_DRUM_ENGINE_DEFAULT SEQ_DRUM_PCM

void              sequencer_core_set_drum_engine(seq_drum_engine_t engine);
seq_drum_engine_t sequencer_core_get_drum_engine(void);

void sequencer_core_dump_state(void);

void     sequencer_core_set_drum_pcm_preset(uint8_t layer_idx, uint8_t track,
                                            uint16_t preset_number);
uint16_t sequencer_core_get_drum_pcm_preset(uint8_t layer_idx, uint8_t track);

void    sequencer_core_set_drum_pcm_mode(uint8_t layer_idx, uint8_t track,
                                         uint8_t amy_pcm_mode);
uint8_t sequencer_core_get_drum_pcm_mode(uint8_t layer_idx, uint8_t track);

void    sequencer_core_set_track_wt_frame(uint8_t layer_idx, uint8_t track, uint8_t frame);
void    sequencer_core_set_layer_wt_frame(uint8_t layer_idx, uint8_t frame);
uint8_t sequencer_core_get_track_wt_frame(uint8_t layer_idx, uint8_t track);

voice_unison_t sequencer_core_get_track_unison(uint8_t layer_idx, uint8_t track);
void           sequencer_core_set_track_unison(uint8_t layer_idx, uint8_t track,
                                               const voice_unison_t *unison);
void           sequencer_core_set_layer_unison(uint8_t layer_idx,
                                               const voice_unison_t *unison);
uint8_t        sequencer_core_track_unison_max(uint8_t layer_idx, uint8_t track);

uint8_t sequencer_core_unison_copies_for(uint16_t patch, uint8_t wanted_copies,
                                         uint8_t num_voices, bool stereo);
uint8_t sequencer_core_unison_max_for(uint16_t patch, uint8_t num_voices, bool stereo);

typedef struct {
#if !CONFIG_SEQ_LFO_SHARED
    uint8_t lfo_carrier_osc;
#endif
    uint8_t audible_osc_mask;
    uint8_t filter_amp_osc_mask;
    uint8_t unison_head_osc_mask;
} seq_voice_layout_t;

bool sequencer_core_voice_layout(uint16_t patch, uint8_t unison_copies, bool stereo,
                                 seq_voice_layout_t *out);

void    sequencer_core_set_ks_voices(uint8_t voices_per_track);
uint8_t sequencer_core_get_ks_voices(void);

uint16_t sequencer_core_cycle_drum_pcm_preset(uint8_t layer_idx, uint8_t track,
                                              int dir);

uint8_t     sequencer_core_drum_source_count(void);
const char *sequencer_core_drum_source_name(uint8_t idx);
uint8_t     sequencer_core_get_drum_source(void);
void        sequencer_core_set_drum_source(uint8_t idx);
uint8_t     sequencer_core_get_drum_bank(void);
void        sequencer_core_restore_drum_bank(uint8_t bank);

typedef enum {
    SEQ_VP_GROUP_EG0 = 0,
    SEQ_VP_GROUP_EG1,
    SEQ_VP_GROUP_FILTER,
    SEQ_VP_GROUP_LFO,
    SEQ_VP_GROUP_LFO2,
    SEQ_VP_GROUP_DIST,
} seq_vp_group_t;

seq_vp_src_t sequencer_core_get_melodic_vp_source(uint8_t layer_idx, uint8_t track);
bool         sequencer_core_set_melodic_vp_source(uint8_t layer_idx, uint8_t track,
                                                  seq_vp_src_t src);
uint8_t sequencer_core_tracks_sharing_vp(uint8_t layer_idx, uint8_t track,
                                         uint8_t tracks_on_same_block[SEQ_MAX_TRACKS]);
bool sequencer_core_melodic_group_authored(uint8_t layer_idx, uint8_t track,
                                           seq_vp_group_t group);
void sequencer_core_release_melodic_group(uint8_t layer_idx, uint8_t track,
                                          seq_vp_group_t group);

bool sequencer_core_get_melodic_eg0(uint8_t layer_idx, uint8_t track,
                                    seq_env_t *out);
void sequencer_core_set_melodic_eg0(uint8_t layer_idx, uint8_t track,
                                    const seq_env_t *env);

bool sequencer_core_get_melodic_eg1(uint8_t layer_idx, uint8_t track,
                                    seq_env_t *out);
void sequencer_core_set_melodic_eg1(uint8_t layer_idx, uint8_t track,
                                    const seq_env_t *env);

float sequencer_core_get_melodic_amp_trim(uint8_t layer_idx, uint8_t track);
void  sequencer_core_set_melodic_amp_trim(uint8_t layer_idx, uint8_t track,
                                          float amp_trim);

bool sequencer_core_get_melodic_filter(uint8_t layer_idx, uint8_t track,
                                       seq_filter_t *out);
void sequencer_core_set_melodic_filter(uint8_t layer_idx, uint8_t track,
                                       const seq_filter_t *filter);

bool sequencer_core_get_melodic_dist(uint8_t layer_idx, uint8_t track,
                                     seq_dist_t *out);
void sequencer_core_set_melodic_dist(uint8_t layer_idx, uint8_t track,
                                     const seq_dist_t *dist);
void sequencer_core_preview_melodic_dist(uint8_t layer_idx, uint8_t track,
                                         const seq_dist_t *dist);
void sequencer_core_reapply_melodic_dist(uint8_t layer_idx, uint8_t track);

void sequencer_core_push_filter(uint8_t synth, const seq_filter_t *filter, bool is_ks);

float sequencer_core_filter_hz_at_zero_note(const seq_filter_t *filter);
void sequencer_core_filter_seed_default(seq_filter_t *filter);

void sequencer_core_preview_melodic_eg0(uint8_t layer_idx, uint8_t track,
                                        const seq_env_t *env);
void sequencer_core_preview_melodic_eg1(uint8_t layer_idx, uint8_t track,
                                        const seq_env_t *env);
void sequencer_core_preview_melodic_filter(uint8_t layer_idx, uint8_t track,
                                           const seq_filter_t *filter);
bool sequencer_core_melodic_eg_authored(uint8_t layer_idx, uint8_t track,
                                        uint8_t eg_index);
bool sequencer_core_melodic_filter_authored(uint8_t layer_idx, uint8_t track);
void sequencer_core_reload_layer_synth(uint8_t layer_idx);

void sequencer_core_set_melodic_lfo1(uint8_t layer_idx, uint8_t track,
                                     const seq_lfo_t *lfo);
bool sequencer_core_get_melodic_lfo1(uint8_t layer_idx, uint8_t track,
                                     seq_lfo_t *out);
void sequencer_core_software_lfo_service(void);
bool sequencer_core_track_lfo1_on_shared_synth(uint8_t layer_idx, uint8_t track);

void sequencer_core_set_melodic_lfo2(uint8_t layer_idx, uint8_t track,
                                     const seq_lfo_t *lfo, bool authored);
bool sequencer_core_get_melodic_lfo2(uint8_t layer_idx, uint8_t track,
                                     seq_lfo_t *out);
void sequencer_core_preview_melodic_lfo2(uint8_t layer_idx, uint8_t track,
                                         const seq_lfo_t *lfo);
void sequencer_core_reapply_melodic_lfo2(uint8_t layer_idx, uint8_t track);
bool sequencer_core_track_lfo2_on_shared_synth(uint8_t layer_idx, uint8_t track);

#if CONFIG_SEQ_OOM_RESYNC
void sequencer_core_oom_service(void);
#endif

void sequencer_core_preview_melodic_lfo1(uint8_t layer_idx, uint8_t track,
                                         const seq_lfo_t *lfo);
void sequencer_core_reapply_melodic_lfo1(uint8_t layer_idx, uint8_t track);

/* Committing does not end a preview: call this on commit and on cancel. */
void sequencer_core_end_melodic_preview(void);

uint8_t sequencer_core_get_current_step(uint8_t layer_idx);

void sequencer_core_set_layer_edit_task(TaskHandle_t layer_edit_task);
void seq_assert_on_layer_edit_task(void);

void seq_layer_file_defaults(seq_layer_type_t type, seq_layer_t *layer);

#define SEQ_NO_LAYER 0xFFu

uint8_t          sequencer_core_add_layer(seq_layer_type_t type, uint8_t num_steps);
bool             sequencer_core_delete_layer(uint8_t layer_idx);
bool             sequencer_core_set_layer_tracks(uint8_t layer_idx, uint8_t num_tracks);
uint8_t          sequencer_core_get_layer_tracks(uint8_t layer_idx);
uint8_t          sequencer_core_get_num_layers(void);
seq_layer_type_t sequencer_core_get_layer_type(uint8_t layer_idx);

bool sequencer_core_export_layer(uint8_t layer_idx, seq_layer_t *out);
bool sequencer_core_export_layer_with_source_notes(uint8_t layer_idx, seq_layer_t *out);
bool sequencer_core_import_layer(uint8_t layer_idx, const seq_layer_t *src);

bool    sequencer_core_set_layer_steps(uint8_t layer_idx, uint8_t num_steps);
void    sequencer_core_set_step(uint8_t layer_idx, uint8_t track,
                                uint8_t step, bool state);
void    sequencer_core_clear_track_pattern(uint8_t layer_idx, uint8_t track);
void    sequencer_core_set_track_midi_note(uint8_t layer_idx, uint8_t track,
                                           uint8_t midi_note);
uint8_t sequencer_core_get_track_resolved_note(uint8_t layer_idx, uint8_t track);
uint8_t sequencer_core_get_track_source_note(uint8_t layer_idx, uint8_t track);

void sequencer_core_chord_slot_changed(uint8_t chord_slot);
void sequencer_core_audition_chord(uint8_t layer_idx, uint8_t track,
                                   const seq_chord_t *chord);

void    sequencer_core_set_step_pitch_ofs(uint8_t layer_idx, uint8_t track,
                                          uint8_t step, int8_t semitones);
int8_t  sequencer_core_get_step_pitch_ofs(uint8_t layer_idx, uint8_t track,
                                          uint8_t step);
void    sequencer_core_set_step_velocity_adj(uint8_t layer_idx, uint8_t track,
                                             uint8_t step, int8_t percentage_points);
int8_t  sequencer_core_get_step_velocity_adj(uint8_t layer_idx, uint8_t track,
                                             uint8_t step);
void    sequencer_core_set_step_nudge(uint8_t layer_idx, uint8_t track,
                                      uint8_t step, int8_t ticks);
int8_t  sequencer_core_get_step_nudge(uint8_t layer_idx, uint8_t track,
                                      uint8_t step);
void    sequencer_core_set_step_wt_frame(uint8_t layer_idx, uint8_t track,
                                         uint8_t step, uint8_t frame);
uint8_t sequencer_core_get_step_wt_frame(uint8_t layer_idx, uint8_t track,
                                         uint8_t step);
void    sequencer_core_set_step_ratchet_taper(uint8_t layer_idx, uint8_t track,
                                              uint8_t step, int8_t taper_pct_per_hit);
int8_t  sequencer_core_get_step_ratchet_taper(uint8_t layer_idx, uint8_t track,
                                              uint8_t step);
void    sequencer_core_set_step_prob(uint8_t layer_idx, uint8_t track,
                                     uint8_t step, uint8_t prob_pct);
uint8_t sequencer_core_get_step_prob(uint8_t layer_idx, uint8_t track,
                                     uint8_t step);
uint8_t sequencer_core_get_step_ratchet(uint8_t layer_idx, uint8_t track,
                                        uint8_t step);
bool    sequencer_core_ratchet_hits_valid(const seq_ratchet_hit_t *hits, uint8_t hit_count);
bool    sequencer_core_set_step_ratchet_hits(uint8_t layer_idx, uint8_t track,
                                             uint8_t step, const seq_ratchet_hit_t *hits,
                                             uint8_t hit_count);
uint8_t sequencer_core_get_step_ratchet_hits(uint8_t layer_idx, uint8_t track,
                                             uint8_t step,
                                             seq_ratchet_hit_t out[SEQ_MAX_RATCHET]);
uint8_t sequencer_core_get_step_ratchet_playable(uint8_t layer_idx, uint8_t track,
                                                 uint8_t step);
void    sequencer_core_set_step_every_n_loops(uint8_t layer_idx, uint8_t track,
                                              uint8_t step, uint8_t every_n_loops);
uint8_t sequencer_core_get_step_every_n_loops(uint8_t layer_idx, uint8_t track,
                                              uint8_t step);
void    sequencer_core_set_step_needs_prev_passed(uint8_t layer_idx, uint8_t track,
                                                  uint8_t step, bool needs_prev_passed);
bool    sequencer_core_get_step_needs_prev_passed(uint8_t layer_idx, uint8_t track,
                                                  uint8_t step);

void sequencer_core_on_render_tick(void);

#define SEQ_ALL_OSCS (-1)

int sequencer_core_patch_voice_osc_or_all(uint16_t patch);

void sequencer_core_push_eg0(uint8_t synth, const seq_env_t *env);
void sequencer_core_push_eg0_osc(uint8_t synth, int osc_or_all, const seq_env_t *env);
void sequencer_core_push_eg1(uint8_t synth, uint8_t osc, const seq_env_t *env);

/* With seq_filter_routes_eg1(), push EG1 too: AMY reads a never-pushed EG as a constant 1.0. */
void sequencer_core_push_eg_depths(uint8_t synth, int osc_or_all, const seq_filter_t *filter,
                                   bool override_patch);
void sequencer_core_push_eg_scan(uint8_t synth, uint8_t osc_mask, const seq_filter_t *filter,
                                 bool override_patch);

void sequencer_core_configure_synth_slot(uint8_t synth_id, uint16_t patch_number,
                                         uint8_t num_voices,
                                         const voice_unison_t *clamped_unison);
uint16_t sequencer_core_clamp_patch_voices(uint16_t patch, uint16_t wanted_voices);
uint8_t sequencer_core_get_track_synth(uint8_t layer_idx, uint8_t track);
uint8_t sequencer_core_clamp_melodic_note(int32_t midi_note);

uint8_t sequencer_core_arp_synth(void);
uint8_t sequencer_core_arp_voices(void);
uint32_t sequencer_core_arp_tag_base(void);

void sequencer_core_arp_configure(uint16_t patch_number, uint8_t num_voices,
                                  bool ks_feedback_authored, float ks_feedback,
                                  float ks_pluck_duty_offset, const voice_unison_t *clamped_unison);
void sequencer_core_arp_emit_note(uint32_t tag_pair_base, uint8_t midi_note,
                                  float velocity, uint32_t on_pos,
                                  uint32_t gate_ticks, uint32_t period_ticks);
void sequencer_core_arp_clear_note(uint32_t tag_pair_base);

uint32_t sequencer_core_drop_tag_base(void);
void sequencer_core_drop_configure(uint8_t synth, uint16_t patch_number,
                                   uint8_t num_voices, bool ks_feedback_authored,
                                   float ks_feedback, float ks_pluck_duty_offset,
                                   const voice_unison_t *clamped_unison);
void sequencer_core_drop_emit_note(uint8_t synth, uint32_t tag_pair_base,
                                   uint8_t midi_note, float velocity,
                                   uint32_t on_pos, uint32_t gate_ticks,
                                   uint32_t period_ticks);
void sequencer_core_drop_clear_note(uint32_t tag_pair_base);

void                 sequencer_core_set_track_loops_per_play(uint8_t layer_idx,
                                                             uint8_t track,
                                                             seq_loops_per_play_t loops_per_play);
seq_loops_per_play_t sequencer_core_get_track_loops_per_play(uint8_t layer_idx,
                                                             uint8_t track);

void         sequencer_core_set_track_follow(uint8_t layer_idx, uint8_t track,
                                             seq_follow_t mode);
seq_follow_t sequencer_core_get_track_follow(uint8_t layer_idx, uint8_t track);

void    sequencer_core_set_layer_swing_pct(uint8_t layer_idx, uint8_t swing_pct);
uint8_t sequencer_core_get_layer_swing_pct(uint8_t layer_idx);

void     sequencer_core_set_layer_gate_pct(uint8_t layer_idx, uint16_t gate_pct_or_hold);
uint16_t sequencer_core_get_layer_gate_pct(uint8_t layer_idx);
void     sequencer_core_set_melodic_portamento_ms(uint8_t layer_idx, uint16_t ms);
uint16_t sequencer_core_get_melodic_portamento_ms(uint8_t layer_idx);
void     sequencer_core_set_melodic_groove_pct(uint8_t layer_idx, uint8_t groove_pct);
uint8_t  sequencer_core_get_melodic_groove_pct(uint8_t layer_idx);

void sequencer_core_set_track_mute(uint8_t layer_idx, uint8_t track, bool mute);
bool sequencer_core_get_track_mute(uint8_t layer_idx, uint8_t track);
void sequencer_core_set_track_solo(uint8_t layer_idx, uint8_t track, bool solo);
bool sequencer_core_get_track_solo(uint8_t layer_idx, uint8_t track);

void sequencer_core_set_arp_solo(bool solo);
bool sequencer_core_get_arp_solo(void);

void sequencer_core_set_drop_solo(uint8_t drop_voice, bool solo);
bool sequencer_core_get_drop_solo(uint8_t drop_voice);

bool sequencer_core_any_solo(void);
void sequencer_core_clear_all_solos(void);
typedef void (*seq_solo_change_cb_t)(bool any_solo);
void sequencer_core_set_solo_change_cb(seq_solo_change_cb_t cb);

void sequencer_core_apply_solo_flags(void);

void    sequencer_core_progression_set_enabled(bool enabled);
bool    sequencer_core_progression_get_enabled(void);

typedef struct {
    uint8_t      root;
    chord_type_t chord_type;
    uint8_t      duration_bars;
} seq_prog_entry_t;

typedef struct {
    bool             enabled;
    uint8_t          count;
    seq_prog_entry_t entries[PROG_GEN_MAX_ENTRIES];
} seq_prog_params_t;

void    seq_prog_params_defaults(seq_prog_params_t *out);
void    sequencer_core_progression_set_apply_at_bar(bool at_bar);
bool    sequencer_core_progression_get_apply_at_bar(void);
bool    sequencer_core_progression_applied_scale(uint8_t *root, uint8_t *scale_index);
bool    sequencer_core_progression_applied_chord(uint8_t *root, chord_type_t *chord_type,
                                                 uint32_t *sounds_from_tick);
void    sequencer_core_progression_set_entry(uint8_t idx, uint8_t root,
                                             chord_type_t chord_type,
                                             uint8_t duration_bars);
void    sequencer_core_progression_get_entry(uint8_t idx, uint8_t *root,
                                             chord_type_t *chord_type,
                                             uint8_t *duration_bars);
void    sequencer_core_progression_set_count(uint8_t count);
uint8_t sequencer_core_progression_get_count(void);
uint8_t sequencer_core_progression_get_current(void);
uint8_t sequencer_core_progression_bars_in_current(void);
bool    sequencer_core_progression_add_entry(void);
void    sequencer_core_progression_delete_entry(uint8_t idx);
void    sequencer_core_progression_grow_rows_at_apply(uint8_t min_rows);

typedef uint8_t seq_grown_layers_mask_t;
seq_grown_layers_mask_t sequencer_core_progression_service(void);

void    sequencer_core_progression_set_gen_params(const prog_gen_params_t *params);
void    sequencer_core_progression_get_gen_params(prog_gen_params_t *out);

void sequencer_core_set_layer_chord(uint8_t layer_idx,
                                    uint8_t root,
                                    chord_type_t chord_type);
void sequencer_core_clear_layer_chord(uint8_t layer_idx);
void sequencer_core_get_layer_chord(uint8_t layer_idx, bool *chord_mode,
                                    uint8_t *root, chord_type_t *chord_type);

#ifdef __cplusplus
}
#endif
