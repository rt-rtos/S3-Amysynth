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

typedef display_seq_state_t synth_ui_state_t;

/* Initialise the display, create the drum layer (index 0), and start
 * the FreeRTOS UI task. Must be called after amy_start(). */
void synth_ui_init(u8g2_t *u8g2);

/* The UI task's cadence: one slice every SYNTH_UI_SLICE_MS, phases
 * 0..SYNTH_UI_SLICES_PER_FRAME-1 in order, so phase 0 comes round once per
 * 50 ms frame. */
#define SYNTH_UI_SLICE_MS          10
#define SYNTH_UI_SLICES_PER_FRAME  5

/* One slice of the UI task's loop. Phase 0 runs the per-frame services (the
 * module service drains, deferred layer edits, project load/save) and then the
 * render gate: the screen is drawn and flushed only if its signature changed.
 * The other phases draw only when the active layer's playhead step has moved
 * since the last draw.
 *
 * synth_ui_init() starts the task that calls this; nothing else on the device
 * does. Obligations for any other driver of the loop: call it from the task
 * registered as the layers applier (sequencer_core_set_layers_applier()),
 * after synth_ui_init(), with phase < SYNTH_UI_SLICES_PER_FRAME, never
 * concurrently with itself. Task context; may block on the display bus. */
void synth_ui_slice(uint8_t phase);

/* Request a new melodic layer. Any Core-0 task, never an ISR. Does not add
 * synchronously: it sets a pending flag that synth_ui_task, the single
 * applier of structural layer edits, drains on its next 50 ms services pass.
 * The layer cap is checked at the call and again at the drain, a request that
 * finds the table full is dropped without an error, and requests made before
 * the drain coalesce into one add. */
void    synth_ui_request_add_layer(void);
/* Request deletion of the layer on the grid (seq_state.active_layer_idx at
 * the call). Any Core-0 task, never an ISR. Deferred like the add, and
 * drained before any pending add so an add never lands in a slot the delete
 * has not freed. A no-op, with no error, when the target is layer 0, a drum
 * layer, out of range or the only layer. A second request before the drain
 * replaces the first. */
void    synth_ui_request_delete_active_layer(void);
/* Resize layer li to 16 or 32 steps: core first, then the UI mirror; the
 * step cursor is clamped into the new range. Input/UI path only. */
bool    synth_ui_set_layer_steps(uint8_t li, uint8_t num_steps);

/* Advance the active layer displayed/edited on screen.
 * Resets the cursor to track 0, step 0. */
void synth_ui_cycle_active_layer(void);

/* Input dispatch ── called from encoder / button tasks. The user-facing
 * control scheme (buttons, chords, per-screen behavior) is CONTROLS.md; the
 * gesture dispatcher is main/input_dispatch.c. */
void synth_ui_handle_encoder(long delta);
void synth_ui_handle_button(void);
/* Toggle the grid step under the cursor. Returns true if a step was
 * toggled. */
bool synth_ui_toggle_step_at_cursor(void);
void synth_ui_toggle_playing(void);
void synth_ui_set_bpm(uint16_t bpm);
void synth_ui_adjust_track_note(int delta);
void synth_ui_cycle_melodic_patch(int delta);
/* Cycle the selected drum track's patch through the curated drum list. Active
 * layer must be a drum layer; otherwise a no-op. */
void synth_ui_cycle_drum_patch(int delta);
/* Shift+Turn on the SEQ screen: step the active melodic layer's FM algorithm
 * live (DX7 bank + FM presets; shows a banner, non-FM patches say NOT FM).
 * Core 0 input path only. */
void synth_ui_cycle_fm_algo(int delta);
void synth_ui_set_drum_select_mode(bool held);
void synth_ui_set_patch_select_mode(bool held);

/* Queue a load of built-in template i (project_templates.h: count and names)
 * through the Projects menu's deferred request, so it runs on the UI task as
 * a load from the menu does, on the next UI frame. Returns false and queues
 * nothing when i is out of range, a load or save is already queued, or the
 * request queue does not exist. Any
 * task context after synth_ui_init(); not ISR-safe. No menu row shows a
 * status for it. Only with CONFIG_SYNTH_PROJECT_STORE. */
bool synth_ui_projects_request_template(size_t i);

/* Store a whole project file (an .amp image, e.g. received by project_xfer)
 * in a slot, on the UI task. */
