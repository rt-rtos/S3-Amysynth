#pragma once
#include <stdatomic.h>

/* Public and standard headers — order mirrors original sequencer_core.c includes */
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
#include "seq_defaults.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "diag_heap.h"
#include <string.h>
#include <math.h>
#include "freertos/semphr.h"
#include "amy_fx.h"   /* synth_ui_fx_reassert() - avoids u8g2/display headers */
#include "patch_cycle.h"

/* Private config — included after sdkconfig.h so CONFIG_* are resolved first */
#include "seq_core_config.h"

/* ── Logging tag — static per TU, one copy each, no ODR conflict ────── */
static const char * const TAG = "seq_core";

/* ── External dependency ─────────────────────────────────────────────── */
extern uint32_t sequencer_ticks(void);

/* ── Shared step math (single owners) ── */

/* Which step the playhead sits on for `layer` at `ticks`: position within the
 * layer's loop (counted from the bar baseline, sequencer_core_loop_pos)
 * divided by ticks-per-step. Returns 0 for an empty (num_steps == 0) layer;
 * callers that must SKIP such a layer keep their own num_steps guard. */
static inline uint8_t seq_playhead_step(const seq_layer_t *layer, uint32_t ticks)
{
    uint32_t bar_ticks = (uint32_t)layer->num_steps * SEQ_TICKS_PER_STEP;
    if (bar_ticks == 0) return 0;
    return (uint8_t)(sequencer_core_loop_pos(ticks, bar_ticks) / SEQ_TICKS_PER_STEP);
}

/* Swing: delay ODD 16th-steps by swing_pct% of one step so off-beats land late.
 * Pure function of step index + swing_pct, expressed in ticks, so the schedule
 * stays beat-locked and tempo-independent (same as the drone stutter-grid swing
 * in drone_core.c). Integer math only: shared by the Core-0 plain emit path
 * (sequencer_emit_step) and the render-task trig service.
 * swing_pct is clamped to SEQ_SWING_MAX (<100), so the offset is always a
 * fraction of one step and never crosses into the next. */
static inline uint32_t sequencer_step_swing_offset(const seq_layer_t *layer,
                                                   uint8_t step)
{
    if ((step & 1u) == 0u || layer->swing_pct == 0) return 0;
    return SEQ_SWING_TICKS(layer->swing_pct);
}

/* The layer gate in ticks for the plain (non-subdivided) trig of `step`, before
 * the cut at the row's next trig (seq_step_hold_ticks applies that cut).
 * SEQ_GATE_HOLD has no own length and returns UINT32_MAX. Up to 100%, off-beat
 * 8ths are shortened a touch so accented downbeats feel legato while
 * in-between notes detach. */
static inline uint32_t seq_step_gate(const seq_layer_t *layer, uint8_t step)
{
    if (layer->gate_pct == SEQ_GATE_HOLD) return UINT32_MAX;
    /* Note-hold is a per-layer % of the step (the Layer page's Gate row),
     * rounded pct->ticks. The off-beat shortening is melodic phrasing, so drum
     * hits keep the plain gate. */
    uint32_t gate = ((uint32_t)SEQ_TICKS_PER_STEP * layer->gate_pct + 50u) / 100u;
    if (layer->gate_pct <= 100u && layer->type != SEQ_LAYER_DRUM &&
        (step % 2) == 1 && gate > 2) {
        gate -= 2;
    }
    if (gate < 1) gate = 1;   /* never zero — the note must sound */
    return gate;
}

/* Ticks in one period of `track`: the layer's loop, times the row's repeat
 * rate (a repeat_rate=N row plays its first loop and is silent for N-1). */
static inline uint32_t seq_track_period(const seq_layer_t *layer, uint8_t track)
{
    uint32_t rr = (layer->repeat_rate[track] >= SEQ_REPEAT_2)
                  ? (uint32_t)layer->repeat_rate[track] : 1u;
    return (uint32_t)layer->num_steps * SEQ_TICKS_PER_STEP * rr;
}

/* Note-on tick of the plain trig of `step` within `period`. +1 so tick 0 stays
 * reserved (AMY treats tick 0 as "clear"). Two per-step offsets fold in: swing
 * (odd steps later) and the signed micro-timing nudge. A negative nudge on an
 * early step can land before the bar origin, so the result is wrapped into the
 * tail of the loop window (a late "drag"). */
