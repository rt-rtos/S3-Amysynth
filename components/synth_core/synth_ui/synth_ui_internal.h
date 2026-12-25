#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "synth_ui.h"
#include "display_drone.h"
#include "display_prog.h"
#include "display_dev.h"
#include "display_menu.h"
#include "display_arp.h"
#include "display_drop.h"
#include "display_stepedit.h"
#include "display_ratchet.h"
#include "display_dropseg.h"
#include "display_fm.h"
#include "display_wt.h"
#include "display_mixer.h"
#include "mixer.h"
#include "u8g2.h"
#include "synth_ui/ui_voice_target.h"

/* Core 0 tasks only: nothing locks it. */
extern synth_ui_state_t *ui_state_ptr;
#define ui_state (*ui_state_ptr)
void synth_ui_state_init(void);

extern _Atomic bool     ui_force_redraw;
extern uint8_t           ui_adsr_layer;
extern uint8_t           ui_adsr_track;
extern bool              ui_filter_editor_open;
extern bool              ui_lfo_editor_open;
extern bool              ui_dist_editor_open;

#define FNV1A_OFFSET 2166136261u
#define FNV1A_PRIME  16777619u
[[gnu::pure]] static inline uint32_t fnv1a_bytes(uint32_t hash,
                                                   const void *data, size_t len)
{
    const uint8_t *bytes = (const uint8_t *)data;
    for (size_t i = 0; i < len; ++i) { hash ^= bytes[i]; hash *= FNV1A_PRIME; }
    return hash;
}
#define FNV1A_VALUE(hash, value) fnv1a_bytes((hash), &(value), sizeof(value))

static inline void ui_clamp_index(uint8_t *index, uint8_t count)
{
    if (*index >= count) *index = (uint8_t)(count - 1);
}

#define UI_FRAME_MS      SYNTH_UI_FRAME_MS
#define UI_BANNER_MS     1200
#define UI_BANNER_FRAMES (UI_BANNER_MS / UI_FRAME_MS)

#define UI_NOTE_NAME_SIZE 4
void     ui_note_name(uint8_t midi_note, char name_out[UI_NOTE_NAME_SIZE]);
const char *ui_solo_banner_text(void);

void     synth_ui_reload_mirror_from_core(bool keep_cursor);
void     synth_ui_request_layer_tracks(uint8_t layer_idx, uint8_t num_tracks);

uint8_t  ui_swing_step(uint8_t swing_pct, int dir);
void     ui_swing_format(char *buf, size_t len, uint8_t swing_pct);

uint16_t ui_gate_ladder_step(uint16_t gate_pct, int dir);
void     ui_gate_format(char *buf, size_t len, uint16_t gate_pct);

uint32_t seq_view_refresh_and_hash(void);
uint32_t adsr_view_signature(void);
uint32_t duck_view_signature(void);
uint32_t filter_view_signature(void);
uint32_t lfo_view_refresh_and_hash(void);
uint32_t dist_view_signature(void);
uint32_t arp_view_build_and_hash(arp_view_t *out);
uint32_t drop_view_build_and_hash(drop_view_t *out);
uint32_t menu_view_build_and_hash(menu_view_t *out);
uint32_t drone_view_build_and_hash(drone_view_t *out);
uint32_t prog_view_build_and_hash(prog_view_t *out);
uint32_t stepedit_view_build_and_hash(stepedit_view_t *out);
uint32_t ratchet_view_build_and_hash(ratchet_view_t *out);
uint32_t dropseg_view_build_and_hash(dropseg_view_t *out);
uint32_t fm_view_build_and_hash(fm_view_t *out);
uint32_t wt_view_build_and_hash(wt_view_t *out);
uint32_t mixer_view_build_and_hash(mixer_view_t *out);
uint32_t dev_view_build_and_hash(dev_view_t *out);

bool     mixer_page_in_dive(void);
bool     mixer_page_encoder_on_cells(void);
#define MIXER_ROW_NAME_SIZE 12
bool     synth_ui_mixer_cursor_row(mix_src_t *src, char name_out[MIXER_ROW_NAME_SIZE]);

bool     synth_ui_dev_is_active(void);
void        synth_ui_dev_heap_bar_poll(void);
bool        synth_ui_dev_heap_bar_active(void);
const char *synth_ui_dev_heap_bar_text(void);
uint32_t    synth_ui_dev_heap_bar_signature(void);
void        synth_ui_dev_dropout_bar_poll(void);
bool        synth_ui_dev_dropout_bar_active(void);
const char *synth_ui_dev_dropout_bar_text(void);
uint32_t    synth_ui_dev_dropout_bar_signature(void);

void  synth_ui_dev_riff_play_bare_strings(void);
void  synth_ui_dev_riff_play_on_melodic_layer(void);
void  synth_ui_dev_riff_dump(void);
bool  synth_ui_dev_riff_busy(void);
float synth_ui_dev_riff_pluck_duty(void);
void  synth_ui_dev_riff_toggle_pluck_duty(void);