typedef enum {
    SYNTH_UI_IMPORT_OK = 0,
    SYNTH_UI_IMPORT_NO_FREE_SLOT,
    SYNTH_UI_IMPORT_SLOT_USED,
    SYNTH_UI_IMPORT_WRITE_FAILED,
} synth_ui_import_result_t;

typedef void (*synth_ui_import_done_fn)(synth_ui_import_result_t r,
                                        uint8_t slot, const char *name,
                                        void *ctx);

/* Obligations: img/len a whole project file that project_store_check_image()
 * accepts, heap-allocated; slot -1 (first free) or
 * 0..CONFIG_SYNTH_PROJECT_MAX_SLOTS-1; name already mapped
 * (project_store_name_from; copied, not kept); done non-NULL. Any task after
 * synth_ui_init(); not ISR-safe.
 * Returns true: the request is queued and img now belongs to synth_ui. On its
 * next frame, after the Projects menu's own load/save, the UI task picks the
 * slot (the first free one by project_store_slot_info(), or the given one,
 * refused if used unless force), writes it with project_store_write(slot,
 * name, payload, plen), frees img, marks the Projects list for redraw, then
 * calls done(result, slot, name, ctx) once, on the UI task. Slot choice
 * happens there, so a save queued from the menu in the same frame cannot race
 * it.
 * Returns false (an import is already queued, or the queue does not exist):
 * nothing is queued and img stays the caller's. Always false without
 * CONFIG_SYNTH_PROJECT_STORE. */
#if CONFIG_SYNTH_PROJECT_STORE
bool synth_ui_projects_request_import(uint8_t *img, size_t len, int slot,
                                      bool force, const char *name,
                                      synth_ui_import_done_fn done, void *ctx);
#else
static inline bool synth_ui_projects_request_import(uint8_t *img, size_t len,
                                                    int slot, bool force,
                                                    const char *name,
                                                    synth_ui_import_done_fn done,
                                                    void *ctx)
{
    (void)img; (void)len; (void)slot; (void)force; (void)name; (void)done;
    (void)ctx;
    return false;
}
#endif

/* ── Menu overlay ────────────────────────────────────────────────────────
 * A modal overlay above the active screen (below the ADSR editor); while
 * open it captures the encoder and encoder click. Opening reopens the page and
 * row the menu was closed on; the Projects page comes back disarmed (no
 * pending load/save confirm, no rename). */
void synth_ui_menu_toggle(void);
bool synth_ui_menu_is_active(void);
bool synth_ui_menu_handle_encoder(long delta); /* true if consumed */
bool synth_ui_menu_handle_button(void);        /* true if consumed */
/* Leave any sub-page for the main list, on the row the sub-page was entered
 * from; ends value editing. No-op (false) while the menu is closed or already
 * on the main list. UI input task only. */
bool synth_ui_menu_go_main(void);
/* Layer-page shortcut. Menu closed: open it on the Layer page's entry for the
 * current screen (the active layer, or ARP / DROP / DRONE on the
 * arp, drop and drone screens) - on the row it was left on if the menu was
 * closed on that same entry, else on Gate (layer), Unison (the drone) or Level
 * (arp, drop), with the main list's cursor on the Layer row. Menu open on
 * the Layer page: close it. Menu open on the Wireless page: switch to the
 * page's LIVE entry on Level. Menu open on any other page, or the ADSR editor
 * showing: no-op. UI input task only. */
void synth_ui_menu_toggle_layer_page(void);

/* Projects-page rename editor hooks (buttons: CONTROLS.md). They live on the
 * menu overlay, which composes the projects module's rename state with its own
 * page tracking, so _active() is authoritative (false unless the menu is open
 * on the projects page mid-rename) and button dispatch can gate on it with no
 * cross-module stale-flag cleanup. It also drives the naming-aware hint
 * labels. No-ops when CONFIG_SYNTH_PROJECT_STORE is off. */
bool synth_ui_menu_rename_active(void);
void synth_ui_menu_rename_save(void);
void synth_ui_menu_rename_discard(void);

/* True while the menu overlay is open on its Wireless page. The Wireless page
 * is an overlay, not a ui_mode: the mode underneath is whatever screen the
 * user came from, so the editors bind to the BLE MIDI live-play voice on this
 * predicate, tested before any ui_mode, and the editor open chord uses it to
 * allow the editor from a page at all. Stays true while an editor draws over
 * the overlay. Always false when CONFIG_SYNTH_WIRELESS is off. */
