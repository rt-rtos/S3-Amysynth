#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "seq_model.h"
#include "note_div.h"
#include "chord_types.h"
#include "custompatches/fm_voice.h"
#include "quantizer.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DRONE_CHORD_MAX_NOTES 5

typedef enum {
    DRONE_PAT_FULL    = 0,
    DRONE_PAT_FOUR    = 1,
    DRONE_PAT_OFFBEAT = 2,
    DRONE_PAT_GALLOP  = 3,
    DRONE_PAT_DUB     = 4,
    DRONE_PAT_COUNT
} drone_pattern_t;

typedef enum {
    DRONE_FOLLOW_OFF   = 0,
    DRONE_FOLLOW_ROOT  = 1,
    DRONE_FOLLOW_CHORD = 2,
    DRONE_FOLLOW_COUNT
} drone_follow_t;

typedef struct {
    bool            enabled;
    chord_type_t    chord;
    uint8_t         root_note;
    uint16_t        patch;
    float           amp_peak;
    float           duck_depth;
    note_div_t      rate;
    bool            sub_enabled;
    int8_t          sub_interval;
    float           gate_fraction;
    uint8_t         swing_pct;
    float           cutoff_dip_depth;
    drone_pattern_t pattern;
    drone_follow_t  follow;
    voice_params_t  vp;
    voice_unison_t  unison;
    bool            stutter;
} drone_params_t;

void drone_params_file_defaults(drone_params_t *out);

void drone_core_init(void);

void drone_core_service(void);
void drone_core_progression_chord_changed(void);

void drone_core_refresh_lfo_freq(void);
void drone_core_fm_voice_changed(fm_push_scope_t fm_push_scope);
void drone_core_additive_voice_changed(void);

bool drone_get_enabled(void);
void drone_set_enabled(bool on);
void drone_set_solo_muted(bool muted);
void drone_set_transport_stopped(bool paused);

chord_type_t   drone_get_chord(void);
void           drone_set_chord(chord_type_t chord);
uint8_t        drone_get_root_note(void);
void           drone_set_root_note(uint8_t midi_note);
drone_follow_t drone_get_follow(void);
void           drone_set_follow(drone_follow_t follow);
bool           drone_get_sub_enabled(void);
void           drone_set_sub_enabled(bool on);
int8_t         drone_get_sub_interval(void);
void           drone_set_sub_interval(int8_t semitones);

bool     drone_cannot_play_patch(uint16_t patch);
uint16_t drone_get_patch(void);
void     drone_set_patch(uint16_t patch);

float drone_get_amp_peak(void);
void  drone_set_amp_peak(float level);
float drone_get_duck_depth(void);
void  drone_set_duck_depth(float depth);
float drone_get_amp_trim(void);
void  drone_set_amp_trim(float trim);

bool            drone_get_stutter(void);
void            drone_set_stutter(bool on);
note_div_t      drone_get_rate(void);
void            drone_set_rate(note_div_t rate);
drone_pattern_t drone_get_pattern(void);
void            drone_set_pattern(drone_pattern_t pattern);
float           drone_get_gate_fraction(void);
void            drone_set_gate_fraction(float step_fraction);
uint8_t         drone_get_swing_pct(void);
void            drone_set_swing_pct(uint8_t pct);
float           drone_get_cutoff_dip_depth(void);
void            drone_set_cutoff_dip_depth(float cutoff_dip_depth);

void drone_get_eg0(seq_env_t *out);
void drone_set_eg0(const seq_env_t *env);
void drone_preview_eg0(const seq_env_t *env);

void drone_get_eg1(seq_env_t *out);
void drone_set_eg1(const seq_env_t *env);
void drone_preview_eg1(const seq_env_t *env);

void drone_get_filter(seq_filter_t *out);
void drone_set_filter(const seq_filter_t *filter);
void drone_preview_filter(const seq_filter_t *filter);

void drone_get_dist(seq_dist_t *out);
void drone_set_dist(const seq_dist_t *dist);
void drone_preview_dist(const seq_dist_t *dist);
void drone_reapply_dist(void);

void drone_get_lfo(seq_lfo_t *out);
void drone_set_lfo(const seq_lfo_t *lfo);
bool drone_lfo1_on_shared_synth(void);

bool drone_get_lfo2(seq_lfo_t *out);
void drone_set_lfo2(const seq_lfo_t *lfo, bool authored);
bool drone_lfo2_on_shared_synth(void);

void drone_get_voice_params(voice_params_t *out);
void drone_set_voice_params(const voice_params_t *vp);

void    drone_get_unison(voice_unison_t *out);
void    drone_set_unison(const voice_unison_t *unison);
uint8_t drone_unison_max(void);

const char *drone_follow_name(drone_follow_t follow);
const char *drone_pattern_name(drone_pattern_t pattern);
uint8_t     drone_pattern_mask(drone_pattern_t pattern);

#ifdef __cplusplus
}
#endif
