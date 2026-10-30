#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── App-side wavetable bank ──────────────────────────────────────────────
 * Wavetables generated from Vital exports (custompatches/wavetables/, one
 * header per table, enumerated by manifest.inc) and served to AMY's WAVETABLE
 * oscillator as memory presets: each table is copied from flash rodata into
 * a pcm_load() buffer once at init, under a preset number of its own. AMY
 * resolves memory presets before its built-in ROM map, so the bank extends
 * the five vendored tables without touching the AMY header.
 *
 * Patch numbers: the bank owns SEQ_PATCH_WAVETABLE_APP_BASE ..
 * SEQ_PATCH_WAVETABLE_APP_MAX (sequencer_core.h); slots past the table count
 * are permanent holes the browse domains skip. It also resolves
 * SEQ_PATCH_WAVETABLE_CUSTOM, whose table the builder (wt_builder.h) owns.
 *
 * Execution context: init on app_main after amy_start() (pcm_init() empties
 * the memory-preset list, so nothing loaded earlier survives) and before any
 * task can apply a patch. The lookups are lock-free reads of init-time
 * state, callable from the UI/button tasks; never from the render task. */

/* Memory-preset numbers: above AMY's ROM map (24 entries incl. the vendored
 * wavetables) and below the gamma9001 drum base (256), a band nothing else
 * loads into. The bank takes one per app slot; the custom-wavetable builder
 * (wt_builder.h) takes the next one, 40. WT_BUILDER_PRESET needs
 * sequencer_core.h where it is used. */
#define WT_BANK_PRESET_BASE 32u
#define WT_BUILDER_PRESET   (WT_BANK_PRESET_BASE + SEQ_PATCH_WAVETABLE_APP_SLOTS)

/* Number of tables built into this firmware (0 when AMY_WAVETABLE is off). */
uint8_t wavetable_bank_count(void);

/* Load every table into AMY as a memory preset. A table that fails to
 * allocate is logged and left unloaded; its patch then falls back to the
 * first vendored table so the slot still sounds. */
void wavetable_bank_init(void);

/* AMY preset number to set alongside wave=WAVETABLE for `patch`, for both the
 * vendored range (SEQ_PATCH_WAVETABLE_BASE..MAX), the app range and the
 * custom table. Returns the first vendored table for anything outside those,
 * for an app slot that is empty or failed to load, and for the custom table
 * while the builder is unavailable. */
uint16_t wavetable_bank_preset_for_patch(uint16_t patch);

/* Display name ("Wavetable: <label>") for an app-range patch or the custom
 * table, NULL for any other number or an empty slot. Static storage, valid
 * forever. */
const char *wavetable_bank_patch_name(uint16_t patch);

/* ── Pitch ladders (amy.h, pcm_wavetable_ladder_*) ──────────────────────────
 * A wavetable preset carries its band-limited rungs only while a synth uses
 * it. Every owner that builds a synth on a wavetable preset (vendored, bank
 * or custom) acquires that preset before the build's events are sent, and
 * releases the one it played after the build that moved it off has sent
 * its events. Counts are per preset number.
 *
 * acquire: the first user (count 0 -> 1) builds the four rungs in one call
 * on the calling task, about 350 ms of blocking per new 64-frame preset on
 * the S3 at 240 MHz, linear in frames (on a preset that already has them,
 * the builder's, they are rewritten in place). A preset still retiring (below) keeps its rungs and builds
 * nothing. A ladder that fails to build (no RAM, no table) is logged once per
 * acquire; the preset stays playable from its base table.
 *
 * release: the last user leaving (1 -> 0) puts the preset on a retire list;
 * wavetable_bank_service() frees its rungs once it has been retired for
 * 200 ms, so a patch switched back within that keeps them without a rebuild.
 * A block rendered after the free plays the base table. The builder's preset
 * (WT_BUILDER_PRESET) never retires: its rungs live with its table and are
 * rebuilt in place (wt_builder.h). Releasing a preset with no users does
 * nothing.
 *
 * Execution context: acquire and release run on the tasks that apply
 * patches (UI, button and seq_ui tasks), the service on the seq_ui task
 * every wake; never the render task or an ISR. Acquire and the service take
 * AMY's render lock to publish or free a ladder (a wait of up to one render
 * block), so neither may be called with amy_queue_lock held. All four are
 * no-ops when AMY_WAVETABLE is off. */
void wavetable_bank_ladder_acquire(uint16_t preset);
void wavetable_bank_ladder_release(uint16_t preset);
void wavetable_bank_service(void);

#ifdef __cplusplus
}
#endif