bool synth_ui_wireless_page_is_open(void);

/* ── Arp screen ──────────────────────────────────────────────────────────
 * Active when seq_state.ui_mode == UI_MODE_ARP and no overlay is up. */
bool synth_ui_arp_is_active(void);
void synth_ui_arp_handle_encoder(long delta);
void synth_ui_arp_handle_button(void);
/* Cycle the arp's own patch (hold+turn gesture on the arp screen). */
void synth_ui_arp_cycle_patch(int delta);
/* Live-play slot patch (Wireless menu page); defined under CONFIG_SYNTH_WIRELESS. */
void synth_ui_cycle_live_patch(int delta);

/* ── Ball drop screen ────────────────────────────────────────────────────
 * Active when seq_state.ui_mode == UI_MODE_DROP and no overlay is up. The
 * encoder takes the SHIFT state so one turn can cycle a segment's type, and
 * `rows` (SHOULDER held), which moves the cursor by rows while browsing the
 * cells; `rows` has no effect in the other branches (Button 0/2 holds, SHIFT,
 * editing), which keep their priority. button_edge/button_long feed the
 * screen the press edges of buttons 0..2 (its taps act on the release, holds
 * are turn modifiers); button_long returns true when the hold already turned
 * something, so the dispatcher keeps its own long-press meaning (play/stop)
 * otherwise. shift0 is the SHIFT + Button 0 chord: a press rerolls the seed,
 * a hold freezes it. */
bool synth_ui_drop_is_active(void);
/* The field cell under the drop screen's cursor: true and both filled while
 * the cursor is on a cell, false (outputs untouched) on a header field. */
bool synth_ui_drop_cursor_cell(uint8_t *col, uint8_t *row);
void synth_ui_drop_handle_encoder(long delta, bool shift, bool rows);
void synth_ui_drop_handle_button(void);
void synth_ui_drop_cycle_patch(int delta);   /* the focused synth's patch */
void synth_ui_drop_button_edge(uint8_t btn, bool down);
bool synth_ui_drop_button_long(uint8_t btn);
/* SHIFT + Button 0 on the drop screen, press and release. Held, it is
 * Button 0's hold (a SHIFT + turn sets the splitter ratio); released
 * without a turn, a press rerolls the seed and a hold (after
 * synth_ui_drop_button_long(0)) freezes or unfreezes it. */
void synth_ui_drop_shift0_edge(bool down);

/* ── Drone screen ────────────────────────────────────────────────────────
 * The drone synth (custompatches/drone_core). Active
 * when seq_state.ui_mode == UI_MODE_DRONE and no overlay is up. */
bool synth_ui_drone_is_active(void);
void synth_ui_drone_handle_encoder(long delta);
void synth_ui_drone_handle_button(void);
/* Cycle the drone's patch (hold+turn gesture on its screen). */
void synth_ui_drone_cycle_patch(int delta);

/* Chord-progression screen — active when seq_state.ui_mode == UI_MODE_PROG and no
 * overlay (menu/ADSR) is up.  Returns false if not active (caller should fall through). */
bool synth_ui_prog_is_active(void);
bool synth_ui_prog_handle_encoder(int delta);
bool synth_ui_prog_handle_button(void);
bool synth_ui_prog_add_entry(void);
bool synth_ui_prog_delete_entry(void);

/* DEV menu screen (CONFIG_SYNTH_DEV_MENU) — temporary controls / diagnostics.
 * Active when seq_state.ui_mode == UI_MODE_DEV and no overlay is up. */
bool synth_ui_dev_handle_encoder(int delta);
bool synth_ui_dev_handle_button(void);

