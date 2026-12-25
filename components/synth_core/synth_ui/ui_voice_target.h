#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "seq_model.h"

typedef enum { VT_SELECTED_TRACK = 0, VT_ARP, VT_LIVE, VT_DROP, VT_DRONE } voice_target_kind_t;

#define NO_MELODIC_LAYER 0xFFu
uint8_t  vt_active_melodic_layer(void);

float    vt_get_level(voice_target_kind_t kind);
void     vt_set_level(voice_target_kind_t kind, float level);

bool     vt_has_filter(voice_target_kind_t kind);
bool     vt_get_filter(voice_target_kind_t kind, seq_filter_t *out);
void     vt_set_filter(voice_target_kind_t kind, const seq_filter_t *filter);

bool     vt_has_mute(voice_target_kind_t kind);
bool     vt_get_mute(voice_target_kind_t kind);
void     vt_set_mute(voice_target_kind_t kind, bool muted);

bool     vt_has_solo(voice_target_kind_t kind);
bool     vt_get_solo(voice_target_kind_t kind);
void     vt_set_solo(voice_target_kind_t kind, bool solo);

#define GATE_FULL_STEP_PCT 100u
bool     vt_has_gate(voice_target_kind_t kind);
uint16_t vt_get_gate_pct(voice_target_kind_t kind);
void     vt_set_gate_pct(voice_target_kind_t kind, uint16_t gate_pct);

bool     vt_has_glide(voice_target_kind_t kind);
uint16_t vt_get_glide_ms(voice_target_kind_t kind);
void     vt_set_glide_ms(voice_target_kind_t kind, uint16_t glide_ms);

bool     vt_has_unison(voice_target_kind_t kind);
void     vt_get_unison(voice_target_kind_t kind, voice_unison_t *out);
uint8_t  vt_unison_max_copies(voice_target_kind_t kind);
void     vt_set_unison(voice_target_kind_t kind, const voice_unison_t *unison);
bool     vt_unison_mono_only(voice_target_kind_t kind);
bool     vt_unison_frame_applies(voice_target_kind_t kind);

const char *vt_title(voice_target_kind_t kind);
