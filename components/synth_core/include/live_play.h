#pragma once
#include <stdint.h>
#include "arp_core.h"
#include "voice_config.h"
#include "custompatches/fm_voice.h"
#include "sequencer_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* UI task only: note_on, note_off and sustain run on the BLE host task and must not call it. */
void live_play_ensure_ready(void);
bool live_play_is_ready(void);

void live_play_note_on(uint8_t channel, uint8_t note, uint8_t velocity);
void live_play_note_off(uint8_t channel, uint8_t note);
void live_play_sustain(bool down);
void live_play_all_notes_off(void);

uint8_t  live_play_synth_slot(void);

uint16_t live_play_get_patch(void);
void     live_play_set_patch(uint16_t patch);
void     live_play_fm_voice_changed(fm_push_scope_t fm_push_scope);

bool live_play_get_wave_group_selected(void);
void live_play_set_wave_group_selected(bool wave);

#define LIVE_PLAY_GLIDE_MAX_MS GLIDE_MAX_MS
uint16_t live_play_get_glide_ms(void);
void     live_play_set_glide_ms(uint16_t ms);

bool live_play_lfo1_runs_in_amy(void);
void live_play_software_lfo_service(void);
void live_play_refresh_lfo_freq(void);
void live_play_refresh_key_track(void);

void live_play_get_eg0(seq_env_t *out);
void live_play_set_eg0(const seq_env_t *env);
void live_play_preview_eg0(const seq_env_t *env);
void live_play_get_eg1(seq_env_t *out);
void live_play_set_eg1(const seq_env_t *env);
void live_play_preview_eg1(const seq_env_t *env);

void live_play_get_filter(seq_filter_t *out);
void live_play_set_filter(const seq_filter_t *filter);
void live_play_preview_filter(const seq_filter_t *filter);

void live_play_get_dist(seq_dist_t *out);
void live_play_set_dist(const seq_dist_t *dist);
void live_play_preview_dist(const seq_dist_t *dist);
void live_play_reapply_dist(void);

void live_play_get_lfo(seq_lfo_t *out);
void live_play_set_lfo(const seq_lfo_t *lfo);
bool live_play_get_lfo2(seq_lfo_t *out);
void live_play_set_lfo2(const seq_lfo_t *lfo, bool authored);
bool live_play_lfo2_on_shared_synth(void);

float live_play_get_amp_trim(void);
void  live_play_set_amp_trim(float amp_scale);

void    live_play_get_unison(voice_unison_t *out);
void    live_play_set_unison(const voice_unison_t *unison);
uint8_t live_play_unison_max(void);

typedef struct {
    uint16_t       patch;
    bool           wave_group_selected;
    uint16_t       last_wave_patch, last_non_wave_patch;
    uint16_t       glide_ms;
    voice_unison_t unison;
    voice_params_t vp;
} live_play_params_t;

void live_play_params_file_defaults(live_play_params_t *out);
void live_play_export(live_play_params_t *out);
void live_play_import(const live_play_params_t *in);

#ifdef __cplusplus
}
#endif