/* FM/ALGO operator editor for the live SEQ_PATCH_FM_CUSTOM voice (see
 * custompatches/fm_voice.h). Active when seq_state.ui_mode == UI_MODE_FM and
 * no overlay is up; the handle/toggle calls return false and do nothing
 * otherwise. Two pages (ui_screen_fm.c): page 0 the operator graph and panel,
 * page 1 the selected operator's frequency and envelope.
 * toggle_mute flips the selected operator's audition mute (op_mute),
 * toggle_page ends link mode and flips the page, page() reads it for the
 * hint strip. step_algorithm is SHIFT+turn: the ALG row's step, ignored
 * while linking.
 *
 * Link mode (page 0 only): link_button is the Button 1 press. Not linking,
 * it starts with the selected operator as the source and the link cursor on
 * its box; linking, it applies the click rule (CONTROLS.md) to the box under
 * the link cursor, which the encoder moves. link_end leaves it (Button 3,
 * encoder click, SHOULDER). link_active is false off the screen or off page
 * 0, so state left over from leaving the screen never counts; link_button
 * discards it before deciding to start.
 * All UI/input task. */
bool    synth_ui_fm_is_active(void);
bool    synth_ui_fm_handle_encoder(int delta);
bool    synth_ui_fm_handle_button(void);
bool    synth_ui_fm_toggle_mute(void);
bool    synth_ui_fm_toggle_page(void);
uint8_t synth_ui_fm_page(void);
bool    synth_ui_fm_step_algorithm(int delta);
bool    synth_ui_fm_link_button(void);
bool    synth_ui_fm_link_active(void);
void    synth_ui_fm_link_end(void);

/* Custom wavetable editor (CONFIG_SYNTH_CUSTOM_WT) over the builder's
 * parameters (custompatches/wt_builder.h). Active when seq_state.ui_mode ==
 * UI_MODE_WT and no overlay is up; the calls return false and do nothing
 * otherwise. One tab is focused: a keyframe (A, M or B) or the scan tab. On
 * a keyframe the cursor walks its SHP, WID, BRT, SYN, PK, then HRM (the harmonic count; turning up raises it)
 * (ui_screen_wt.c) and handle_button toggles adjusting. On the scan tab the
 * encoder steps the displayed frame 0..63 (view only: no parameter and no
 * note changes), handle_button flips between that frame's waveform and its
 * harmonics, and copy/reset do nothing. next_keyframe (SHOULDER)
 * cycles the focus A -> M -> B -> scan -> A and keeps the cursor stop, the
 * adjusting state and the scan frame. copy_keyframe (Button 1)
 * copies the focused keyframe to the next one (A -> M, M -> B, B -> A),
 * nothing on HRM; reset_keyframe (Button 2) resets a focused A or B to the
 * saw, sets a focused M to the halfway blend of A and B, or the harmonic count to its
 * default on HRM. on_range() is true while the cursor is on HRM and
 * keyframe() returns the focused tab (0..2, 3 = scan), both for the hint
 * strip. All
 * UI/input task. */
bool    synth_ui_wt_is_active(void);
bool    synth_ui_wt_handle_encoder(int delta);
bool    synth_ui_wt_handle_button(void);
bool    synth_ui_wt_next_keyframe(void);
bool    synth_ui_wt_copy_keyframe(void);
bool    synth_ui_wt_reset_keyframe(void);
bool    synth_ui_wt_on_harmonics(void);
uint8_t synth_ui_wt_keyframe(void);

/* Mixer page over the mixer model (mixer.h): one row per source, a layer row
 * dives into its track rows. Active when seq_state.ui_mode == UI_MODE_MIXER
 * and no overlay is up; the calls return false and do nothing otherwise,
 * except that shift still records the hold. Two modes: LIST, where the
 * turn scrolls the rows, and PARAM, where the turn stays inside the cursor
 * row's quick cells (synth_ui/ui_mixer_quick.h).
 * handle_encoder: with `shift` (SHIFT held) steps the cursor row's fader by
 * 5 per detent in either mode, MAST included, on the overview's FADE row
 * the fade length (1, 2, 4, 8, 16, 32 bars, one per detent), on its LINK
 * row the active link group (A..C, clamped; page state, not persisted).
 * Otherwise LIST moves the cursor; PARAM selects among the row's cells
 * (clamped) or, while editing, steps the selected one. handle_button
 * (encoder click): LIST opens a layer row's track rows, on LINK clears
 * every link (mixer_clear_links()), nothing on other rows; PARAM toggles
 * editing of the selected cell. button1 flips the cursor row's mixer mute
 * (nothing on MAST or a settings row). button2 toggles LIST <-> PARAM;
 * nothing on a row without quick cells; entering selects the first cell,
 * not editing. fade starts or turns around the cursor row's fade
 * (mixer_fade_toggle(), MAST included, nothing on a settings row). link
 * puts the cursor source in the active link group, or takes it out when it
 * is already there (nothing on a settings row). back leaves
 * the track rows for the overview on the row they were opened from, in
 * LIST mode, and returns true; false (nothing done) outside a dive, so
 * the caller falls through. shift records SHIFT for the view (the bar
 * inverts while held); call it on every SHIFT press and release. shoulder
 * opens the menu on its main list from anywhere on the page; an open dive
 * stays. Controls: CONTROLS.md. All UI/input task. */