static inline uint32_t seq_step_tick_on(const seq_layer_t *layer, uint8_t track,
                                        uint8_t step, uint32_t period)
{
    int32_t  tick_on_s  = (int32_t)(1 + step * SEQ_TICKS_PER_STEP)
                        + (int32_t)sequencer_step_swing_offset(layer, step)
                        + (int32_t)layer->step_nudge[track][step];
    while (tick_on_s < 1) tick_on_s += (int32_t)period;
    uint32_t tick_on    = (uint32_t)tick_on_s % period;
    if (tick_on == 0) tick_on = 1;
    return tick_on;
}

/* Note-hold in ticks for the n==1 trig of `step` on `track`: seq_step_gate cut
 * to end at least one tick before the row's next active step fires (contract:
 * the sequencer_core.h gate comment), never below 1. Shared by
 * sequencer_emit_step() and the ratchet n==1 path so the two cannot drift.
 * Defined in seq_core_engine.c; called from the UI task and the trig pump task,
 * reading the layer fields live like the rest of the trig path. */
uint32_t seq_step_hold_ticks(const seq_layer_t *layer, uint8_t track, uint8_t step);

/* Row whose entry a per-row default table (sized SEQ_TRACKS_DEFAULT) supplies
 * for `track`: its own, or the last one for the rows above the default
 * count. */
static inline uint8_t seq_default_row(uint8_t track)
{
    return (track < SEQ_TRACKS_DEFAULT) ? track : (uint8_t)(SEQ_TRACKS_DEFAULT - 1);
}

/* ── Private types ───────────────────────────────────────────────────── */

/* Global chord progression (internal representation) */
typedef struct {
    uint8_t      root;           /* chromatic pitch class 0-11 */
    chord_type_t chord_type;
    uint8_t      duration_bars;  /* 1 / 2 / 4 / 8 / 16 */
} chord_prog_entry_t;

typedef struct {
    chord_prog_entry_t entries[CHORD_PROG_MAX_ENTRIES];
    uint8_t            count;
    uint8_t            current;
    uint32_t           entry_start_bar; /* bars_elapsed when current entry began */
    bool               enabled;
    /* Launch quantization: hold deferred chord applies until the next bar line
     * while playing (false = apply immediately). */
    bool               apply_at_bar;
} chord_progression_t;

/* Editor live-preview slot; seqlock and contract at s_preview in seq_core_lfo.c. */
typedef struct {
    bool         active;
    uint8_t      li, tr;
    bool         filter_valid;
    seq_filter_t filter;
    bool         lfo_valid;
    seq_lfo_t    lfo;
    bool         lfo2_valid;
    seq_lfo_t    lfo2;
} melodic_preview_t;

/* ── Shared state — defined (non-static) in the owning .c file ───────── */

/* Owned by seq_core_state.c. Storage is behind a pointer so
 * CONFIG_SEQ_STATE_IN_PSRAM can place the table in PSRAM: static array when
 * off, allocated in sequencer_core_init() when on. Valid (non-NULL) from
 * sequencer_core_init() onward; before that s_num_layers == 0 keeps every
 * reader out of the table. Task context only - never ISR. */
extern seq_layer_t   *s_layers;
extern uint8_t        s_num_layers;
extern bool           s_playing;
/* Freeze horizon (sequencer_core_freeze_set): set from the UI task, read on
 * the render task by the trig engine. */
extern _Atomic uint32_t s_freeze_tick;
extern _Atomic bool     s_freeze_set;
static inline bool seq_freeze_blocks(uint32_t now_ticks)
{
    if (!atomic_load_explicit(&s_freeze_set, memory_order_acquire)) return false;
    return (int32_t)(now_ticks - atomic_load_explicit(&s_freeze_tick, memory_order_relaxed)) >= 0;
}
/* Pump-task side of sequencer_core_freeze_release_enqueue(). */
void sequencer_core_freeze_release_apply(void);
extern uint8_t        s_next_melodic_synth;
/* Global melodic patch DEFAULT, NOT an authoritative global. The patch setters
 * (layer and per-track) write it as a side-effect so the display fallback
 * tracks the last-touched layer. Readers must treat s_layers[i].track_patch[]
 * as the per-row truth - this is only the seed for new layers plus the display
 * fallback. */
