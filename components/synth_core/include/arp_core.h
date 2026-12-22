#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "seq_model.h"     /* seq_env_t */
#include "note_div.h"
#include "param_range.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── Standalone arpeggiator ──────────────────────────────────────────────
 * Independent of the sequencer's layers: it owns up to ARP_MAX_SLOTS note
 * inputs, its own scale/root, its own AMY synth, and runs in sync with the
 * global tempo via repeating AMY SEQUENCE events.
 *
 * Slots store the RAW chromatic MIDI value. Special sentinels:
 *   -1 (empty)   : slot unused; not part of the playback cycle.
 *   ARP_REST (-2): deliberate silent step (SLOT mode only); occupies time but
 *                  plays nothing. Meaningless in UP/DOWN - store only -1 there.
 * Snapping happens only at playback and for display, so the stored value never
 * absorbs its own quantized output - no compounding drift. */

#define ARP_MAX_SLOTS 8
#define ARP_REST ((int16_t)-2)   /* deliberate silent step in ARP_SLOT mode */

typedef enum {
    ARP_UP   = 0,
    ARP_DOWN = 1,
    ARP_SLOT = 2,   /* slot-order: position preserved, ARP_REST honoured */
    ARP_DIR_COUNT
} arp_dir_t;

/* What arp_snap() snaps slot notes to. Persisted as a u8 in the project. */
typedef enum {
    ARP_QUANT_OWN    = 0,   /* the arp's own root/scale */
    ARP_QUANT_GLOBAL = 1,   /* the global scale quantizer */
    ARP_QUANT_CHORD  = 2,   /* the playing progression chord */
    ARP_QUANT_COUNT
} arp_quant_mode_t;

/* The arp's persisted state (the project's ARP record): the arp_get_* /
 * arp_set_* values. env is EG0, env2 EG1; amp_scale is the voice's amp trim. */
typedef struct {
    bool           enabled;
    uint16_t       patch;
    arp_dir_t      dir;
    uint8_t        octaves;
    note_div_t     rate;
    uint8_t        gate_pct;
    uint8_t        scale;
    uint8_t        root;
    uint8_t        quant_mode;      /* arp_quant_mode_t */
    uint16_t       portamento_ms;
    float          amp_scale;
    int16_t        slots[ARP_MAX_SLOTS];
    seq_env_t      env, env2;
    seq_filter_t   filter;
    seq_lfo_t      lfo, lfo2;
    bool           lfo2_authored;
    seq_dist_t     dist;
    bool           muted;
    voice_unison_t unison;          /* count 0 = never set */
    uint8_t        repeat_rate;     /* 1/2/4/8; one loop is one bar: at N the
                                       arp plays the first bar of every N */
    bool           env_authored, env2_authored, filter_authored, lfo_authored,
                   dist_authored;   /* false = the patch keeps its own group */
} arp_params_t;

/* Fallback values of the project format for the arp: off, UP at 1/16 over
 * one octave, empty slots, the plucky default envelopes and a filter/LFO
 * seed, every group unauthored. Pure; any task; fills every field. Never reads Kconfig -
 * arp_core_init() applies the CONFIG_SEQ_ARP_DEFAULT_* overlay at boot. */
void arp_params_defaults(arp_params_t *out);

/* ── Lifecycle ── */
void arp_core_init(void);

/* Recompute and re-emit the whole arp sequence immediately, for callers that
 * must force a refresh (e.g. tempo changes). Setters instead mark dirty and
 * let arp_core_service() coalesce the re-emit. */
void arp_core_refresh(void);

/* Cancel all scheduled arp AMY events without re-emitting (sequencer pause),
 * leaving enabled/configuration state alone. Does NOT kill a voice mid-gate -
 * follow with sequencer_kill_synth_voices(SEQ_ARP_SYNTH). */
void arp_core_clear_all(void);

/* Drain a pending coalesced re-emit; cheap no-op otherwise. Call once per UI
 * frame so a fast encoder spin collapses into a single re-emit. */
void arp_core_service(void);

/* Request a coalesced re-emit. Used by the transport on resume: emission is
 * gated on the sequencer playing, so the schedule cleared at pause must be
 * rebuilt explicitly. */
void arp_core_mark_dirty(void);

/* ── Parameter setters (each marks dirty for a coalesced re-emit unless its
 * own comment says otherwise) ── */
void arp_set_enabled(bool enabled);

/* Silence the arp without disturbing arp_set_enabled()'s state: used by the
 * sequencer solo hook, so releasing solo restores whatever the user had set.
 * Kills the sounding voices and re-emits synchronously - call from the UI task. */
void arp_set_solo_muted(bool muted);

/* User mute, independent of arp_set_enabled() and of the solo mute. Muting
 * clears the schedule and kills the sounding voices synchronously; unmuting
 * requests a coalesced re-emit. UI task only. Persisted in the project. */