bool    synth_ui_mixer_is_active(void);
bool    synth_ui_mixer_handle_encoder(int steps, bool shift);
bool    synth_ui_mixer_handle_button(void);
bool    synth_ui_mixer_button1(void);
bool    synth_ui_mixer_button2(void);
bool    synth_ui_mixer_fade(void);
bool    synth_ui_mixer_link(void);
bool    synth_ui_mixer_back(void);
bool    synth_ui_mixer_shift(bool held);
bool    synth_ui_mixer_shoulder(void);

/* Global-FX reassert after a patch load (every Juno patch ends with global
 * EQ/chorus commands) is declared in amy_fx.h - include that header. */

/* Accessors for the module-private UI state: seq_state is static in
 * synth_ui.c, so other modules read through these rather than the struct. */
uint16_t seq_get_bpm(void);
uint8_t  seq_get_active_layer_idx(void);

/* ── ADSR editor ─────────────────────────────────────────────────────────────
 * Hooks for the reusable graph_popup widget, called from the gesture
 * dispatcher; the pop-up state and U8g2 plumbing stay inside the synth_ui
 * module. */

/* True while the ADSR editor overlay is open. */
bool synth_ui_adsr_is_active(void);

/* Open the curve editor seeded from the current melodic ADSR envelope. */
void synth_ui_adsr_open_envelope(void);

/* SHIFT+0 solo chord (the gesture dispatcher). A press toggles the solo of
 * the screen's voice - the selected track of the active layer on the SEQ
 * screen, the arp on the ARP screen - and a long press clears every solo
 * (sequencer_core_clear_all_solos()). Solo semantics: sequencer_core.h,
 * "Per-track mute / solo". Shows a timed SOLO banner on that screen. Core 0
 * input path only. */
void synth_ui_seq_solo_chord(bool long_press);
void synth_ui_arp_solo_chord(bool long_press);

/* Route input to the pop-up while it is active. Each returns true if the
 * pop-up consumed the event (caller should then skip normal sequencer input).
 * synth_ui_adsr_handle_button(is_long): is_long=true => long-press/cancel. */
bool synth_ui_adsr_handle_encoder(long delta);
bool synth_ui_adsr_handle_button(bool is_long);

/* Commit the current edits and close the editor. Distinct from
 * synth_ui_adsr_handle_button(true), which discards. */
bool synth_ui_adsr_close_commit(void);

/* Cycle the ADSR editor's MY_BUTTON_2 sub-modes: the encoder adjusts the
 * target's amplitude trim (0..1), the layer swing, or an envelope routing
 * depth (PIT/CUT/DRV/MIX) instead of moving ADSR points; which stops exist
 * for a target is decided in ui_editors.c. Committed on close (confirm),
 * reset on every open. */
void synth_ui_adsr_toggle_amp_mode(void);

/* Flip the sign of the depth the target stop is editing, on either envelope
 * page. No-op with no stop up and at 0.0 depth. */
void synth_ui_adsr_flip_depth_polarity(void);

/* Cycle the shown EG's curve type Normal->Linear->DX7->TrueExp (AMY eg_type
 * 0..3). Applies to AMY immediately, honoring the current apply scope. */
void synth_ui_adsr_cycle_eg_type(void);

/* ── Duck shape graph (Dynamics page -> Shape) ───────────────────────────────
 * The duck's depth, attack, hold and release (bus_dyn.h) as a curve over
 * whole beats at the current tempo, on the ADSR editor's widget. Opened over
 * the menu from the Dynamics page's Shape row; on close the page shows again
 * on that row. Every point step writes its field through bus_dyn_set_duck at
 * once; the graph keeps no copy of the shape beyond the four values held at
 * open for cancel. Gesture-dispatcher context (encoder and button tasks),
 * as the Dynamics rows. */