extern uint16_t       s_melodic_patch;
extern volatile bool  s_layers_mutating;      /* guards delete_layer's compaction vs. the tick */
extern volatile bool  s_transport_mutating;   /* guards set_playing()'s transition vs. the tick */
extern bool           s_silent_run;           /* this run started silent (sequencer_core_set_silent_start) */

/* Owned by seq_core_engine.c */
extern uint8_t        s_cached_step[];
extern uint8_t        s_track_source_note[][SEQ_TRACKS];
extern uint32_t       s_bar_baseline;
/* Last PLAIN (non-sentinel) source note per track: the fallback when the chord
 * slot a track references is deleted. Runtime only; 0 = unset, in which case
 * the fallback is C4. */
extern uint8_t        s_track_prev_plain[][SEQ_TRACKS];

/* Owned by seq_core_synth.c */
extern seq_drum_engine_t s_drum_engine;
/* Boot-default drum pitch for a track: the boot bank's (808 ROM) ear-tuned
 * notes[]. Single source with the bank selector's re-seed path. */
uint8_t sequencer_drum_default_note(uint8_t track);
/* Per-track voice count last pushed to each melodic row's synth; shifted by
 * delete_layer alongside s_track_source_note. */
extern uint8_t        s_voices_applied[][SEQ_TRACKS];

/* Owned by seq_core_tempo.c */
extern uint16_t       s_bpm;
extern quantizer_state_t s_quantizer;

/* Owned by seq_core_lfo.c */
extern float          s_lfo_phase[][SEQ_TRACKS];
extern float          s_lfo_hz[][SEQ_TRACKS];
extern float          s_lfo_rnd[][SEQ_TRACKS];
extern uint32_t       s_lfo_rng_state;
#if CONFIG_SEQ_LFO_SHARED
/* Shared LFO synth (lfo_bank.h) a melodic row holds a reference to;
 * LFO_BANK_NONE = none. Parallel to s_lfo_hz: compacted by delete_layer.
 * s_lfo2_synth is the same for the row's LFO2 (mod slot 0). */
extern uint8_t        s_lfo_synth[][SEQ_TRACKS];
extern uint8_t        s_lfo2_synth[][SEQ_TRACKS];
#endif
/* The active editor-preview slot and its seqlock generation (odd = writer mid-update). */
extern melodic_preview_t s_preview;
extern volatile uint32_t s_preview_gen;

/* Owned by seq_core_progression.c */
extern chord_progression_t s_prog;
/* Boot state of s_prog and the generator settings, from their fallback
 * defaults (seq_prog_params_defaults(), prog_gen_params_defaults()).
 * sequencer_core_init() only. */
void seq_progression_init(void);
extern volatile bool  s_prog_apply_pending;
extern volatile bool  s_prog_apply_immediate;

/* Owned by seq_core_trig.c */
extern int32_t  s_layer_loop_count[];              /* MAX_LAYERS   */
extern uint8_t  s_layer_last_step[];                /* MAX_LAYERS, 0xFF = unseen */
extern bool     s_track_last_played[][SEQ_TRACKS];  /* MAX_LAYERS x SEQ_TRACKS */

/* ── Private function declarations — all defined non-static in owning .c ─ */

/* From seq_core_engine.c */
void     sequencer_emit_step(uint8_t layer_idx, uint8_t track, uint8_t step);
/* sequencer_emit_step for every step of one row: an edit that adds, removes or
 * moves a trig changes its neighbours' note-offs (seq_step_hold_ticks). */
void     sequencer_emit_track(uint8_t layer_idx, uint8_t track);
void     sequencer_emit_clear_tag(uint32_t tag);
void     sequencer_resync_layer(uint8_t layer_idx);
void     sequencer_clear_layer_tags(uint8_t layer_idx);
/* Cancel one track's plain step pairs and its preview pairs (plain and chord
 * tones). The trig engine's one-shots: sequencer_core_trig_clear_track(). */
void     sequencer_clear_track_tags(uint8_t layer_idx, uint8_t track);
void     sequencer_refresh_melodic_layers(bool preview);
uint32_t sequencer_bars_elapsed(void);
/* Bars elapsed as they will read ahead_ticks from now. */
uint32_t sequencer_bars_elapsed_ahead(uint32_t ahead_ticks);