void arp_set_muted(bool muted);
bool arp_get_muted(void);
void arp_set_direction(arp_dir_t dir);
void arp_set_octaves(uint8_t octaves);        /* clamped 1..ARP_OCT_MAX */
void arp_set_repeat_rate(uint8_t n);          /* clamped to 1/2/4/8     */
void arp_set_rate(note_div_t rate);           /* ids >= NOTE_DIV_STD_COUNT ignored */
void arp_set_gate_pct(uint8_t gate_pct);      /* clamped 10..100        */
void arp_set_scale(uint8_t scale_index);
void arp_set_root_note(uint8_t root_note);
/* Choose what the slot notes snap to:
 *   ARP_QUANT_OWN    - the arp's own scale/root (arp_set_scale/root_note).
 *   ARP_QUANT_GLOBAL - the global scale quantizer; with the quantizer
 *                      disabled the arp plays chromatic.
 *   ARP_QUANT_CHORD  - the progression chord the melodic rows are playing
 *                      (its root, chord type mapped to a scale); while no
 *                      progression chord is applied it behaves as GLOBAL.
 * Values >= ARP_QUANT_COUNT clamp to CHORD, the boot default. */
void arp_set_quant_mode(arp_quant_mode_t mode);
arp_quant_mode_t arp_get_quant_mode(void);
/* Sound selection: one flat number over the full melodic catalog
 * (0..SEQ_PATCH_FULL_MAX - Juno/DX7 strings, raw waves, bass, wavetable, FM,
 * additive). Rebuilds the synth slot and re-applies any authored ADSR/filter. */
void arp_set_patch(uint16_t patch_number);
/* Live FM voice edits: re-push s_fm_voice to the arp synth when the arp is
 * playing it (PATCH source, SEQ_PATCH_FM_CUSTOM); no-op otherwise. Called from
 * sequencer_core_fm_voice_changed() alongside the melodic-layer fanout. */
void arp_core_fm_voice_changed(uint8_t what);   /* FM_PUSH_* / op index */
/* Same contract for s_additive_voice / SEQ_PATCH_ADDITIVE_CUSTOM. */
void arp_core_additive_voice_changed(void);
/* Set slot value to a chromatic MIDI note, -1 to clear, or ARP_REST for a
 * deliberate silent step (meaningful in ARP_SLOT mode only). */
void arp_set_slot(uint8_t idx, int16_t chromatic_note);

/* ── Runtime-editable ADSR envelope (shared ADSR editor) ──
 * One envelope applied to the arp synth's voices. set stores + pushes, and it
 * is re-applied after a patch change so it survives patch reconfig. */
void arp_get_envelope(seq_env_t *out);
void arp_set_envelope(const seq_env_t *env);

/* ── Second envelope (EG1, shared ADSR editor) ──
 * Independent breakpoint generator, audible only once something is wired to
 * COEF_EG1: the arp routes filter_freq_coefs through it whenever its filter is
 * authored+enabled, and many Juno/DX7 patches route their own bp1. */
void arp_get_envelope2(seq_env_t *out);
void arp_set_envelope2(const seq_env_t *env);

/* ── Runtime-editable filter (shared filter editor) ──
 * Parallel to the envelope; defaults to bypass. Re-applied after a patch
 * change when filter_authored. */
void arp_get_filter(seq_filter_t *out);
void arp_set_filter(const seq_filter_t *f);

/* ── Editor live-preview (AMY only; store + authored flags untouched) ──
 * Audition scratch editor values on the arp synth. Cancel restores by calling
 * these again with the stored values. */
void arp_preview_envelope(const seq_env_t *env);
void arp_preview_envelope2(const seq_env_t *env);
void arp_preview_filter(const seq_filter_t *f);
void arp_preview_dist(const seq_dist_t *d);

/* ── Runtime-editable distortion (shared distortion editor) ──
 * Parallel to the filter; defaults to type OFF. arp_reapply_dist() re-asserts
 * after a patch change, which rebuilds the voices and drops the stage. */
void arp_get_dist(seq_dist_t *out);
void arp_set_dist(const seq_dist_t *d);
void arp_reapply_dist(void);

/* ── LFO (shared editor) ──
 * As on melodic rows: with CONFIG_SEQ_LFO_SHARED a shared LFO synth
 * (lfo_bank.h), the 20 Hz software stepper when none can be had; without it
 * the native carrier on wave-topology patches (sequencer_core_lfo_native_layout)
 * and the stepper on the rest. */
void arp_get_lfo(seq_lfo_t *out);
void arp_set_lfo(const seq_lfo_t *lfo);

/* True while the arp's LFO runs on a shared LFO synth - the path on which
 * WOBBLE exists. Always false without CONFIG_SEQ_LFO_SHARED. UI task. */
bool arp_lfo_bound(void);

/* ── LFO2 (second LFO, mod slot 0) ──
 * Semantics as the melodic LFO2 (sequencer_core_set_melodic_lfo2(),
 * sequencer_core.h). get fills *out and returns whether LFO2 is open. set
 * stores the fields (targets minus LFO1's) and opens or collapses it;
 * collapsing an open LFO2 on a patch whose string owns slot 0
 * (lfo_targets_patch_owns_slot0()) rebuilds the arp so the patch LFO
 * returns. arp_set_lfo() takes a shared target away from LFO2. bound: as
 * arp_lfo_bound() for LFO2. UI task. */