typedef union {
    menu_view_t      menu;
    fm_view_t        fm;
    wt_view_t        wt;
    mixer_view_t     mixer;
    arp_view_t       arp;
    drop_view_t      drop;
    drone_view_t     drone;
    prog_view_t      prog;
    stepedit_view_t  stepedit;
    ratchet_view_t   ratchet;
    dropseg_view_t   dropseg;
    dev_view_t       dev;
} ui_view_data_t;

typedef struct {
    const char *name;
    uint32_t  (*build_and_hash)(ui_view_data_t *view_data);
    void      (*draw_to_buffer)(u8g2_t *u8g2, ui_view_data_t *view_data);
    const char *button1_label, *button2_label, *button3_label;
    const char *(*button1_label_fn)(void);
    const char *(*button2_label_fn)(void);
    uint8_t badge_preferred_x;
    const char *(*shoulder_label_fn)(void);
    const char *(*button3_label_fn)(void);
} ui_view_desc_t;

extern const ui_view_desc_t ui_view_table[UI_VIEW_COUNT];

const char *synth_ui_adsr_hint_button2(void);
const char *synth_ui_lfo_hint_button2(void);

void     drone_build_view(drone_view_t *out);
void     prog_build_view(prog_view_t *out);
void     menu_build_view(menu_view_t *out);
void     arp_build_view(arp_view_t *out);
void     drop_build_view(drop_view_t *out);
void     stepedit_build_view(stepedit_view_t *out);
void     ratchet_build_view(ratchet_view_t *out);
void     dropseg_build_view(dropseg_view_t *out);
void     fm_build_view(fm_view_t *out);
void     wt_build_view(wt_view_t *out);
void     mixer_build_view(mixer_view_t *out);

void     synth_ui_drop_mark_focus_hold_turned(void);

const menu_item_view_t *fxhub_build_items(void);
uint8_t  fxhub_item_count(void);
bool     fxhub_item_is_bus(uint8_t idx, uint8_t *bus_out);
bool     fxhub_item_is_dynamics(uint8_t idx);
bool     fxhub_item_is_back(uint8_t idx);

const menu_item_view_t *dynamics_menu_build_items(void);
uint8_t  dynamics_menu_item_count(void);
bool     dynamics_menu_item_is_value(uint8_t idx);
bool     dynamics_menu_item_is_back(uint8_t idx);
void     dynamics_menu_edit_value(uint8_t idx, int delta);
bool     dynamics_menu_item_is_duck_shape(uint8_t idx);

typedef enum {
    DYN_ENV_ROW_ATTACK = 0, DYN_ENV_ROW_HOLD, DYN_ENV_ROW_REL_MODE, DYN_ENV_ROW_REL_NOTE, DYN_ENV_ROW_RELEASE,
    DYN_ENV_ROW_COUNT
} dyn_env_row_t;
void     dyn_env_rows_build(uint8_t env_owner, const char *const labels[DYN_ENV_ROW_COUNT],
                            menu_item_view_t *first);
bool     dyn_env_row_is_value(uint8_t env_owner, dyn_env_row_t row);
void     dyn_env_row_edit(uint8_t env_owner, dyn_env_row_t row, int dir);

typedef struct { int upto, step; } ui_step_tier_t;
int      ui_tiered_step(int value, int dir, const ui_step_tier_t *tiers, int tier_count);

void     synth_ui_duck_open(void);

const menu_item_view_t *settings_menu_build_items(void);
uint8_t  settings_menu_item_count(void);
bool     settings_menu_item_is_value(uint8_t idx);
bool     settings_menu_item_is_back(uint8_t idx);
void     settings_menu_edit_value(uint8_t idx, int delta);

enum {
    UI_CLOCK_SAVED_PHRASE_OFF     = 0,
    UI_CLOCK_SAVED_PHRASE_2_BARS  = 1,
    UI_CLOCK_SAVED_PHRASE_4_BARS  = 2,
    UI_CLOCK_SAVED_PHRASE_8_BARS  = 3,
    UI_CLOCK_SAVED_PHRASE_16_BARS = 4,
    UI_CLOCK_SAVED_PHRASE_32_BARS = 5,
    UI_CLOCK_PHRASE_COUNT
};

uint8_t  ui_clock_default_phrase_idx(void);
uint8_t  ui_clock_phrase_bars(uint8_t phrase_idx);
uint8_t  ui_clock_get_phrase_idx(void);
void     ui_clock_set_phrase_idx(uint8_t phrase_idx);
void     ui_clock_text(char *out, size_t out_size, int32_t play_ticks, uint8_t phrase_idx);

const menu_item_view_t *fx_menu_build_items(void);
uint8_t  fx_menu_item_count(void);
bool     fx_menu_item_is_value(uint8_t idx);
bool     fx_menu_item_is_back(uint8_t idx);
void     fx_menu_edit_value(uint8_t idx, int delta);
void     fx_menu_set_bus(uint8_t bus);
const char *fx_menu_title(void);