/* From seq_core_engine.c - chord expansion shared with seq_core_trig.c.
 * seq_track_fire_notes resolves what a stored (possibly sentinel) note fires:
 * 1 plain note (moved by the row transpose on a ROOT-follow row), or n
 * transposed and clamped chord tones. Returns the tone count; 0 = undefined
 * chord slot, fire nothing. track < SEQ_TRACKS. sequencer_chord_transpose_root
 * is the progression offset: `root` relative to entry 0's root while the
 * progression is enabled and the layer is in chord mode, else 0.
 * sequencer_row_transpose is that offset under the row's follow mode
 * (seq_follow_t: CHORD raw, ROOT folded to -6..+5, OFF 0).
 * seq_track_fire_notes_root takes the chord root explicitly instead of the
 * layer's live one (a decorated step resolved ahead of a chord change); same
 * obligations and guarantees otherwise. */
uint8_t seq_track_fire_notes(const seq_layer_t *layer, uint8_t track,
                             uint8_t stored_note, uint8_t out[SEQ_CHORD_MAX_NOTES]);
uint8_t seq_track_fire_notes_root(const seq_layer_t *layer, uint8_t track,
                                  uint8_t stored_note, uint8_t root,
                                  uint8_t out[SEQ_CHORD_MAX_NOTES]);
int     sequencer_chord_transpose_root(const seq_layer_t *layer, uint8_t root);
int     sequencer_row_transpose(const seq_layer_t *layer, uint8_t track, uint8_t root);

/* From seq_core_synth.c */
void      sequencer_configure_synth(uint8_t layer_idx);
/* sequencer_configure_synth for the first `rows` rows instead of num_tracks:
 * builds a row before num_tracks exposes it to the tick. */
void      sequencer_configure_synth_rows(uint8_t layer_idx, uint8_t rows);
/* Drum row `dst` takes row `src`'s PCM preset and mode (core-side store). */
void      seq_drum_copy_row_sound(uint8_t layer_idx, uint8_t dst, uint8_t src);
void      sequencer_kill_synth_voices(uint8_t synth_id);
/* Free a synth slot's voices and oscs in AMY (num_voices = 0); the slot is
 * rebuilt by the next configure that covers it. */
void      sequencer_release_synth(uint8_t synth_id);
/* Chord-aware per-track voice count: layer->num_voices, widened to the chord
 * tone count while the track's base note is a chord sentinel. Every melodic
 * patch-apply site must consult it so the widened count survives reloads. */
uint8_t   seq_track_num_voices(const seq_layer_t *layer, uint8_t track);
/* True when any melodic track's needed voice count differs from what its
 * synth was last configured with (chord assigned/removed or slot resized). */
bool      sequencer_layer_voices_stale(uint8_t layer_idx);
/* Clear schedule -> configure synth -> resync: the patch-cycling path, reused
 * for chord voice-count changes under the same ringing discipline. */
void      sequencer_reconfigure_layer_paused(uint8_t layer_idx);
/* Push the layer's glide (portamento_ms) to every row synth. AMY clears
 * portamento_alpha on osc reset, so reassert on every voice rebuild. */
void      sequencer_core_push_melodic_portamento(uint8_t layer_idx);
seq_env_t *seq_layer_env(uint8_t layer_idx, uint8_t track);
seq_env_t *seq_layer_env1(uint8_t layer_idx, uint8_t track);
/* The voice block (layer, track) currently reads AND edits (source selector:
 * sequencer_core.h). Every push, service and editor path resolves through
 * here; only amp_trim, the drum bank seeding and the project store touch the
 * blocks directly. Out-of-range indices clamp to 0. */
voice_params_t *seq_track_vp(uint8_t layer_idx, uint8_t track);

/* LFO / push layout for one melodic track: sequencer_core_voice_layout() for
 * the row's patch, AS-BUILT unison copy count and stereo flag. Every per-track
 * osc-addressed consumer (LFO wiring, BPM refresh, filter and dist pushes)
 * resolves through this. Returns false for rows that are not wave-topology
 * or out of range. */
bool seq_track_voice_layout(uint8_t layer_idx, uint8_t track,
                            seq_voice_layout_t *out);
