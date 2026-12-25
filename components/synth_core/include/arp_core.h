#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "seq_model.h"
#include "note_div.h"
#include "voice_config.h"
#include "custompatches/fm_voice.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ARP_MAX_SLOTS         8
#define ARP_OCT_MAX           4
#define ARP_GATE_PCT_MIN      10
#define ARP_GATE_PCT_MAX      100

#define ARP_PORTAMENTO_MAX_MS GLIDE_MAX_MS

#define ARP_SLOT_EMPTY ((int16_t)-1)
#define ARP_SLOT_REST  ((int16_t)-2)

typedef enum {
    ARP_UP         = 0,
    ARP_DOWN       = 1,
    ARP_SLOT_ORDER = 2,
    ARP_DIR_COUNT
} arp_dir_t;

typedef enum {
    ARP_QUANT_OWN    = 0,
    ARP_QUANT_GLOBAL = 1,
    ARP_QUANT_CHORD  = 2,
    ARP_QUANT_COUNT
} arp_quant_mode_t;

typedef struct {
    bool           enabled;
    uint16_t       patch;
    arp_dir_t      dir;
    uint8_t        octaves;
    note_div_t     rate;
    uint8_t        gate_pct;
    uint8_t        scale_index;
    uint8_t        root_note;
    uint8_t        quant_mode;
    uint16_t       portamento_ms;
    int16_t        slots[ARP_MAX_SLOTS];
    voice_params_t vp;
    bool           muted;
    voice_unison_t unison;
    uint8_t        loops_per_play;
} arp_params_t;

void arp_params_file_defaults(arp_params_t *file_defaults);

void arp_core_init(void);
void arp_core_service(void);
void arp_core_request_reschedule(void);
/* Also cancels the pending note-offs: kill the arp synth's voices right after. */
void arp_core_cancel_schedule(void);

void arp_core_refresh_lfo_freq(void);
void arp_core_refresh_key_track(void);
void arp_core_fm_voice_changed(fm_push_scope_t fm_push_scope);
void arp_core_additive_voice_changed(void);

bool arp_get_enabled(void);
void arp_set_enabled(bool enabled);
bool arp_get_muted(void);
void arp_set_muted(bool muted);
void arp_set_solo_muted(bool muted);

int16_t arp_get_slot(uint8_t slot);
int16_t arp_get_slot_snapped(uint8_t slot);
void    arp_set_slot(uint8_t slot, int16_t note_or_sentinel);

arp_dir_t        arp_get_direction(void);
void             arp_set_direction(arp_dir_t dir);
uint8_t          arp_get_octaves(void);
void             arp_set_octaves(uint8_t octaves);
note_div_t       arp_get_rate(void);
void             arp_set_rate(note_div_t rate);
uint8_t          arp_get_loops_per_play(void);
void             arp_set_loops_per_play(uint8_t loops_per_play);
uint8_t          arp_get_gate_pct(void);
void             arp_set_gate_pct(uint8_t gate_pct);
arp_quant_mode_t arp_get_quant_mode(void);
void             arp_set_quant_mode(arp_quant_mode_t mode);
uint8_t          arp_get_scale(void);
void             arp_set_scale(uint8_t scale_index);
uint8_t          arp_get_root_note(void);
void             arp_set_root_note(uint8_t root_note);

uint16_t arp_get_patch(void);
void     arp_set_patch(uint16_t patch);
float    arp_get_amp_trim(void);
void     arp_set_amp_trim(float amp_scale);
uint16_t arp_get_portamento_ms(void);
void     arp_set_portamento_ms(uint16_t ms);

void    arp_get_unison(voice_unison_t *out);
void    arp_set_unison(const voice_unison_t *unison);
uint8_t arp_unison_max(void);

void arp_get_eg0(seq_env_t *out);
void arp_set_eg0(const seq_env_t *env);
void arp_get_eg1(seq_env_t *out);
void arp_set_eg1(const seq_env_t *env);

void arp_get_filter(seq_filter_t *out);
void arp_set_filter(const seq_filter_t *filter);

void arp_get_dist(seq_dist_t *out);
void arp_set_dist(const seq_dist_t *dist);
void arp_reapply_dist(void);

void arp_preview_eg0(const seq_env_t *env);
void arp_preview_eg1(const seq_env_t *env);
void arp_preview_filter(const seq_filter_t *filter);
void arp_preview_dist(const seq_dist_t *dist);

void arp_get_lfo(seq_lfo_t *out);
void arp_set_lfo(const seq_lfo_t *lfo);
bool arp_lfo1_on_shared_synth(void);

bool arp_get_lfo2(seq_lfo_t *out);
void arp_set_lfo2(const seq_lfo_t *lfo, bool authored);
bool arp_lfo2_on_shared_synth(void);

void arp_get_voice_params(voice_params_t *out);
void arp_set_voice_params(const voice_params_t *vp);

#ifdef __cplusplus
}
#endif