bool synth_ui_duck_is_active(void);
/* Encoder: in selection moves between the A, H and R points; adjusting, steps
 * the point's segment time (attack 1 ms, hold and release 10 ms strides,
 * about 8 % per detent above them) or, on A in its level axis, the depth by
 * 1 dB per detent. Short press (is_long false): the widget's select ->
 * adjust cycle, through both axes on A. Long press: restores the four values
 * held at open and closes. Both return false while the graph is closed. */
bool synth_ui_duck_handle_encoder(long delta);
bool synth_ui_duck_handle_button(bool is_long);
/* Close keeping the values (they are already written). False while closed. */
bool synth_ui_duck_close_commit(void);

/* ── Filter editor (per-synth LPF/HPF/BPF/LPF24 curve editor) ─────────────── */
bool synth_ui_filter_is_active(void);
void synth_ui_filter_open(void);
bool synth_ui_filter_handle_encoder(long delta);
bool synth_ui_filter_handle_button(bool is_long);
bool synth_ui_filter_close_commit(void);

/* Toggle the filter on/off. No-op when closed. */
void synth_ui_filter_toggle_enabled(void);

/* ── LFO editor (per-track tempo-synced modulator) ─────────────────────────
 * The third tab in the ADSR -> Filter -> LFO -> DIST cycle (voice_editor_cycle):
 * an LFO1 page, plus an LFO2 page while LFO2 is open. Opens on LFO1. */
bool synth_ui_lfo_is_active(void);
void synth_ui_lfo_open(void);
bool synth_ui_lfo_handle_encoder(long delta);
bool synth_ui_lfo_handle_button(bool is_long);
bool synth_ui_lfo_close_commit(void);

/* Button 1: toggle the shown page's LFO on/off (the EN chip's toggle).
 * No-op when closed. */
void synth_ui_lfo_toggle_enabled(void);

/* Button 2: open or collapse LFO2. On the LFO1 page a collapsed LFO2 opens
 * (and turns on, its fields kept) and the page stays; an open one collapses.
 * On the LFO2 page it commits and collapses LFO2 and returns to LFO1.
 * Collapse is release to patch (SEQ_VP_GROUP_LFO2). No-op when closed or
 * where LFO2 is unavailable (a patch without a target map). */
void synth_ui_lfo_button2(void);

/* ── Distortion editor (per-target waveshaper: CLIP / FOLD / CRUSH) ────────
 * The fourth tab in the same cycle. Type OFF is the bypass, so there is no
 * separate enable gesture. Applies to whatever the target's base osc is,
 * patch-backed or wave-backed alike. */
bool synth_ui_dist_is_active(void);
void synth_ui_dist_open(void);
bool synth_ui_dist_handle_encoder(long delta);
bool synth_ui_dist_handle_button(bool is_long);
bool synth_ui_dist_close_commit(void);

/* Flip the selected row between its own voice block and the layer's shared
 * one (block semantics: sequencer_core.h). The open ADSR/filter/LFO/DIST
 * editor commits its pending edits to the departing block, the engine
 * re-pushes the row, and the editor re-seeds from the block now selected.
 * Returns true when an editor over a melodic row was active; ARP/DRONE/LIVE
 * have no track scope and drum layers no layer block. */
bool synth_ui_toggle_editor_source(void);

/* Hand the open editor's tab (EG0 or EG1 page, filter, LFO1 or LFO2 page,
 * DIST) back to the patch: the group's authored flag is cleared on the block
 * the row reads, the layer reloads so the patch's own values sound, and the
 * editor re-seeds showing the P badge (released LFO2 is collapsed, so the
 * editor re-seeds on LFO1). Same gating as the flip. */
bool synth_ui_editor_release_to_patch(void);

/* Cycle ADSR (EG0, EG1) -> Filter -> LFO (LFO1, LFO2 while open) -> DIST ->
 * ADSR. Commits the departing editor or page and opens the next. */
void voice_editor_cycle(void);

/* ── Step Trig editor (per-step pitch / probability / ratchet / conditional) ─
 * Full-screen popup addressed by the sequencer grid's own cursor (active layer
 * / selected track / selected step). Opened and closed from the gesture
 * dispatcher's SHIFT+2 chord; input model in ui_screen_stepedit.c. */
bool synth_ui_stepedit_is_active(void);
void synth_ui_stepedit_open(void);
void synth_ui_stepedit_close(void);
bool synth_ui_stepedit_handle_encoder(long delta);
bool synth_ui_stepedit_handle_button(void);