/* Effective unison copy count the track's synth is built with (1 = none). */
uint8_t seq_track_unison_copies(uint8_t layer_idx, uint8_t track);

/* From seq_core_env.c */
void sequencer_configure_melodic_envelope_track(uint8_t layer_idx, uint8_t track);
void sequencer_configure_melodic_envelope1_track(uint8_t layer_idx, uint8_t track);
/* One EG1 breakpoint set to every osc of the row that can carry a filter-env rail. */
void melodic_eg1_push(uint8_t layer_idx, uint8_t track, const seq_env_t *env);

/* From seq_core_filter.c */
void sequencer_configure_melodic_filter_track(uint8_t layer_idx, uint8_t track);
/* One filter config (stored or an editor's scratch) to a row's AMY synth. */
void melodic_filter_apply(uint8_t layer_idx, uint8_t track, const seq_filter_t *f);
/* A committed filter edit on a stored row, re-emitting a wavetable row. */
void melodic_filter_commit_track(uint8_t layer_idx, uint8_t track);

/* From seq_core_editors.c */
/* The row's SILENT-head osc mask, 0 for a flat (broadcast / base osc) layout. */
uint8_t melodic_heads_mask(uint8_t layer_idx, uint8_t track);
/* EG routing depths: into a pending event, DRIVE/MIX alone to osc 0, SCAN per osc in `mask`. */
void filter_push_eg_depths(amy_event *e, bool own, const seq_filter_t *f);
void dist_push_eg_depths(uint8_t synth, bool own, const seq_filter_t *f);
void scan_push_eg_depths(uint8_t synth, uint8_t mask, bool own,
                         const seq_filter_t *f);
/* Run `push` on every row reading (layer_idx, track)'s voice block. */
void melodic_push_peers(uint8_t layer_idx, uint8_t track,
                        void (*push)(uint8_t, uint8_t));
/* Log tag naming the block a row's commit landed in ("layer" / "track"). */
const char *melodic_vp_where(uint8_t layer_idx, uint8_t track);

/* Resting wavetable scan position for a filter block's EG -> SCN routing:
 * 0.0 when any routed depth is positive, 1.0 when every one is negative,
 * 0.5 unrouted. The single home of that rule: scan_push_eg_depths() sends it
 * as the synth-wide baseline and seq_track_frame_duty() uses it for Auto.
 * Pure; any task. */
float seq_scan_rest(const seq_filter_t *f);

/* The duty constant (frame position, 0..1) a note-on of (track, step) carries,
 * for amy_helpers_note_send_duty(): AMY_UNSET_FLOAT when the track's patch is
 * not a wavetable patch (sequencer_core_is_wavetable_patch); else the step's
 * frame lock, else the track's wt_frame, else (Auto) seq_scan_rest() of the
 * row's resolved voice block. Lock and track values v = 1..64 map to
 * (v - 1) / 63. A step >= SEQ_MAX_STEPS skips the lock. Pure read of `layer`;
 * any Core-0 task that may read s_layers (emit, trig pump). */
float seq_track_frame_duty(const seq_layer_t *layer, uint8_t track, uint8_t step);

/* From seq_core_dist.c */
void sequencer_configure_melodic_dist_track(uint8_t layer_idx, uint8_t track);
/* One dist block (stored or an editor's scratch) where the row's layout carries the stage. */
void melodic_dist_apply(uint8_t layer_idx, uint8_t track, const seq_dist_t *d);

/* From seq_core_lfo.c */
void sequencer_configure_melodic_lfo(uint8_t layer_idx, uint8_t rows);
void melodic_lfo_refresh_native_freq(void);
/* Release every row's shared-LFO references of a layer (s_lfo_synth and
 * s_lfo2_synth back to LFO_BANK_NONE). Sends no AMY event. No-op without
 * CONFIG_SEQ_LFO_SHARED. */
void melodic_lfo_bank_drop_layer(uint8_t layer_idx);
/* The same for one row (both references of [layer_idx][track] back to LFO_BANK_NONE),
 * for a row whose synth goes away (layer shrink). Sends no AMY event; UI task
 * (the layers applier). No-op without CONFIG_SEQ_LFO_SHARED. */