const char *menu_page_title(void);
bool     menu_on_sub_page(void);

typedef enum {
    LM_TRACK = 0,
    LM_LEVEL,
    LM_KEYTRACK,
    LM_FOLLOW,
    LM_MUTE,
    LM_SOLO,
    LM_CLEAR_SOLOS,
    LM_FRAME,
    LM_UNISON,
    LM_PCM,
    LM_STEPS,
    LM_SWING,
    LM_PATCH_SCOPE,
    LM_GATE,
    LM_GLIDE,
    LM_GROOVE,
    LM_CHORD,
    LM_ROOT,
    LM_TYPE,
    LM_BACK,
    LM_COUNT
} layer_item_id_t;

const menu_item_view_t *layermenu_menu_build_items(void);
uint8_t  layermenu_menu_item_count(void);
bool     layermenu_menu_item_is_back(uint8_t idx);
bool     layermenu_menu_handle_click(uint8_t idx);
void     layermenu_menu_edit_value(uint8_t idx, int delta);
void     layermenu_menu_clamp_selected_track(void);
void     layermenu_menu_clamp_cursor(void);
#define LAYERMENU_ROW_NOT_VISIBLE 0xFFu
uint8_t  layermenu_menu_row_index(uint8_t item_id);
const char *layermenu_menu_title(void);
void     layermenu_menu_set_voice_target(voice_target_kind_t kind);
voice_target_kind_t layermenu_menu_voice_target(void);

const menu_item_view_t *layer_uni_menu_build_items(void);
uint8_t  layer_uni_menu_item_count(void);
bool     layer_uni_menu_item_is_back(uint8_t idx);
bool     layer_uni_menu_handle_click(uint8_t idx);
void     layer_uni_menu_edit_value(uint8_t idx, int delta);
const char *layer_uni_menu_title(void);

const menu_item_view_t *layer_pcm_menu_build_items(void);
uint8_t  layer_pcm_menu_item_count(void);
bool     layer_pcm_menu_item_is_back(uint8_t idx);
bool     layer_pcm_menu_handle_click(uint8_t idx);
void     layer_pcm_menu_edit_value(uint8_t idx, int delta);
const char *layer_pcm_menu_title(void);

const menu_item_view_t *projects_menu_build_items(void);
uint8_t  projects_menu_item_count(void);
bool     projects_menu_item_is_back(uint8_t idx);
bool     projects_menu_handle_click(uint8_t idx);
void     projects_menu_edit_value(uint8_t idx, int delta);
void     projects_menu_reset(void);
void     projects_menu_service(void);
void     projects_create_request_queues(void);
void     projects_import_service(void);
bool     projects_menu_is_renaming(void);
void     projects_menu_rename_commit(void);
void     projects_menu_rename_cancel(void);

const menu_item_view_t *wireless_menu_build_items(void);
uint8_t  wireless_menu_item_count(void);
bool     wireless_menu_item_is_back(uint8_t idx);
bool     wireless_menu_handle_click(uint8_t idx);
void     wireless_menu_edit_value(uint8_t idx, int delta);

const menu_item_view_t *chords_menu_build_items(void);
uint8_t  chords_menu_item_count(void);
bool     chords_menu_item_is_back(uint8_t idx);
bool     chords_menu_handle_click(uint8_t idx);
void     chords_menu_edit_value(uint8_t idx, int delta);
void     chords_menu_reset(void);
const char *chords_menu_title(void);

const menu_item_view_t *bounce_menu_build_items(void);
uint8_t  bounce_menu_item_count(void);
bool     bounce_menu_item_is_back(uint8_t idx);
bool     bounce_menu_item_is_value(uint8_t idx);
bool     bounce_menu_handle_click(uint8_t idx);
void     bounce_menu_edit_value(uint8_t idx, int delta);
void     bounce_menu_reset(void);
const char *bounce_menu_title(void);
void     bounce_menu_service(void);
bool     menu_bounce_page_open(void);

const menu_item_view_t *proggen_menu_build_items(void);
uint8_t  proggen_menu_item_count(void);
bool     proggen_menu_item_is_back(uint8_t idx);
bool     proggen_menu_item_is_value(uint8_t idx);
bool     proggen_menu_handle_click(uint8_t idx);
void     proggen_menu_edit_value(uint8_t idx, int delta);
const char *proggen_menu_title(void);

void     synth_ui_editors_live_service(void);

void     synth_ui_adsr_view_draw(u8g2_t *u8g2);
void     synth_ui_duck_view_draw(u8g2_t *u8g2);
void     synth_ui_filter_view_draw(u8g2_t *u8g2);
void     synth_ui_lfo_view_draw(u8g2_t *u8g2);
void     synth_ui_dist_view_draw(u8g2_t *u8g2);
