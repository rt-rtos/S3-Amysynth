#pragma once
#include <stdint.h>
#include "sequencer_core.h"   /* seq_env_t / seq_filter_t / seq_lfo_t */

#ifdef __cplusplus
extern "C" {
#endif

/* Live-play voice: a dedicated AMY synth slot played directly from a MIDI
 * transport (BLE MIDI), independent of the sequencer tracks.
 * Compiled only under CONFIG_SYNTH_WIRELESS.
 *
 * The note entry points match midi_sink_t (wireless/midi_core) so main can
 * wire them up without an adapter; they run on the transport task and emit
 * untagged apply-now AMY events through amy_helpers, like the drone. */

/* Lazy first configure of the live slot (patch load). Heavy: call from the
 * synth_ui task (radio session_start hook), not from input/transport tasks. */
void live_play_ensure_ready(void);

/* True once live_play_ensure_ready() has configured the slot (it stays
 * configured for the rest of the run). Compiled only under
 * CONFIG_SYNTH_WIRELESS, like the rest of this module: callers guard the call
 * with #if CONFIG_SYNTH_WIRELESS. Any task. */
bool live_play_is_ready(void);

/* midi_sink_t-compatible note entry points. Channel is ignored (omni). */
void live_play_note_on(uint8_t channel, uint8_t note, uint8_t velocity);
void live_play_note_off(uint8_t channel, uint8_t note);

/* CC 64. Down: a note-off is deferred until the pedal is released; a
 * retriggered note leaves the sustained set. Transport task, like the note
 * entry points; cross-task safe on the same terms as
 * live_play_all_notes_off(). */
void live_play_sustain(bool down);

/* Release every held note (session stop / central disconnect - stuck-note
 * safety). Cross-task safe. */
void live_play_all_notes_off(void);

/* AMY synth slot owned by the live voice, so UI code addressing its voices
 * (the filter overlay reads their modulated cutoff) never hard-codes it. */
uint8_t  live_play_synth_slot(void);

/* Patch selection (Wireless menu page; same catalog as melodic/arp). */
uint16_t live_play_get_patch(void);
void     live_play_set_patch(uint16_t patch_number);
/* Live FM voice edits: the arp's contract (arp_core.h,
 * arp_core_fm_voice_changed()); a no-op until the slot is ready. */
void     live_play_fm_voice_changed(uint8_t what);

/* Browse-group toggle (Wireless page "Source" row): WAVE cycles the raw
 * wave / bass / wavetable block (257..271), PATCH everything else. Switching
 * restores the group's last-used patch (arp source model). */
bool live_play_get_wave_mode(void);
void live_play_set_wave_mode(bool wave);

/* Glide (AMY-native portamento) between note pitches, ms, 0 = off. Range
 * matches the arp / melodic layer Glide: 1 ms per encoder detent. */
#define LIVE_PLAY_GLIDE_MAX_MS 100u
uint16_t live_play_get_glide_ms(void);
void     live_play_set_glide_ms(uint16_t ms);

/* True when the voice's LFO runs on a modulator osc - the path on which
 * WOBBLE exists. With CONFIG_SEQ_LFO_SHARED: while the voice is bound to a
 * shared LFO synth (lfo_bank.h); the stepper fallback has no wobble. Without
 * it: when the current patch has a reserved LFO carrier pair, so
 * live_play_set_lfo() applies natively; patch strings own their osc layout
 * and fall back to the software stepper below - the melodic/arp split. */
bool live_play_lfo_native_eligible(void);

/* Retune the BPM-synced LFO carriers after a tempo change; called from
 * sequencer_core_set_bpm() alongside the arp/melodic/drone equivalents. A
 * no-op with CONFIG_SEQ_LFO_SHARED (no per-voice carriers). */
void live_play_refresh_lfo_freq(void);

/* Re-push the filter after the key-tracking pivot moved (the quantizer root);
 * called from sequencer_core_set_quantizer_root_note(). No-op unless the
 * voice is up and its filter is authored, enabled and key-tracked. */
void live_play_refresh_key_track(void);

/* Software LFO stepper for voices with no modulator osc (not bound to a
 * shared LFO synth; without CONFIG_SEQ_LFO_SHARED, non-native patches). Call
 * once per UI frame from the synth_ui task, like arp_core_service(); cheap
 * no-op when the live LFO is off, served elsewhere, or the slot is not
 * ready. */
void live_play_lfo_service(void);

/* ── Runtime-editable voice params (shared ADSR / filter / LFO editors) ──
 * Same contract as the arp's block: one voice, no layer/track scope, authored
 * flags (ENGINE-SEMANTICS.md, deferred authority), everything re-applied after
 * a patch change.
 *
 * Saved in the project's LIVE section with the rest of the voice
 * (live_play_params_t below).
 *
 * Core 0 / synth_ui task only - these push through amy_helpers, never under
 * amy_queue_lock. */
void live_play_get_envelope(seq_env_t *out);
void live_play_set_envelope(const seq_env_t *env);
void live_play_get_envelope2(seq_env_t *out);
void live_play_set_envelope2(const seq_env_t *env);

void live_play_get_filter(seq_filter_t *out);
void live_play_set_filter(const seq_filter_t *f);

void live_play_get_dist(seq_dist_t *out);
void live_play_set_dist(const seq_dist_t *d);
void live_play_preview_dist(const seq_dist_t *d);
void live_play_reapply_dist(void);

void live_play_get_lfo(seq_lfo_t *out);
void live_play_set_lfo(const seq_lfo_t *lfo);
/* LFO2: the arp's contract (arp_core.h, arp_set_lfo2); a collapse that hands
 * slot 0 back to the patch rebuilds the slot once it is up. bound: true while
 * LFO2 is wired to a shared LFO synth. */
bool live_play_get_lfo2(seq_lfo_t *out);
void live_play_set_lfo2(const seq_lfo_t *lfo, bool open);
bool live_play_lfo2_bound(void);

float live_play_get_amp_scale(void);
void  live_play_set_amp_scale(float v);

/* Unison (Layer menu LIVE entry, Unison sub-page): the arp's contract
 * (arp_core.h, arp_set_unison) at this slot's patch and voice count. A moved
 * effective count rebuilds the slot once it is up (sounding notes stop); a
 * spec set before then is built by live_play_ensure_ready(). Saved in the
 * project's LIVE section. */
void    live_play_get_unison(voice_unison_t *out);
void    live_play_set_unison(const voice_unison_t *u);
uint8_t live_play_unison_max(void);

/* Editor live-preview (ENGINE-SEMANTICS.md, "Editor preview and cancel"). */
void live_play_preview_envelope(const seq_env_t *env);
void live_play_preview_envelope2(const seq_env_t *env);
void live_play_preview_filter(const seq_filter_t *f);

/* -- Whole voice (project store) --
 * The live voice's persisted state (the project's LIVE section). */
typedef struct {
    uint16_t       patch;
    bool           wave_mode;             /* Source row: WAVE or PATCH */
    uint16_t       mem_wave, mem_patch;   /* each Source group's last patch */
    uint16_t       glide_ms;
    voice_unison_t unison;                /* count 0 = never set */
    voice_params_t vp;                    /* with its authored flags */
} live_play_params_t;

/* Fallback values of the project format for the live voice: SINE in the WAVE
 * group, DX7 E.PIANO 1 remembered for PATCH, no glide, unison never set and
 * the unauthored held-key voice block. Pure; any task; fills every field.
 * Never reads Kconfig: the boot voice is this voice block at SEQ_MEL_PATCH. */
void live_play_params_defaults(live_play_params_t *out);

/* The stored voice; valid before live_play_ensure_ready(). UI task. */
void live_play_export(live_play_params_t *out);

/* Replace the whole voice. Clamps like the setters; an unknown or compiled
 * out patch becomes 0, an LFO target both LFOs name stays with LFO1, unison
 * count 0 stays "never set". Rebuilds the slot once when it is ready, which
 * stops held notes; before that live_play_ensure_ready() builds it. NULL is
 * a no-op. UI task. */
void live_play_import(const live_play_params_t *in);

#ifdef __cplusplus
}
#endif