void melodic_lfo_bank_drop_row(uint8_t layer_idx, uint8_t track);
/* Re-point the preview slot at (li, tr); caller holds the write side (odd s_preview_gen). */
void preview_slot_touch(uint8_t li, uint8_t tr);
/* An explicit LFO1 struct to the row's engine state, store untouched. */
void melodic_lfo_apply_runtime(uint8_t layer_idx, uint8_t track,
                               const seq_lfo_t *lfo);
/* The LFO (idx 0 = LFO1, 1 = LFO2) the row runs: preview, else stored while authored, else disabled. */
seq_lfo_t melodic_effective_lfo_idx(uint8_t layer_idx, uint8_t track,
                                    uint8_t idx);
/* LFO2 open on this row: authored, or on an open LFO2 editor page. */
bool melodic_lfo2_open(uint8_t layer_idx, uint8_t track);
/* Runtime re-push of the row's effective LFO1 / LFO2; unwire LFO2 from slot 0. */
void melodic_reapply_lfo_track(uint8_t layer_idx, uint8_t track);
void melodic_reapply_lfo2_track(uint8_t layer_idx, uint8_t track);
void melodic_unwire_lfo2_track(uint8_t layer_idx, uint8_t track);

/* From seq_core_tempo.c */
uint16_t sequencer_clamp_bpm(uint16_t b);
void     sequencer_push_tempo(uint16_t b);
/* lfo_rate_to_hz is already declared in the public sequencer_core.h */

/* LFO Hz for the 20 Hz software fallback stepper: lfo_rate_to_hz capped to
 * SEQ_LFO_SW_MAX_HZ, since the fast end of the rate range needs >= 4 stepper
 * samples per LFO cycle. */
static inline float seq_lfo_sw_hz(note_div_t rate, uint16_t bpm)
{
    float hz = lfo_rate_to_hz(rate, bpm);
    return (hz > SEQ_LFO_SW_MAX_HZ) ? SEQ_LFO_SW_MAX_HZ : hz;
}
float    lfo_next_rand(void);
void     lfo_push_target_neutral(uint8_t synth_id, uint16_t patch,
                                 lfo_target_t target);

/* From seq_core_progression.c */
/* land_tick: the absolute bar-line tick the applied chord sounds from (what
 * sequencer_core_progression_applied_chord() reports), 0 = now. */
void chord_progression_apply_current(uint32_t land_tick);
/* True when a published chord change is due at or before fire_tick; then
 * *root and *type are the chord that will be sounding at fire_tick. The record
 * is published by sequencer_core_progression_service() on synth_ui_task each
 * tick while the progression is enabled, non-empty and playing, and is invalid
 * otherwise. Pump-task safe (seqlock read; a torn read reads as "no pending
 * change" and leaves the outputs unwritten), no side effects. */
bool sequencer_core_progression_chord_at(uint32_t fire_tick, uint8_t *root,
                                         chord_type_t *type);

/* From seq_core_engine.c - shared with seq_core_trig.c so ratchet sub-hits use
 * the same accent/jitter velocity curve as the plain periodic path. */
float sequencer_step_velocity(const seq_layer_t *layer, uint8_t track, uint8_t step);

/* From seq_core_engine.c - shared with seq_core_trig.c so the decorated-step
 * ratchet path respects mute/solo exactly as the plain path does. */
bool sequencer_track_audible(const seq_layer_t *layer, uint8_t track);

/* From seq_core_engine.c - shared with seq_core_trig.c so a per-step transform
 * re-snaps through the same chord/scale quantizer the plain per-track resolve
 * uses. resolve applies the snap; clamp only bounds the note (used when
 * step_quant_bypass is set). */
uint8_t sequencer_clamp_layer_note(const seq_layer_t *layer, uint8_t note);
uint8_t sequencer_resolve_track_note(const seq_layer_t *layer, uint8_t source_note);
/* sequencer_resolve_track_note with the chord given explicitly: in chord mode
 * the snap uses (root, chord_type) instead of the layer's live chord;
 * everything else resolves identically. */
uint8_t sequencer_resolve_track_note_chord(const seq_layer_t *layer,
                                           uint8_t source_note, uint8_t root,
                                           chord_type_t chord_type);
/* The non-chord resolve: global scale quantizer snap while it is enabled, else
 * clamp only. What a chord-mode layer's ROOT and OFF follow rows resolve to. */