bool arp_get_lfo2(seq_lfo_t *out);
void arp_set_lfo2(const seq_lfo_t *lfo, bool open);
bool arp_lfo2_bound(void);

/* -- Whole voice-params block (project store) --
 * The block with its authored flags, so a load restores an unauthored
 * envelope as unauthored. NULL is a no-op. The set clamps like the per-block
 * setters, LFO1 keeping a target both LFOs name, and rebuilds the synth slot
 * once, which ends sounding notes. UI task only. */
void arp_get_voice_params(voice_params_t *out);
void arp_set_voice_params(const voice_params_t *vp);

/* Recompute and push the LFO carrier frequency at the current BPM.
 * Called by sequencer_core_set_bpm() after s_bpm is updated.
 * No-op unless lfo_authored and the patch has a native carrier pair; always a
 * no-op with CONFIG_SEQ_LFO_SHARED. */
void arp_core_refresh_lfo_freq(void);

/* Re-push the filter after the key-tracking pivot moved (the quantizer root,
 * sequencer_core_filter_const_hz). Called by
 * sequencer_core_set_quantizer_root_note(). No-op unless the filter is
 * authored, enabled and key-tracked. */
void arp_core_refresh_key_track(void);

/* ── Getters (for UI display) ── */
bool      arp_get_enabled(void);
arp_dir_t arp_get_direction(void);
uint8_t   arp_get_octaves(void);
uint8_t   arp_get_repeat_rate(void);
note_div_t arp_get_rate(void);
uint8_t   arp_get_gate_pct(void);
uint8_t   arp_get_scale(void);
uint8_t   arp_get_root_note(void);
uint16_t     arp_get_patch(void);
int16_t   arp_get_slot(uint8_t idx);          /* raw chromatic, -1=empty, ARP_REST=-2 */
/* Snapped pitch the slot will actually play (for display), or -1 if empty/rest. */
int16_t   arp_get_slot_snapped(uint8_t idx);

/* ── Per-target amplitude trim (ADSR editor amp mode) ──
 * 0..1 multiplier on note velocity at emit time. Default 1.0 (unity).
 * set stores + marks dirty → coalesced re-emit on next arp_core_service(). */
void  arp_set_amp_scale(float v);
float arp_get_amp_scale(void);

/* ── Portamento / glide (AMY-native, PORTAMENTO_MS delta) ──
 * Milliseconds of exponential glide between note pitches, applied inside AMY
 * (portamento_alpha low-pass on logfreq); 0 = off, matching AMY's reset value.
 * Not a scheduling change, so it does not mark the arp dirty - but a
 * patch/synth reconfigure DOES wipe it (AMY resets portamento_alpha on osc
 * reset), so arp_rebuild() re-pushes it after every patch change. */
void     arp_set_portamento_ms(uint16_t ms);
uint16_t arp_get_portamento_ms(void);
#define ARP_PORTAMENTO_MAX_MS 100u    /* glide ceiling, ms (1 ms/detent).
                                       * Matches the melodic layer Glide range;
                                       * longer saved glides clamp on load. */
/* Glide as an absolute-source range. Live play (LIVE_PLAY_GLIDE_MAX_MS) and
 * the melodic layers (SEQ_MELODIC_PORTAMENTO_MAX_MS) share the number; it
 * lives here because live_play.h is compiled only with CONFIG_SYNTH_WIRELESS. */
static const param_range_t PARAM_RANGE_GLIDE_MS = {
    0.0f, (float)ARP_PORTAMENTO_MAX_MS, PARAM_LIN };

/* ── Unison (Layer menu ARP entry, Unison sub-page) ──
 * One voice_unison_t for the arp slot, row semantics (sequencer_core.h
 * "Melodic per-track unison"): raw-wave/wavetable patches (KS excluded), plus
 * the Juno patch strings as a mono cluster of up to 6, effective count (bypass ? 1 : count) clamped by
 * sequencer_core_unison_copies_for() at the arp's patch and voice count. get
 * serves voice_unison_defaults() until first set. set clamps count
 * 1..VOICE_UNISON_MAX_COPIES, detune 0..VOICE_UNISON_MAX_DETUNE, spread/blend
 * 0..100, stereo/bypass 0..1, shift 0..VOICE_UNISON_MAX_SHIFT, stack
 * 0..VOICE_UNISON_MAX_STACK, phase_random 0..1, and stores; a moved effective count (bypass
 * included), or a stereo change while the slot carries copies, rebuilds the
 * arp slot (sounding notes stop, like a patch change), an unchanged shape
 * above 1 pushes detune/stack/shift/spread/blend/phase live. unison_max: the highest effective count the
 * current patch allows, 0 = it cannot carry unison. UI task only. Persisted
 * in the project. */
void    arp_get_unison(voice_unison_t *out);
void    arp_set_unison(const voice_unison_t *u);
uint8_t arp_unison_max(void);

#define ARP_OCT_MAX 4

#ifdef __cplusplus
}
#endif
