#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "sdkconfig.h"
#include "u8g2.h"
#include "display_seq.h"

#ifdef __cplusplus
extern "C" {
#endif

void synth_ui_init(u8g2_t *u8g2);

#define SYNTH_UI_SLICE_MS          10
#define SYNTH_UI_SLICES_PER_FRAME  5
#define SYNTH_UI_FRAME_MS          (SYNTH_UI_SLICE_MS * SYNTH_UI_SLICES_PER_FRAME)

void synth_ui_slice(uint8_t slice_in_frame);

void synth_ui_request_add_layer(void);
void synth_ui_request_delete_active_layer(void);
bool synth_ui_set_layer_steps(uint8_t layer_idx, uint8_t num_steps);
void synth_ui_cycle_active_layer(void);

void synth_ui_seq_handle_encoder(long delta);
void synth_ui_seq_handle_button(void);
void synth_ui_toggle_step_at_cursor(void);
void synth_ui_toggle_playing(void);
void synth_ui_seq_solo_press(bool long_press);
void synth_ui_arp_solo_press(bool long_press);
void synth_ui_set_bpm(uint16_t bpm);
void synth_ui_adjust_track_note(int delta);
void synth_ui_cycle_melodic_patch(int direction);
void synth_ui_cycle_drum_patch(int direction);
void synth_ui_cycle_fm_algo(int direction);
void synth_ui_set_pitch_edit_held(bool held);
void synth_ui_set_patch_select_held(bool held);

bool synth_ui_projects_request_template(size_t template_idx);

typedef enum {
    SYNTH_UI_IMPORT_OK = 0,
    SYNTH_UI_IMPORT_NO_FREE_SLOT,
    SYNTH_UI_IMPORT_SLOT_USED,
    SYNTH_UI_IMPORT_WRITE_FAILED,
} synth_ui_import_result_t;

typedef void (*synth_ui_import_done_fn)(synth_ui_import_result_t result,
                                        uint8_t slot, const char *name,
                                        void *ctx);

#define SYNTH_UI_IMPORT_FIRST_FREE_SLOT (-1)

/* Takes ownership of heap_image when it returns true; done then runs on the UI task. */
#if CONFIG_SYNTH_PROJECT_STORE
bool synth_ui_projects_request_import(uint8_t *heap_image, size_t image_len,
                                      int slot, bool overwrite, const char *name,
                                      synth_ui_import_done_fn done, void *ctx);
#else
static inline bool synth_ui_projects_request_import(uint8_t *heap_image,
                                                    size_t image_len,
                                                    int slot, bool overwrite,
                                                    const char *name,
                                                    synth_ui_import_done_fn done,
                                                    void *ctx)
{
    (void)heap_image; (void)image_len; (void)slot; (void)overwrite;
    (void)name; (void)done; (void)ctx;
    return false;
}
#endif

void synth_ui_menu_toggle(void);
bool synth_ui_menu_is_active(void);
bool synth_ui_menu_handle_encoder(long delta);
bool synth_ui_menu_handle_button(void);
bool synth_ui_menu_go_main(void);
void synth_ui_menu_toggle_layer_page(void);

bool synth_ui_menu_rename_active(void);
void synth_ui_menu_rename_save(void);
void synth_ui_menu_rename_discard(void);

bool synth_ui_wireless_page_is_open(void);

void synth_ui_arp_handle_encoder(long delta);
void synth_ui_arp_handle_button(void);
void synth_ui_arp_cycle_patch(int direction);
void synth_ui_cycle_live_patch(int direction);

typedef enum {
    DROP_BUTTON_SEGMENT = 0,
    DROP_BUTTON_FOCUS,
    DROP_BUTTON_JACKPOT,
    DROP_BUTTON_COUNT
} drop_button_t;

bool synth_ui_drop_cursor_cell(uint8_t *col, uint8_t *row);
void synth_ui_drop_handle_encoder(long delta, bool shift, bool move_by_rows);
void synth_ui_drop_handle_button(void);
void synth_ui_drop_cycle_patch(int direction);
void synth_ui_drop_button_edge(drop_button_t button, bool down);
void synth_ui_drop_mark_long_press(drop_button_t button);
bool synth_ui_drop_hold_was_turned(drop_button_t button);
void synth_ui_drop_seed_button_edge(bool down);

void synth_ui_drone_handle_encoder(long delta);
void synth_ui_drone_handle_button(void);
void synth_ui_drone_cycle_patch(int direction);

bool synth_ui_prog_is_active(void);
bool synth_ui_prog_handle_encoder(int delta);
bool synth_ui_prog_handle_button(void);
bool synth_ui_prog_add_entry(void);
bool synth_ui_prog_delete_entry(void);

bool synth_ui_dev_handle_encoder(int delta);
bool synth_ui_dev_handle_button(void);

bool    synth_ui_fm_is_active(void);
bool    synth_ui_fm_handle_encoder(int delta);
bool    synth_ui_fm_handle_button(void);
bool    synth_ui_fm_toggle_mute(void);
bool    synth_ui_fm_toggle_page(void);
bool    synth_ui_fm_on_freq_eg_page(void);
bool    synth_ui_fm_step_algorithm(int delta);
bool    synth_ui_fm_link_button(void);
bool    synth_ui_fm_link_active(void);
void    synth_ui_fm_link_end(void);

bool    synth_ui_wt_is_active(void);
bool    synth_ui_wt_handle_encoder(int delta);
bool    synth_ui_wt_handle_button(void);
bool    synth_ui_wt_next_tab(void);
bool    synth_ui_wt_copy_to_next_keyframe(void);
bool    synth_ui_wt_reset_or_blend_keyframe(void);
bool    synth_ui_wt_cursor_on_harmonics(void);
uint8_t synth_ui_wt_focused_tab(void);

bool    synth_ui_mixer_is_active(void);
bool    synth_ui_mixer_handle_encoder(int steps, bool shift);
bool    synth_ui_mixer_handle_button(void);
bool    synth_ui_mixer_toggle_mute(void);
bool    synth_ui_mixer_toggle_cells(void);
bool    synth_ui_mixer_toggle_fade(void);
bool    synth_ui_mixer_toggle_link(void);
bool    synth_ui_mixer_leave_dive(void);
bool    synth_ui_mixer_set_shift_held(bool held);
bool    synth_ui_mixer_open_main_menu(void);

uint16_t seq_get_bpm(void);
uint8_t  seq_get_active_layer_idx(void);

bool synth_ui_adsr_is_active(void);
void synth_ui_adsr_open(void);
bool synth_ui_adsr_handle_encoder(long delta);
bool synth_ui_adsr_handle_button(bool long_press);
bool synth_ui_adsr_close_commit(void);
void synth_ui_adsr_cycle_encoder_edit(void);
void synth_ui_adsr_flip_depth_polarity(void);
void synth_ui_adsr_cycle_eg_type(void);

bool synth_ui_duck_is_active(void);
bool synth_ui_duck_handle_encoder(long delta);
bool synth_ui_duck_handle_button(bool long_press);
bool synth_ui_duck_close_commit(void);

bool synth_ui_filter_is_active(void);
void synth_ui_filter_open(void);
bool synth_ui_filter_handle_encoder(long delta);
bool synth_ui_filter_handle_button(bool long_press);
bool synth_ui_filter_close_commit(void);
void synth_ui_filter_toggle_enabled(void);

bool synth_ui_lfo_is_active(void);
void synth_ui_lfo_open(void);
bool synth_ui_lfo_handle_encoder(long delta);
bool synth_ui_lfo_handle_button(bool long_press);
bool synth_ui_lfo_close_commit(void);
void synth_ui_lfo_toggle_enabled(void);
void synth_ui_lfo_toggle_lfo2(void);

bool synth_ui_dist_is_active(void);
void synth_ui_dist_open(void);
bool synth_ui_dist_handle_encoder(long delta);
bool synth_ui_dist_handle_button(bool long_press);
bool synth_ui_dist_close_commit(void);

bool synth_ui_toggle_track_voice_source(void);
bool synth_ui_editor_revert_to_patch(void);
void synth_ui_voice_editor_next_tab(void);

bool synth_ui_stepedit_is_active(void);
void synth_ui_stepedit_open(void);
void synth_ui_stepedit_close(void);
bool synth_ui_stepedit_handle_encoder(long delta);
bool synth_ui_stepedit_handle_button(void);

bool synth_ui_ratchet_is_active(void);
void synth_ui_ratchet_open(void);
void synth_ui_ratchet_close(void);
bool synth_ui_ratchet_handle_encoder(long steps, bool shift);
bool synth_ui_ratchet_handle_button(void);

bool synth_ui_dropseg_is_active(void);
void synth_ui_dropseg_open(void);
void synth_ui_dropseg_close(void);
bool synth_ui_dropseg_handle_encoder(long delta);
bool synth_ui_dropseg_handle_button(void);

typedef enum {
    UI_VIEW_FILTER = 0,
    UI_VIEW_LFO,
    UI_VIEW_DIST,
    UI_VIEW_RATCHET,
    UI_VIEW_STEPEDIT,
    UI_VIEW_DROP_SEG,
    UI_VIEW_ADSR,
    UI_VIEW_DUCK,
    UI_VIEW_MENU,
    UI_VIEW_LAST_OVERLAY = UI_VIEW_MENU,
    UI_VIEW_ARP,
    UI_VIEW_DROP,
    UI_VIEW_DRONE,
    UI_VIEW_PROG,
    UI_VIEW_FM,
    UI_VIEW_DEV,
    UI_VIEW_WT,
    UI_VIEW_MIXER,
    UI_VIEW_SEQ,
    UI_VIEW_COUNT
} ui_view_id_t;

#define UI_VIEW_IS_OVERLAY(v)  ((v) <= UI_VIEW_LAST_OVERLAY)

ui_view_id_t synth_ui_active_view(void);

#ifdef __cplusplus
}
#endif