uint8_t seq_resolve_scale_note(const seq_layer_t *layer, uint8_t note);
/* Resolve every row of a layer from its source notes (s_track_source_note).
 * For a melodic layer in chord mode, the plain CHORD-follow rows are voiced
 * together through quantizer_voice_chord with (root, type) and clamped; ROOT
 * and OFF rows take seq_resolve_scale_note; chord preset
 * rows pass through untouched and take no part. Other layers resolve each row
 * as sequencer_resolve_track_note does, ignoring root/type. Obligations:
 * layer_idx < s_num_layers. Guarantees: out[t] written for t < num_tracks,
 * rows above left untouched; no state written, no AMY events. Called from
 * synth_ui_task (row refresh) and the AMY ingest pump task (decorated steps);
 * never from the render task (the voicing search is up to 3125 assignments). */
void seq_resolve_layer_rows(uint8_t layer_idx, uint8_t root,
                            chord_type_t type, uint8_t out[SEQ_TRACKS]);

/* From seq_core_trig.c - per-step probability/ratchet/conditional-trig engine.
 * sequencer_emit_step() consults sequencer_core_step_is_decorated() to decide
 * whether a step keeps the plain always-on periodic AMY tag or is left cleared
 * for the trig engine to one-shot schedule. */
bool sequencer_core_step_is_decorated(const seq_layer_t *layer, uint8_t track, uint8_t step);
void sequencer_core_trig_reset(uint8_t layer_idx);   /* called on play-start, one layer   */
void sequencer_core_trig_clear_all(uint8_t layer_idx); /* called on pause, one layer       */
void sequencer_core_trig_reset_all(void);            /* called on layer add/delete        */
/* Clear one track's pending chord-tone one-shot tags. Called when a track's
 * resolved note moves away from a chord, so no scheduled extra tone survives
 * the transition. */
void sequencer_core_trig_clear_track_chord(uint8_t layer_idx, uint8_t track);
/* Clear one track's pending ratchet and chord-tone one-shot tags. */
void sequencer_core_trig_clear_track(uint8_t layer_idx, uint8_t track);
/* One-shot schedule the step's ratchet hits for a decorated fire: velocity,
 * pitch/chord/transform resolve, tag emission via amy_helpers_note_send().
 * grid_tick is the step's absolute grid boundary; hit k lands at
 * grid_tick + 1 + swing + nudge + column_k, the same law as the plain path.
 * MUST NOT be called from the render task - see seq_trig_pump.c. */
void trig_schedule_ratchets(uint8_t layer_idx, const seq_layer_t *layer,
                            uint8_t track, uint8_t step, uint32_t grid_tick);
/* The step's ratchet hits, SEQ_RHIT_* encoded (seq_model.h): a custom list
 * copied, an empty one expanded to clamp(step_ratchet, 1, SEQ_MAX_RATCHET)
 * hits at column k*SEQ_TICKS_PER_STEP/n, pitch 0. Returns n >= 1; out[n..]
 * is zeroed. track < SEQ_TRACKS, step < SEQ_MAX_STEPS. Pure, any task. */
uint8_t seq_ratchet_hits_resolve(const seq_layer_t *layer, uint8_t track,
                                 uint8_t step, uint8_t out[SEQ_MAX_RATCHET]);
/* True when hits[0..n-1] is a storable custom list: 1 <= n <= SEQ_MAX_RATCHET,
 * every hit USED, columns below SEQ_TICKS_PER_STEP ascending at least
 * SEQ_RHIT_MIN_GAP apart, pitch within +/-SEQ_RHIT_PITCH_MAX. Pure, any task;
 * NULL hits is invalid. */
bool    seq_ratchet_hits_valid(const uint8_t *hits, uint8_t n);

/* From seq_trig_pump.c - hands a decorated-step job from the render task to
 * the pump's urgent source (why: the header of seq_trig_pump.c). Decisions
 * (edge detection, conditions, probability, the trig RNG) stay on the render
 * task; only the AMY-facing emission tail moves. */
void sequencer_core_trig_pump_init(void);
void sequencer_core_trig_enqueue(uint8_t layer_idx, uint8_t track, uint8_t step,
                                 uint32_t grid_tick);