/* ── Ratchet grid (Step Trig -> Ratchet) ─────────────────────────────────────
 * The Step Trig step's ratchet hits on a tick lane: columns are the ticks
 * inside the step, rows the pitch offset. Opened by a click on the popup's
 * Ratchet row, closed back to the popup. Every edit is written at once
 * through sequencer_core_set_step_ratchet_hits() with the whole edited list,
 * read back from the core before each edit; a refused edit flashes the
 * cursor. Gesture-dispatcher context (encoder and button tasks), as Step
 * Trig.
 *
 * is_active: open and Step Trig active (synth_ui_stepedit_is_active()), so
 * whatever hides or closes Step Trig hides or closes the grid too.
 * open: no-op unless Step Trig is active; cursor on the first hit's column.
 * handle_encoder: without shift moves the cursor column (clamped 0..11);
 * with shift steps the pitch of the hit under the cursor by 1 per detent,
 * clamped to +/-SEQ_RHIT_PITCH_MAX (no hit there: refused).
 * handle_button / handle_shoulder: add a pitch-0 hit at the cursor or remove
 * the hit there. Adding is refused at SEQ_MAX_RATCHET hits or when a
 * neighbour is closer than SEQ_RHIT_MIN_GAP, removing when it is the last
 * hit. The two bool calls return false while the grid is closed. */
bool synth_ui_ratchet_is_active(void);
void synth_ui_ratchet_open(void);
void synth_ui_ratchet_close(void);
bool synth_ui_ratchet_handle_encoder(long steps, bool shift);
bool synth_ui_ratchet_handle_button(void);
void synth_ui_ratchet_handle_shoulder(void);

/* ── Ball drop segment popup (per-segment pitch offset / velocity) ─────────
 * Full-screen popup for the segment on the drop cursor's cell, addressed by
 * that cell (col, row), never by segment index. Opened and closed from the
 * gesture dispatcher's SHIFT+2 chord; controls in CONTROLS.md. UI input task
 * only.
 *
 * is_active: true while the popup is open on a cell that still holds a
 * segment, seq_state.ui_mode == UI_MODE_DROP and no menu is open. Side
 * effect: when the popup is open but that condition fails, the call closes it
 * and returns false, so leaving the screen (or removing the segment) never
 * brings the popup back on a later visit.
 *
 * open: call from the dispatcher while the drop screen is the active view.
 * Silent no-op unless the drop cursor is on a cell (not a header field) that
 * holds a segment; otherwise the popup is active on that cell, PITCH
 * selected, not editing, and the next frame redraws.
 *
 * handle_button: the encoder click, toggles adjust mode. handle_encoder: not
 * adjusting, the sign of `delta` moves the field cursor (wrapping over the
 * two rows); adjusting, its magnitude counts: pitch +-1 semitone per detent,
 * velocity +-5 points, clamped to the drop_seg_t ranges and stored through
 * drop_set_seg(). Closes when the segment is gone. Both return false while
 * the popup is closed. */
bool synth_ui_dropseg_is_active(void);
void synth_ui_dropseg_open(void);
void synth_ui_dropseg_close(void);
bool synth_ui_dropseg_handle_encoder(long delta);
bool synth_ui_dropseg_handle_button(void);

/* ─── View precedence - the single source of truth ──────────────────────
 * synth_ui_active_view() is the ONLY place the "which screen/overlay is
 * showing" precedence lives. Every consumer (draw, hint strip, both gesture
 * dispatcher entry points, ui_view_table[]) resolves once and dispatches on
 * the result, so input and draw can never disagree.
 *
 * Order (high to low): FILTER > LFO > DIST > RATCHET > STEPEDIT > DROP_SEG >
 * ADSR > DUCK > MENU > mode-tail. The first nine are the input-capturing overlays
 * (UI_VIEW_IS_OVERLAY); the mode-tail comes from seq_state.ui_mode when no
 * overlay is up. */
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

/* True for the nine leading overlays, which capture encoder/button input
 * outright ahead of any mode screen. */
#define UI_VIEW_IS_OVERLAY(v)  ((v) <= UI_VIEW_MENU)

ui_view_id_t synth_ui_active_view(void);

#ifdef __cplusplus
}
#endif
