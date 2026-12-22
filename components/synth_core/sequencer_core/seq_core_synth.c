#include "sequencer_core/seq_core_internal.h"
#include "custompatches/drum_cache.h"
#include "custompatches/wavetable_bank.h"
#include "custompatches/drone_core.h"       /* drone_core_*_voice_changed */
#include "drop_core.h"                      /* drop_core_fm_voice_changed */
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"                      /* live_play_fm_voice_changed */
#endif
#include "voice_config.h"
#include "seq_clamp.h"
#include "display_seq.h"   /* DISPLAY_ALGO_BANNER_CUSTOM */

/* Defined with the FM-algorithm stepper below; the configure path reasserts
 * the layer's live algorithm override after every patch (re)load. */
static void seq_reassert_layer_fm_algo(const seq_layer_t *layer, uint8_t rows);
/* Defined with the public portamento push below; the configure path reasserts
 * glide on the rows it builds. */
static void seq_push_melodic_portamento_rows(const seq_layer_t *layer,
                                             uint8_t rows);

/* ── State definitions — owns drum engine selector ──────────────────── */
/* Drum sound source for the whole drum layer. SYNTH = tonal AMY patches per
 * track, PCM = built-in 808 samples. Switching reconfigures the drum layer's
 * synth slots in place. */
seq_drum_engine_t s_drum_engine = SEQ_DRUM_ENGINE_DEFAULT;

/* Curated drum-patch cycle list for SYNTH mode - the per-track patch control
 * wraps within this list, NOT the full 0..256 range. The DX7 idiophones have
 * much sharper attack and shorter decay than the Juno "drum" patches, so they
 * read as real percussion. Pitch drives timbre (low = body/kick, high =
 * hat/shaker); see the role-based defaults below. */
#if CONFIG_SYNTH_DRUM_SYNTH_MODE
static const uint16_t SEQ_DRUM_PATCH_LIST[] = {
    245,  /* DX7 B.DRM-SNAR  - bass-drum/snare, closest to a kit voice */
    221,  /* DX7 BLOCK       - woodblock, tight click (hat/rim)        */
    223,  /* DX7 LOG DRUM    - tuned tom/perc                          */
    220,  /* DX7 COW BELL    - metallic accent                         */
    149,  /* DX7 MARIMBA     - clean mallet (melodic perc / blips)     */
    215,  /* DX7 XYLOPHONE   - bright mallet (hat-ish at high pitch)   */
    148,  /* DX7 VIBE 1      - soft mallet (ghost notes)               */
    219,  /* DX7 BELLS       - bell accent                             */
    58,   /* Juno Drum Booms - kick body at low pitch                  */
    61,   /* Juno Hand Claps - clap                                    */
    46,   /* Juno Shaker     - shaker/hat texture                      */
    70,   /* Juno Perc Pluck - plucky perc                             */
};
#define SEQ_DRUM_PATCH_COUNT ((int)(sizeof(SEQ_DRUM_PATCH_LIST) / sizeof(SEQ_DRUM_PATCH_LIST[0])))

/* Patch-cycle domain for the curated drum list (never full-range). */
static const patch_domain_t s_drum_domain = {
    .list = SEQ_DRUM_PATCH_LIST, .count = SEQ_DRUM_PATCH_COUNT, .full_max = 0
};
#endif /* CONFIG_SYNTH_DRUM_SYNTH_MODE */

/* ── Drum sample banks (menu "Drum Bank" selector) ──
 * One row per selectable PCM bank: the compiled-in 808 ROM bank plus the
 * gamma9001 banks streamed from the 'drums' flash partition. first/count are
 * PCM preset ranges (they mirror the vendored amy/src/pcm_gamma9001.h map,
 * 256=909BD .. 391=Narrow - re-verify after any AMY re-vendor); roles[] and
 * notes[] seed the tracks on selection, so a bank pick is a full kit change,
 * sounds and pitches. Banks are contiguous in preset space, so per-track
 * cycling after a seed stays inside the bank until the user walks out
 * (cycled presets keep the role's note). Banks without an ear-tuning pass
 * share the placeholder notes 39/45/53/82.
 * eg0/eg1/flt are OPTIONAL per-role voice-param defaults (NULL = the
 * transparent defaults: sample-natural envelope, no EG1, no filter). Rows the
 * user has NOT authored get their editable vp model seeded from these on every
 * (re)configure and pushed through the same appliers the voice editors use, so
 * the editors open on the curve that is sounding. Authored vp wins and is never
 * re-seeded (deferred authority, as melodic; drum defaults are our own data,
 * so the unauthored model is not left zeroed).
 * The bank is derived from the track's CURRENT preset, not the display
 * selector, so kit defaults follow cycling within a bank and survive project
 * reload; presets outside every bank range (e.g. the runtime-recorded sample
 * slot) get the transparent defaults.
 * Per-role arrays hold the four default rows; seq_default_row() gives a row
 * above them row 4's entry. */
typedef struct {
    const char *name;
    uint16_t    first, count;
    uint16_t    roles[SEQ_TRACKS_DEFAULT];
    uint8_t     notes[SEQ_TRACKS_DEFAULT];
    const seq_env_t    *eg0[SEQ_TRACKS_DEFAULT];
    const seq_env_t    *eg1[SEQ_TRACKS_DEFAULT];
    const seq_filter_t *flt[SEQ_TRACKS_DEFAULT];
} seq_drum_bank_t;

#define SEQ_GAMMA_PCM_FIRST 256u
#define SEQ_GAMMA_PCM_COUNT 136u

/* Ear-tuned voice-param blocks referenced by bank rows below (a tuning
 * pass adds a named block per role that needs one; NULL slots keep the
 * legacy engine defaults). */
/* 808 kick (BD1): DX7-curve punch envelope, EG1-driven LPF24 downsweep. */
static const seq_env_t s_808_kick_eg0 =
    { .attack_ms = 2, .decay_ms = 18, .sustain_pct = 68,
      .release_ms = 168, .eg_type = ENVELOPE_DX7 };
static const seq_env_t s_808_kick_eg1 =
    { .attack_ms = 2, .decay_ms = 19, .sustain_pct = 100,
      .release_ms = 249, .eg_type = ENVELOPE_DX7 };
static const seq_filter_t s_808_kick_flt =
    { .filter_type = SEQ_FILTER_LPF24, .cutoff_hz = 279.0f,
      .resonance = 1.75f, .enabled = true, .feedback = 0.0f,
      .eg_depth = { [1] = { [SEQ_EGT_CUTOFF] = -2.0f } } };
/* 808 hat: HPF strips low-end rumble, adds crispness. 808 bank data only:
 * untuned banks play their hats as sampled. */
static const seq_filter_t s_808_hat_flt =
    { .filter_type = SEQ_FILTER_HPF, .cutoff_hz = 3000.0f,
      .resonance = 0.5f, .enabled = true, .feedback = 0.0f };

/* Transparent envelope: seeds unauthored rows whose bank authors no eg0. The
 * sample's own shape plays (sustain 100%, no decay); the release only matters
 * for looped PCM modes, where it is the note-off fade - one-shot PCM ignores
 * note-off entirely (pcm.c), so there this is audibly "no envelope". */
static const seq_env_t s_drum_env_transparent =
    { .attack_ms = VOICE_ENV_ATTACK_MIN_MS, .decay_ms = 0, .sustain_pct = 100,
      .release_ms = 250, .eg_type = ENVELOPE_LINEAR };

/* Sweep envelope: seeds unauthored EG1 on rows whose bank authors none. Inert
 * until a depth routes it (filter or pitch), then a one-shot exponential drop
 * over the decay - the kick pitch-drop shape - so a first depth turn sweeps
 * instead of stepping through a zero-length envelope. */
static const seq_env_t s_drum_env_sweep =
    { .attack_ms = VOICE_ENV_ATTACK_MIN_MS, .decay_ms = 40, .sustain_pct = 0,
      .release_ms = 40, .eg_type = ENVELOPE_TRUE_EXPONENTIAL };

static const seq_drum_bank_t s_drum_banks[] = {
    /* ROM bank (gamma808) - ear-tuned */
    { .name = "808",   .first = 0,   .count = 19,
      .roles = {   0,  14,  10,   3}, .notes = { 56, 31, 71, 62},
      .eg0 = { &s_808_kick_eg0 }, .eg1 = { &s_808_kick_eg1 },
      .flt = { &s_808_kick_flt, NULL, &s_808_hat_flt } },
    /* BD1, Snare 3, HH Open, Clap */
    { .name = "909",   .first = 256, .count = 17,
      .roles = { 256, 268, 260, 258}, .notes = { 39, 45, 53, 82} },
    /* Kick, Snare, HHC, RimShot */
    { .name = "Linn",  .first = 273, .count = 10,
      .roles = { 273, 280, 277, 279}, .notes = { 39, 45, 53, 82} },
    /* Kick, Snare, HHC, HHO */
    { .name = "MR12",  .first = 283, .count = 4,
      .roles = { 285, 286, 283, 284}, .notes = { 39, 45, 53, 82} },
    /* BD04, Static, Click, Boink */
    { .name = "SynFX", .first = 287, .count = 24,
      .roles = { 294, 289, 306, 302}, .notes = { 39, 45, 53, 82} },
    /* RealKick, Snare, HH, Clap */
    { .name = "Power", .first = 311, .count = 20,
      .roles = { 311, 314, 318, 315}, .notes = { 39, 45, 53, 82} },
    /* NoiceKick, OldSnr, Shaker */
    { .name = "Perc",  .first = 331, .count = 44,
      .roles = { 350, 351, 352, 335}, .notes = { 39, 45, 53, 82} },
    /* BassRec, Silver, Shkr, Lsr */
    { .name = "Misc",  .first = 375, .count = 17,
      .roles = { 388, 381, 376, 379}, .notes = { 39, 45, 53, 82} },
};
#define SEQ_DRUM_BANK_COUNT ((uint8_t)(sizeof(s_drum_banks) / sizeof(s_drum_banks[0])))

/* Bank owning a PCM preset number, by contiguous range; NULL when no bank
 * claims it (runtime-recorded samples, out-of-range values). */
static const seq_drum_bank_t *drum_bank_for_preset(uint16_t preset)
{
    for (uint8_t b = 0; b < SEQ_DRUM_BANK_COUNT; b++) {
        const seq_drum_bank_t *bank = &s_drum_banks[b];
        if (preset >= bank->first &&
            preset < (uint16_t)(bank->first + bank->count)) {
            return bank;
        }
    }
    return NULL;
}

/* Last bank applied via the selector (display state only, saved with the
 * project; the per-track presets decide what sounds and cycle freely across
 * banks). */
static uint8_t s_drum_bank = 0;

/* Gamma9001 banks are selectable only while their partition is mounted
 * (main.c binds it to the drum cache, which windows presets in on demand). */
static inline bool drum_gamma_available(void)
{
#ifdef GAMMA9001
    return drum_cache_available();
#else
    return false;
#endif
}

/* Boot-default kit = bank 0 (the 808 ROM bank). Layer init and the lazy
 * preset seed below both read the bank row directly, so the ear-tuned
 * roles[]/notes[] have a single source and boot sounds identical to an
 * explicit "808" pick in the Drum Bank menu. Bank preset numbering assumes
 * CONFIG_AMY_PCM_GAMMA808. */
uint8_t sequencer_drum_default_note(uint8_t track)
{
    return s_drum_banks[0].notes[seq_default_row(track)];
}

/* Per-layer, per-track PCM preset override, lazily defaulted to the boot
 * bank's role presets. sequencer_core_set_drum_pcm_preset() is the only
 * writer, letting a runtime-recorded sample (custompatches/sample_rec) take
 * over one track's slot without a shared-struct field. */
static uint16_t s_drum_pcm_preset[MAX_LAYERS][SEQ_TRACKS];
static bool     s_drum_pcm_preset_init[MAX_LAYERS];

/* Per-track AMY PCM wave sub-mode (PCM_PLAY / PCM_LOOP / PCM_LOOP_FOREVER...).
 * 0 = engine default (one-shot); only a nonzero value is pushed to the osc,
 * so untouched tracks keep upstream's default behavior bit-for-bit. */
static uint8_t s_drum_pcm_mode[MAX_LAYERS][SEQ_TRACKS];

static uint16_t drum_pcm_preset_for(uint8_t layer_idx, uint8_t track)
{
    if (!s_drum_pcm_preset_init[layer_idx]) {
        for (uint8_t t = 0; t < SEQ_TRACKS; t++) {
            s_drum_pcm_preset[layer_idx][t] = s_drum_banks[0].roles[seq_default_row(t)];
        }
        s_drum_pcm_preset_init[layer_idx] = true;
    }
    return s_drum_pcm_preset[layer_idx][track];
}

/* ── Private helpers ─────────────────────────────────────────────────── */

/* Apply one track's voice params after PCM wave/preset are set.
 *
 * Seed-then-push (seeding rules: the bank table above): one store sounds AND
 * displays, and bank blocks get full apply fidelity (COEF_EG1 filter-env and
 * pitch-env routing plus the EG1 breakpoint guarantee in
 * melodic_filter_apply). Authored blocks are never re-seeded, so user edits
 * survive kit changes. */
static void sequencer_configure_drum_pcm_track_params(uint8_t layer_idx,
                                                      uint8_t track)
{
    seq_layer_t *layer = &s_layers[layer_idx];
    voice_params_t *vp = &layer->vp[track];
    const seq_drum_bank_t *bank =
        drum_bank_for_preset(drum_pcm_preset_for(layer_idx, track));
    uint8_t row = seq_default_row(track);

    if (!vp->env_authored) {
        vp->env = (bank && bank->eg0[row]) ? *bank->eg0[row]
                                           : s_drum_env_transparent;
    }
    if (!vp->env1_authored) {
        vp->env1 = (bank && bank->eg1[row]) ? *bank->eg1[row]
                                            : s_drum_env_sweep;
    }
    if (!vp->filter_authored) {
        vp->filter = (bank && bank->flt[row]) ? *bank->flt[row]
                                              : (seq_filter_t){0};  /* bypass */
    }

    sequencer_configure_melodic_envelope_track(layer_idx, track);
    /* EG1 is pushed only when a shape exists (authored or bank-seeded);
     * otherwise melodic_filter_apply supplies the breakpoints if an authored
     * filter env later needs them (seq_filter_eg1_live). */
    if (vp->env1_authored || (bank && bank->eg1[row])) {
        sequencer_configure_melodic_envelope1_track(layer_idx, track);
    }
    sequencer_configure_melodic_filter_track(layer_idx, track);
    /* Only when authored: an unauthored row has nothing to restore, and
     * pushing its OFF default would add an AMY event per track per kit reload
     * for a setting nobody touched. */
    if (vp->dist_authored) sequencer_configure_melodic_dist_track(layer_idx, track);
}

/* Apply per-track envelope shape and hat HPF after PCM wave/preset are set. */
static void sequencer_configure_drum_pcm_voice_params(uint8_t layer_idx,
                                                      uint8_t rows)
{
    for (uint8_t t = 0; t < rows; t++) {
        sequencer_configure_drum_pcm_track_params(layer_idx, t);
    }
}

/* Pitch-ladder use per slot (wavetable_bank.h): the wavetable preset each
 * slot plays, stored as preset + 1, 0 = none. A build acquires the new preset
 * before its events and releases the old one after them; a slot moving to a
 * non-wavetable kind or released leaves after its events. */
static uint16_t s_wt_ladder_slot[SYNTH_SLOT_COUNT];

#if CONFIG_AMY_WAVETABLE
/* Record `preset` for the slot, acquiring it when it differs from the record.
 * Returns the old record (preset + 1, 0 = none) for the caller to release
 * after the build's events when it differs from the new one. */
static uint16_t seq_wt_ladder_enter(uint8_t synth_id, uint16_t preset)
{
    if (synth_id >= SYNTH_SLOT_COUNT) return 0u;
    uint16_t old = s_wt_ladder_slot[synth_id];
    uint16_t rec = (uint16_t)(preset + 1u);
    if (rec != old) wavetable_bank_ladder_acquire(preset);
    s_wt_ladder_slot[synth_id] = rec;
    return old;
}
#endif

/* Release the slot's recorded preset, if any, and clear the record. */
static void seq_wt_ladder_leave(uint8_t synth_id)
{
    if (synth_id >= SYNTH_SLOT_COUNT) return;
    uint16_t old = s_wt_ladder_slot[synth_id];
    if (old == 0u) return;
    s_wt_ladder_slot[synth_id] = 0u;
    wavetable_bank_ladder_release((uint16_t)(old - 1u));
}

void sequencer_kill_synth_voices(uint8_t synth_id)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth    = synth_id;
    e->velocity = 0.0f;
    amy_helpers_event_send(e);
}

void sequencer_release_synth(uint8_t synth_id)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth      = synth_id;
    e->num_voices = 0;
    amy_helpers_event_send(e);
    seq_wt_ladder_leave(synth_id);
}

/* ── Chord-aware per-track voice budget ───────────────────────────────────
 * The voice count each melodic row's synth was last configured with, so a
 * chord assign/remove or slot resize can detect a no-longer-fitting count
 * without re-deriving AMY-side state. Non-static so delete_layer's compaction
 * (seq_core_state.c) can shift it with the other per-layer parallel arrays. */
uint8_t s_voices_applied[MAX_LAYERS][SEQ_TRACKS];

/* KS voices per row (DEV menu, volatile). Bounded by CONFIG_SEQ_KS_VOICES_MAX.
 * Two by default, so a note's tail rings under the next note on the same
 * row. */
static uint8_t s_ks_voices = (CONFIG_SEQ_KS_VOICES_MAX < 2) ? CONFIG_SEQ_KS_VOICES_MAX : 2;

uint8_t seq_track_num_voices(const seq_layer_t *layer, uint8_t track)
{
    /* A KS row plays s_ks_voices voices, whatever the layer asks for. Each
     * sounding KS voice needs its own ring in AMY's ks_buffer pool: voices
     * sharing a ring damp each other and a note-on re-excites the ring under
     * the tail still reading it. The ring count is sized for the ceiling, so
     * the row count stays inside it. Clamping here rather than at the stored
     * num_voices keeps the layer's setting intact for when the patch changes
     * back, and covers chord rows too - a chord row on a KS layer sounds at
     * most s_ks_voices notes. */
    if (layer->type == SEQ_LAYER_MELODIC &&
        layer->track_patch[track] == SEQ_PATCH_KS) return s_ks_voices;
    uint8_t v = layer->num_voices;
    if (layer->type == SEQ_LAYER_MELODIC &&
        SEQ_NOTE_IS_CHORD(layer->track_base_note[track])) {
        uint8_t c = seq_chords_count(SEQ_CHORD_INDEX(layer->track_base_note[track]));
        if (c > v) v = c;
    }
    return v;
}

bool sequencer_layer_voices_stale(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return false;
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return false;
    for (uint8_t t = 0; t < layer->num_tracks; t++) {
        if (seq_track_num_voices(layer, t) != s_voices_applied[layer_idx][t]) {
            return true;
        }
    }
    return false;
}

uint8_t sequencer_core_get_ks_voices(void) { return s_ks_voices; }

void sequencer_core_set_ks_voices(uint8_t n)
{
    n = SEQ_CLAMP_U8(n, 1u, CONFIG_SEQ_KS_VOICES_MAX);
    if (n == s_ks_voices) return;
    s_ks_voices = n;
    /* Only layers with a KS row go stale; the rebuild is the patch-cycling
     * path, so sounding notes on those layers stop. */
    for (uint8_t li = 0; li < s_num_layers; li++) {
        if (sequencer_layer_voices_stale(li)) sequencer_reconfigure_layer_paused(li);
    }
}


/* ── Melodic per-track unison ──────────────────────────────────────────────
 * Contract in sequencer_core.h. Storage is seq_layer_t.track_unison[] (count
 * 0 = never set -> the getter's defaults). */

_Static_assert(SEQ_TRACKS <= 8, "unison row masks are uint8_t");

/* Effective copy count for one track's build: the authored count, gated to
 * native-LFO wave patches (KS excluded - every sounding voice needs its own
 * ks_buffer ring, see seq_track_num_voices) and clamped so voices *
 * oscs_per_voice fits the per-track osc budget. The copies live inside the
 * cluster oscs, so the pool cost is 1 osc per voice (stereo off) or 2
 * (stereo on), plus VOICE_LFO_PAIR_OSCS (voice_unison_oscs_per_voice),
 * whatever the count; the count is capped by AMY_UNISON_MAX per cluster osc.
 * THE single clamp - the build, the live push and the LFO layout all derive
 * from it, so the built pool and the osc masks cannot disagree. A Juno patch
 * string carries a mono cluster on its own main DCO oscs on every build, so
 * its count is only capped at VOICE_UNISON_JUNO_MAX_COPIES. */
static uint8_t unison_copies_for(uint16_t patch, uint8_t count, uint8_t voices,
                                 bool stereo)
{
    if (count <= 1u) return 1u;
    if (sequencer_core_is_juno_patch(patch))
        return (count > VOICE_UNISON_JUNO_MAX_COPIES) ? VOICE_UNISON_JUNO_MAX_COPIES : count;
#if CONFIG_SEQ_MELODIC_AMY_NATIVE_LFO
    if (!sequencer_core_is_wave_patch(patch)) return 1u;
    if (patch == SEQ_PATCH_KS) return 1u;
    if (count > VOICE_UNISON_MAX_COPIES) count = VOICE_UNISON_MAX_COPIES;
    if (voices == 0u) voices = 1u;
    uint16_t per_voice = SEQ_TRACK_OSC_BUDGET / voices;
    uint8_t  oscs  = stereo ? 2u : 1u;   /* an odd count gives L the extra copy */
    if (per_voice < oscs + VOICE_LFO_PAIR_OSCS) return 1u;
    if (count > oscs * AMY_UNISON_MAX) count = (uint8_t)(oscs * AMY_UNISON_MAX);
    return (count < 2u) ? 1u : count;
#else
    /* Without the native layout the software pitch stepper owns osc0's freq
     * CONST and would stomp the detune - single copy only. */
    (void)patch; (void)count; (void)voices; (void)stereo;
    return 1u;
#endif
}

uint8_t sequencer_core_unison_copies_for(uint16_t patch, uint8_t count, uint8_t voices,
                                         bool stereo)
{
    return unison_copies_for(patch, count, voices, stereo);
}

uint8_t sequencer_core_unison_max_for(uint16_t patch, uint8_t voices, bool stereo)
{
    uint8_t max = sequencer_core_unison_copies_for(patch, VOICE_UNISON_MAX_COPIES, voices,
                                                   stereo);
    return (max > 1u) ? max : 0u;
}

/* AS-BUILT voice count when known: layout answers must match the pool that
 * exists, not a pending chord widening. */
static uint8_t seq_track_built_voices(uint8_t layer_idx, uint8_t track)
{
    uint8_t voices = s_voices_applied[layer_idx][track];
    if (voices == 0u) voices = seq_track_num_voices(&s_layers[layer_idx], track);
    return voices;
}

uint8_t seq_track_unison_copies(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return 1u;
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return 1u;
    voice_unison_t u = sequencer_core_get_track_unison(layer_idx, track);
    return unison_copies_for(layer->track_patch[track], u.bypass ? 1u : u.count,
                             seq_track_built_voices(layer_idx, track), u.stereo);
}

bool sequencer_core_voice_layout(uint16_t patch, uint8_t copies, bool stereo,
                                 seq_voice_layout_t *out)
{
    uint8_t m = 0;
    if (!sequencer_core_lfo_wave_layout(patch, &m)) return false;
    seq_voice_layout_t l = { .pitch_mask = m,
                             .voice_mask = m,
                             .heads_mask = 0u };
#if !CONFIG_SEQ_LFO_SHARED
    (void)sequencer_core_lfo_native_layout(patch, &l.carrier, NULL);
#endif
    if (copies > 1u) {   /* wave layout only - unison_copies_for gates on it */
#if !CONFIG_SEQ_LFO_SHARED
        /* The carrier pair sits above the audible oscs, whatever their shape. */
        l.carrier    = (uint8_t)(voice_unison_oscs_per_voice(copies, stereo) - 2u);
#endif
        /* The cluster oscs are both the copies and the heads. */
        l.pitch_mask = voice_unison_copies_mask(copies, stereo);
        l.heads_mask = voice_unison_heads_mask(copies, stereo);
        l.voice_mask = l.heads_mask;
    }
    if (out) *out = l;
    return true;
}

bool seq_track_voice_layout(uint8_t layer_idx, uint8_t track,
                            seq_voice_layout_t *out)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return false;
    return sequencer_core_voice_layout(s_layers[layer_idx].track_patch[track],
                                       seq_track_unison_copies(layer_idx, track),
                                       sequencer_core_get_track_unison(layer_idx, track).stereo,
                                       out);
}

/* ── Melodic per-track wavetable frame (contract in sequencer_core.h) ── */

void sequencer_core_set_track_wt_frame(uint8_t layer_idx, uint8_t track, uint8_t frame)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    frame = SEQ_CLAMP_U8(frame, 0, 64);
    if (layer->wt_frame[track] == frame) return;
    layer->wt_frame[track] = frame;
    if (track < layer->num_tracks) sequencer_emit_track(layer_idx, track);
}

void sequencer_core_set_layer_wt_frame(uint8_t layer_idx, uint8_t frame)
{
    for (uint8_t t = 0; t < SEQ_TRACKS; t++)
        sequencer_core_set_track_wt_frame(layer_idx, t, frame);
}

uint8_t sequencer_core_get_track_wt_frame(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return 0;
    return s_layers[layer_idx].wt_frame[track];
}

voice_unison_t sequencer_core_get_track_unison(uint8_t layer_idx, uint8_t track)
{
    /* First-turn defaults; count 1 keeps them inert until authored. */
    voice_unison_t u = voice_unison_defaults();
    if (layer_idx < s_num_layers && track < SEQ_TRACKS &&
        s_layers[layer_idx].track_unison[track].count != 0u)   /* 0 = never set */
        u = s_layers[layer_idx].track_unison[track];
    return u;
}

/* Store `u` (clamped) on rows [first, end) of melodic layer `layer_idx`.
 * Returns whether any live row's pool shape moved - its EFFECTIVE copy count
 * (count, or 1 under bypass), or the stereo flag while it carries copies
 * (rebuild); `push_mask` gets the live rows that keep their shape, carry
 * copies and changed detune/stack/phase/shift/spread/blend/frame (live push). */
static bool seq_unison_store_rows(uint8_t layer_idx, uint8_t first, uint8_t end,
                                  const voice_unison_t *u, uint8_t *push_mask)
{
    seq_layer_t *layer = &s_layers[layer_idx];
    voice_unison_t v = *u;
    v.count        = SEQ_CLAMP_U8(v.count, 1u, VOICE_UNISON_MAX_COPIES);
    v.detune_cents = SEQ_CLAMP_U8(v.detune_cents, 0u, VOICE_UNISON_MAX_DETUNE);
    v.spread_pct   = SEQ_CLAMP_U8(v.spread_pct, 0u, 100u);
    v.blend_pct    = SEQ_CLAMP_U8(v.blend_pct, 0u, 100u);
    v.stereo       = SEQ_CLAMP_U8(v.stereo, 0u, 1u);
    v.bypass       = SEQ_CLAMP_U8(v.bypass, 0u, 1u);
    v.shift        = SEQ_CLAMP_U8(v.shift, 0u, VOICE_UNISON_MAX_SHIFT);
    v.stack        = SEQ_CLAMP_U8(v.stack, 0u, VOICE_UNISON_MAX_STACK);
    v.phase_random = SEQ_CLAMP_U8(v.phase_random, 0u, 1u);
    v.frame_spread_pct = SEQ_CLAMP_U8(v.frame_spread_pct, 0u, VOICE_UNISON_MAX_FRAME_SPREAD);
    bool shape = false;
    *push_mask = 0u;
    for (uint8_t t = first; t < end; t++) {
        voice_unison_t old = sequencer_core_get_track_unison(layer_idx, t);
        layer->track_unison[t] = v;
        if (t >= layer->num_tracks) continue;   /* stored, not built */
        uint8_t voices = seq_track_built_voices(layer_idx, t);
        uint8_t was = unison_copies_for(layer->track_patch[t],
                                        old.bypass ? 1u : old.count, voices, old.stereo);
        uint8_t now = unison_copies_for(layer->track_patch[t],
                                        v.bypass ? 1u : v.count, voices, v.stereo);
        if (was != now || (now > 1u && v.stereo != old.stereo)) {
            shape = true;
            continue;
        }
        if (now > 1u && (v.detune_cents != old.detune_cents ||
                         v.stack        != old.stack ||
                         v.phase_random != old.phase_random ||
                         v.shift        != old.shift ||
                         v.spread_pct   != old.spread_pct ||
                         v.blend_pct    != old.blend_pct ||
                         v.frame_spread_pct != old.frame_spread_pct))
            *push_mask |= (uint8_t)(1u << t);
    }
    return shape;
}

static bool seq_unison_store_layer(uint8_t layer_idx, const voice_unison_t *u,
                                   uint8_t *push_mask)
{
    return seq_unison_store_rows(layer_idx, 0u, SEQ_TRACKS, u, push_mask);
}

/* A moved pool shape (oscs_per_voice and the index map) is a full rebuild
 * under the ringing discipline, which also re-lands envelope/filter/LFO on the
 * moved oscs (and carrier index, where one exists); same shape re-sends only
 * the per-copy CONST fields. */
static void seq_unison_apply(uint8_t layer_idx, bool shape, uint8_t push_mask)
{
    if (shape) { sequencer_reconfigure_layer_paused(layer_idx); return; }
    const seq_layer_t *layer = &s_layers[layer_idx];
    for (uint8_t t = 0; t < layer->num_tracks; t++) {
        if (!(push_mask & (1u << t))) continue;
        voice_unison_t eff = sequencer_core_get_track_unison(layer_idx, t);
        eff.count = seq_track_unison_copies(layer_idx, t);
        voice_push_unison_live(layer->synth_id[t], layer->track_patch[t], &eff, 1.0f);
    }
}

void sequencer_core_set_track_unison(uint8_t layer_idx, uint8_t track,
                                     const voice_unison_t *u)
{
    if (!u || layer_idx >= s_num_layers || track >= SEQ_TRACKS) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_MELODIC) return;
    uint8_t push = 0u;
    bool shape = seq_unison_store_rows(layer_idx, track, (uint8_t)(track + 1u),
                                       u, &push);
    seq_unison_apply(layer_idx, shape, push);
}

void sequencer_core_set_layer_unison(uint8_t layer_idx, const voice_unison_t *u)
{
    if (!u || layer_idx >= s_num_layers) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_MELODIC) return;
    uint8_t push = 0u;
    bool shape = seq_unison_store_layer(layer_idx, u, &push);
    seq_unison_apply(layer_idx, shape, push);
}

uint8_t sequencer_core_track_unison_max(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return 0u;
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return 0u;
    return sequencer_core_unison_max_for(layer->track_patch[track],
                                         seq_track_built_voices(layer_idx, track),
                                         sequencer_core_get_track_unison(layer_idx, track).stereo);
}

/* Configure a single melodic synth slot as a bare AMY oscillator. Mirrors
 * arp_configure_wave_synth(). Envelope, filter and LFO are the caller's job.
 *
 * In native LFO mode the pool is whatever the unison spec needs (EFFECTIVE
 * count from `uni` via unison_copies_for and its stereo flag; NULL or 1 =
 * single osc0), plus,
 * without CONFIG_SEQ_LFO_SHARED, the LFO carrier and wobble INDEX slots
 * reserved above it, so toggling the LFO never forces a pool resize;
 * voice_build_wave parks them until an LFO is authored. */
static void sequencer_configure_melodic_wave_track(uint8_t synth_id,
                                                    uint16_t patch,
                                                    uint16_t num_voices,
                                                    bool filter_authored,
                                                    float ks_feedback,
                                                    float ks_duty_ofs,
                                                    const voice_unison_t *uni)
{
    static const uint16_t s_wave_for_patch[] = {
        SINE, SAW_DOWN, SAW_UP, PULSE, TRIANGLE, NOISE, KS,
    };
#if CONFIG_AMY_WAVETABLE
    bool is_wavetable = sequencer_core_is_wavetable_patch(patch);
    uint16_t wave = WAVETABLE;
    uint16_t wt_preset = wavetable_bank_preset_for_patch(patch);
    if (!is_wavetable) {
        uint16_t widx = (uint16_t)(patch - SEQ_PATCH_WAVE_BASE);
        if (widx >= (uint16_t)(sizeof(s_wave_for_patch) / sizeof(s_wave_for_patch[0])))
            widx = 0;
        wave = s_wave_for_patch[widx];
    }
#else
    uint16_t widx = (uint16_t)(patch - SEQ_PATCH_WAVE_BASE);
    if (widx >= (uint16_t)(sizeof(s_wave_for_patch) / sizeof(s_wave_for_patch[0])))
        widx = 0;
    uint16_t wave = s_wave_for_patch[widx];
#endif

#if CONFIG_SEQ_MELODIC_AMY_NATIVE_LFO
    uint8_t copies = (uni && uni->count > 1u) ? uni->count : 1u;
    uint8_t oscs_per_voice = voice_unison_oscs_per_voice(copies, uni && uni->stereo);
#endif

    voice_wave_cfg_t cfg = {
        .synth                = synth_id,
        .num_voices           = (uint8_t)num_voices,
#if CONFIG_SEQ_MELODIC_AMY_NATIVE_LFO
        .oscs_per_voice       = oscs_per_voice, /* the audible layout, then any
                                        native LFO carrier and its wobble
                                        modulator (VOICE_LFO_PAIR_OSCS) */
#else
        .oscs_per_voice       = 1,
#endif
        .wave                 = wave,
        .osc0_amp_const       = 1.0f,
        .osc0_amp_vel         = 1.0f,
        .ks_feedback_authored = filter_authored,
        .ks_feedback          = ks_feedback,
        .ks_duty_ofs          = ks_duty_ofs,
#if CONFIG_AMY_WAVETABLE
        .wt_preset            = is_wavetable ? (int16_t)wt_preset : -1,
#else
        .wt_preset            = -1,
#endif
        .unison               = uni,
    };
#if CONFIG_AMY_WAVETABLE
    uint16_t old_ladder = is_wavetable ? seq_wt_ladder_enter(synth_id, wt_preset) : 0u;
    voice_build_wave(&cfg);
    if (!is_wavetable) {
        seq_wt_ladder_leave(synth_id);
    } else if (old_ladder != 0u && old_ladder != (uint16_t)(wt_preset + 1u)) {
        wavetable_bank_ladder_release((uint16_t)(old_ladder - 1u));
    }
#else
    voice_build_wave(&cfg);
#endif
}

/* Push each AUTHORED row's stored envelope to its own per-row synth.
 * Deferred authority: a row's envelope only overrides the patch's own envelope
 * once the user has committed it in the ADSR editor (env_authored[t]==true).
 * Unauthored rows are left alone so the freshly-loaded patch envelope plays. */
static void sequencer_configure_melodic_envelope(uint8_t layer_idx, uint8_t rows)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    /* Raw-wave primitives carry no patch envelope. With none pushed, AMY reads
     * the empty breakpoint set as an open gate (sequencer_core_push_envelope_eg1
     * states the rule) and a velocity-0 note-off never zeroes it, so the
     * oscillator rings forever - surviving patch changes and pause, which both
     * silence voices via that same note-off. Push the row's stored envelope
     * (seeded with the default) onto every such unauthored row. */
    for (uint8_t t = 0; t < rows; t++) {
        bool force_wave = sequencer_core_is_wave_patch(layer->track_patch[t]);
        if (seq_track_vp(layer_idx, t)->env_authored || force_wave) {
            sequencer_configure_melodic_envelope_track(layer_idx, t);
        }
    }
}

/* Push each AUTHORED row's stored EG1 to its own synth. No "force" case unlike
 * EG0 above: EG1 has no raw-wave fallback role. */
static void sequencer_configure_melodic_envelope1(uint8_t layer_idx, uint8_t rows)
{
    for (uint8_t t = 0; t < rows; t++) {
        if (seq_track_vp(layer_idx, t)->env1_authored) {
            sequencer_configure_melodic_envelope1_track(layer_idx, t);
        }
    }
}

/* Push the filter for every authored row in a layer (after a patch reload).
 * Unauthored rows keep whatever filter the patch string baked in (Juno/DX7
 * patches carry a G/F/R block), unless CONFIG_SEQ_MELODIC_DISABLE_DEFAULT_LPF
 * is set, which strips it so the raw patch tone is heard. */
static void sequencer_configure_melodic_filter(uint8_t layer_idx, uint8_t rows)
{
    for (uint8_t t = 0; t < rows; t++) {
        if (seq_track_vp(layer_idx, t)->filter_authored) {
            sequencer_configure_melodic_filter_track(layer_idx, t);
#if CONFIG_SEQ_MELODIC_DISABLE_DEFAULT_LPF
        } else {
            /* Strip the patch-baked filter from this fresh row. */
            amy_event *e = amy_helpers_event_begin();
            e->synth       = s_layers[layer_idx].synth_id[t];
            e->filter_type = FILTER_NONE;
            amy_helpers_event_send(e);
#endif
        }
    }
}

/* Push the distortion for every authored row in a layer (after a patch
 * reload). Unauthored rows are left alone: a patch string never carries a
 * distortion block, so there is nothing to strip and nothing to restore. */
static void sequencer_configure_melodic_dist(uint8_t layer_idx, uint8_t rows)
{
    for (uint8_t t = 0; t < rows; t++) {
        if (seq_track_vp(layer_idx, t)->dist_authored)
            sequencer_configure_melodic_dist_track(layer_idx, t);
    }
}

/* Single point of truth for "which voice block applies to (layer, track)"
 * (selector: sequencer_core.h). Each row owns its own AMY synth slot, so a
 * shared block is pushed once per follower - there is no shared synth to
 * arbitrate. */
voice_params_t *seq_track_vp(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= s_num_layers) layer_idx = 0;
    if (track >= SEQ_TRACKS) track = 0;
    seq_layer_t *layer = &s_layers[layer_idx];
    return (layer->vp_src[track] == SEQ_VP_SRC_LAYER) ? &layer->vp_layer
                                                       : &layer->vp[track];
}

seq_env_t *seq_layer_env(uint8_t layer_idx, uint8_t track)
{
    return &seq_track_vp(layer_idx, track)->env;
}

/* EG1 counterpart of seq_layer_env(). */
seq_env_t *seq_layer_env1(uint8_t layer_idx, uint8_t track)
{
    return &seq_track_vp(layer_idx, track)->env1;
}

/* Clamp a string-patch load's polyphony so oscs_per_voice x voices fits the
 * per-track osc budget (SEQ_TRACK_OSC_BUDGET, seq_core_config.h). The built-in
 * piano is 25 oscs/voice, so a layer-wide load at 4 voices/track would exhaust
 * the osc pool and internal heap; degrading polyphony keeps the patch usable.
 * amy_patch_oscs_per_voice() returns 0 for unknown/virtual numbers - no clamp,
 * the loader rejects those itself. */
static uint16_t seq_clamp_patch_voices(uint16_t patch, uint16_t num_voices)
{
    uint16_t opv = amy_patch_oscs_per_voice(patch);
    if (opv == 0) return num_voices;
    uint16_t max_voices = SEQ_TRACK_OSC_BUDGET / opv;
    if (max_voices < 1) max_voices = 1;
    if (num_voices > max_voices) {
        ESP_LOGW(TAG, "patch %u: %u oscs/voice, clamping %u -> %u voices "
                      "(budget %u oscs/track)",
                 (unsigned)patch, (unsigned)opv, (unsigned)num_voices,
                 (unsigned)max_voices, (unsigned)SEQ_TRACK_OSC_BUDGET);
        return max_voices;
    }
    return num_voices;
}

uint16_t sequencer_core_clamp_patch_voices(uint16_t patch, uint16_t want)
{
    /* Virtual ids never reach the string loader, and AMY's built-in table
     * has patches of its own at those numbers. */
    if (patch >= SEQ_PATCH_WAVE_BASE) return want;
    return seq_clamp_patch_voices(patch, want);
}

/* Apply one routable patch (0..SEQ_PATCH_FULL_MAX) to a synth slot. The SINGLE
 * kind dispatch for every consumer (melodic tracks, the arp, live play and
 * the drone, which gates the built oscs' amp CONST). Ranges: the SEQ_PATCH_* map in sequencer_core.h.
 *   raw wave / wavetable -> direct oscillator config (no patch string)
 *   bass preset          -> bass_preset_configure_track
 *   FM/ALGO              -> fm preset / live-editable custom voice
 *   additive             -> additive preset / custom voice
 *   everything else      -> amy_send_patch() string loader
 * Returns true when a patch STRING was loaded: those carry EQ/chorus commands
 * for the bus the synth renders on, so the caller owes one
 * synth_ui_fx_reassert() afterwards, even when applying to several slots. */
static bool sequencer_apply_patch_kind(uint8_t synth_id, uint16_t patch,
                                       uint16_t num_voices, uint32_t synth_flags,
                                       bool filter_authored, float ks_feedback,
                                       float ks_duty_ofs, const voice_unison_t *uni)
{
    /* Virtual patch whose feature is compiled out (browse skips these, but
     * stored/programmatic values still arrive): snap to raw SINE rather than
     * letting a virtual number reach the string loader. */
    if (sequencer_core_patch_compiled_out(patch)) {
        sequencer_configure_melodic_wave_track(synth_id, SEQ_PATCH_SINE,
                                               num_voices, filter_authored,
                                               ks_feedback, ks_duty_ofs, uni);
        return false;
    }
    if (sequencer_core_is_wave_patch(patch)) {
        sequencer_configure_melodic_wave_track(synth_id, patch, num_voices,
                                               filter_authored, ks_feedback,
                                               ks_duty_ofs, uni);
        return false;
    }
    if (patch >= SEQ_PATCH_BASS_BASE && patch <= SEQ_PATCH_BASS_MAX) {
        bass_preset_configure_track(synth_id, patch, num_voices);
        seq_wt_ladder_leave(synth_id);
        return false;
    }
#if CONFIG_SYNTH_CUSTOM_FM
    if (patch >= SEQ_PATCH_FM_BASE && patch <= SEQ_PATCH_FM_MAX) {
        if (patch == SEQ_PATCH_FM_CUSTOM) {
            fm_voice_configure_track(synth_id, num_voices, &s_fm_voice);
        } else {
            fm_preset_configure_track(synth_id, patch, num_voices);
        }
        seq_wt_ladder_leave(synth_id);
        return false;
    }
#endif
#if CONFIG_SYNTH_ADDITIVE
    if (patch >= SEQ_PATCH_ADDITIVE_BASE && patch <= SEQ_PATCH_ADDITIVE_MAX) {
        if (patch == SEQ_PATCH_ADDITIVE_CUSTOM) {
            additive_voice_configure_track(synth_id, num_voices, &s_additive_voice);
        } else {
            additive_preset_configure_track(synth_id, patch, num_voices);
        }
        seq_wt_ladder_leave(synth_id);
        return false;
    }
#endif
    amy_send_patch(synth_id, patch,
                   seq_clamp_patch_voices(patch, num_voices), synth_flags);
    if (uni && sequencer_core_is_juno_patch(patch))
        voice_push_unison_live(synth_id, patch, uni, 1.0f);
    seq_wt_ladder_leave(synth_id);
    return true;
}

/* Apply one patch to one slot, returning whether an FX reassert is owed.
 * Batch callers apply to several slots and must flush exactly once after. */
static bool seq_apply_patch(uint8_t synth_id, uint16_t patch,
                            uint16_t num_voices, uint32_t synth_flags,
                            bool filter_authored, float ks_feedback,
                            float ks_duty_ofs, const voice_unison_t *uni)
{
    return sequencer_apply_patch_kind(synth_id, patch, num_voices,
                                      synth_flags, filter_authored, ks_feedback,
                                      ks_duty_ofs, uni);
}

/* Reassert bus FX iff a patch STRING was applied since the last flush
 * (why: synth_ui_fx_reassert() in amy_fx.h). Raw-wave, bass and FM patches owe
 * nothing. Every patch-load path flushes through here so no caller can forget
 * the reassert. synth_id names the slot that was configured; a batch caller
 * passes any one of its slots, since a batch never spans two groups. */
static inline void seq_flush_patch_fx(bool owed, uint8_t synth_id)
{
    if (owed) synth_ui_fx_reassert(synth_id);
}

/* (Re)configure the AMY synth(s) for layer_idx: one synth per built row,
 * drum and melodic alike, each on its own slot. */
void sequencer_configure_synth(uint8_t layer_idx)
{
    sequencer_configure_synth_rows(layer_idx, s_layers[layer_idx].num_tracks);
}

void sequencer_configure_synth_rows(uint8_t layer_idx, uint8_t rows)
{
    seq_layer_t *layer = &s_layers[layer_idx];

    if (layer->type == SEQ_LAYER_DRUM) {
        if (s_drum_engine == SEQ_DRUM_PCM) {
            /* PCM mode: each track's slot becomes a 1-osc PCM player - allocate
             * with oscs_per_voice=1 (no patch string), then set wave=PCM +
             * preset on osc 0. Note-on/off, velocity and pitch flow through the
             * SAME emit path as synth mode, so hits keep accent/jitter dynamics
             * and midi_note tunes the sample (render_pcm). PCM carries no
             * global EQ/chorus, so no reassert is owed. */
            (void)drum_pcm_preset_for(layer_idx, 0);   /* seed defaults first */
            drum_cache_sync();                          /* windows before the preset events */
            for (uint8_t t = 0; t < rows; t++) {
                /* Allocate/realloc the slot as a 1-osc voice (clears old patch). */
                amy_event *e = amy_helpers_event_begin();
                e->num_voices    = layer->num_voices;
                e->oscs_per_voice = 1;
                e->synth         = layer->synth_id[t];
                e->synth_flags   = layer->synth_flags;  /* 0 */
                amy_helpers_event_send(e);

                /* Configure osc 0 of this synth as the chosen 808 PCM sample. */
                e = amy_helpers_event_begin();
                e->synth  = layer->synth_id[t];
                e->osc    = 0;
                e->wave   = PCM;
                e->preset = drum_pcm_preset_for(layer_idx, t);
                if (s_drum_pcm_mode[layer_idx][t])
                    e->mode = s_drum_pcm_mode[layer_idx][t];
                amy_helpers_event_send(e);
            }
            sequencer_configure_drum_pcm_voice_params(layer_idx, rows);
            return;
        }

        /* SYNTH mode: each drum row loads its OWN patch onto its OWN slot,
         * note-offs honored (flags = 0). Mirrors the melodic loop. */
        for (uint8_t t = 0; t < rows; t++) {
            sequencer_kill_synth_voices(layer->synth_id[t]);
            amy_send_patch(layer->synth_id[t], layer->track_patch[t],
                           layer->num_voices, layer->synth_flags);
        }
        /* Every drum SYNTH slot loads a patch string, so a flush is always
         * owed - once, after the loop. */
        seq_flush_patch_fx(true, layer->synth_id[0]);
        return;
    }

    /* Melodic: push each row's own patch/flags to its own synth. In LAYER
     * scope every track_patch[] holds the layer patch, so the loop is the
     * same work it always was; in TRACK scope the rows differ. Voice count is
     * per-track - layer->num_voices, widened to the chord tone count on rows
     * carrying a chord preset, so voices are spent only where chords play. */
    bool string_patch = false;
    for (uint8_t t = 0; t < rows; t++) {
        uint8_t voices = seq_track_num_voices(layer, t);
        sequencer_kill_synth_voices(layer->synth_id[t]);
        const voice_params_t *vp = seq_track_vp(layer_idx, t);
        voice_unison_t uni = sequencer_core_get_track_unison(layer_idx, t);
        uni.count = unison_copies_for(layer->track_patch[t],
                                      uni.bypass ? 1u : uni.count, voices, uni.stereo);
        string_patch |= seq_apply_patch(layer->synth_id[t],
                                        layer->track_patch[t],
                                        voices,
                                        layer->synth_flags,
                                        vp->filter_authored,
                                        vp->filter.feedback,
                                        vp->filter.ks_duty_ofs,
                                        &uni);
        s_voices_applied[layer_idx][t] = voices;
    }
    seq_flush_patch_fx(string_patch, layer->synth_id[0]);
    sequencer_configure_melodic_envelope(layer_idx, rows);
    sequencer_configure_melodic_envelope1(layer_idx, rows);
    sequencer_configure_melodic_filter(layer_idx, rows);
    sequencer_configure_melodic_dist(layer_idx, rows);
    sequencer_configure_melodic_lfo(layer_idx, rows);
    /* Glide is a per-osc AMY setting that a voice rebuild clears - reassert. */
    seq_push_melodic_portamento_rows(layer, rows);
    /* The patch load just rewrote osc 0's baked algorithm - reassert the
     * live override (no-op without one). */
    seq_reassert_layer_fm_algo(layer, rows);
}

/* ── Public API — melodic patch ─────────────────────────────────────── */

/* Reconfigure a layer's synths with its scheduled events paused.
 *
 * Grid steps are repeating events inside AMY's sequencer, fired autonomously.
 * Leaving them live while a patch load rebuilds the voice/osc tables lets a
 * note-on resolve against half-updated mappings and strand an osc AUDIBLE
 * outside any voice, where no later kill can reach it (kills resolve through
 * the CURRENT voice map) - the intermittent "ringing that survives patch
 * changes". Same discipline as arp_rebuild(): clear the schedule, rebuild
 * (configure MUST kill sounding voices per track, their note-offs were just
 * cleared too), re-emit. sequencer_emit_step() is s_playing-gated, so the
 * resync no-ops while paused. Cost: the layer goes quiet for the events cleared
 * mid-flight; the re-emit restores absolute tick positions, keeping groove
 * phase. Also the reconfigure path for per-track voice-count changes (chord
 * assign/remove, slot resize) - see seq_core_internal.h. */
void sequencer_reconfigure_layer_paused(uint8_t layer_idx)
{
    sequencer_clear_layer_tags(layer_idx);
    /* Drop the trig engine's pending one-shots (ratchet + chord tone pairs)
     * too: a sub-hit scheduled moments ago must not resolve against the
     * half-rebuilt pool - same stranded-osc mechanism as above. */
    sequencer_core_trig_clear_all(layer_idx);
    sequencer_configure_synth(layer_idx);
    sequencer_resync_layer(layer_idx);
}

/* Per-layer patch access. The clamps below use SEQ_PATCH_ROUTABLE_MAX, the top
 * of the numbering space in sequencer_core.h. */

uint16_t sequencer_core_get_layer_patch(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return s_melodic_patch;
    return s_layers[layer_idx].patch;
}

void sequencer_core_set_layer_patch(uint8_t layer_idx, uint16_t patch_number)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_ROUTABLE_MAX);
    bool fanned = false;
    for (uint8_t t = 0; t < SEQ_TRACKS; t++) {
        if (layer->track_patch[t] != patch_number) fanned = true;
    }
    if (layer->patch == patch_number && !fanned) return;
    layer->patch = patch_number;
    /* The whole layer onto one timbre: track_patch[] is what configure reads,
     * so the fan-out IS the apply. Also the TRACK -> LAYER re-apply. */
    for (uint8_t t = 0; t < SEQ_TRACKS; t++) layer->track_patch[t] = patch_number;
    /* New patch = new baked-algorithm baseline; a stale override from the
     * previous patch must not ride the reconfigure below. */
    layer->fm_algo_override = SEQ_FM_ALGO_NONE;
    s_melodic_patch = patch_number;  /* the global accessor doubles as the
                                        display fallback and must track the
                                        last-touched layer (contract in
                                        seq_core_internal.h) */
    sequencer_reconfigure_layer_paused(layer_idx);
    ESP_LOGI(TAG, "L%u patch -> %u", (unsigned)layer_idx + 1u, (unsigned)patch_number);
}

uint16_t sequencer_core_get_melodic_track_patch(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return s_melodic_patch;
    return s_layers[layer_idx].track_patch[track];
}

void sequencer_core_set_melodic_track_patch(uint8_t layer_idx, uint8_t track,
                                            uint16_t patch_number)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_ROUTABLE_MAX);
    if (layer->track_patch[track] == patch_number) return;
    layer->track_patch[track] = patch_number;
    if (track == 0) layer->patch = patch_number;  /* header/display fallback */
    /* One override per layer, so a new patch on ANY row invalidates it. */
    layer->fm_algo_override = SEQ_FM_ALGO_NONE;
    s_melodic_patch = patch_number;
    /* Whole-layer reconfigure: the known-good path. Rebuilding one row alone
     * is a later optimisation, not a correctness requirement. */
    sequencer_reconfigure_layer_paused(layer_idx);
    ESP_LOGI(TAG, "L%u T%u patch -> %u", (unsigned)layer_idx + 1u,
             (unsigned)track + 1u, (unsigned)patch_number);
}

uint8_t sequencer_core_get_patch_scope(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return SEQ_PATCH_SCOPE_LAYER;
    return s_layers[layer_idx].patch_scope;
}

void sequencer_core_set_patch_scope(uint8_t layer_idx, uint8_t scope)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    if (scope > SEQ_PATCH_SCOPE_TRACK) return;
    layer->patch_scope = scope;
    /* Back to LAYER: the header patch and track 0's unison win, re-fanned
     * over every row. Per-row choices are deliberately not remembered. The
     * patch fan's rebuild (when one is owed) also lands the unison. */
    if (scope == SEQ_PATCH_SCOPE_LAYER) {
        bool patch_fan_needed = false;
        for (uint8_t t = 0; t < SEQ_TRACKS; t++) {
            if (layer->track_patch[t] != layer->patch) patch_fan_needed = true;
        }
        voice_unison_t u0 = sequencer_core_get_track_unison(layer_idx, 0);
        uint8_t push = 0u;
        bool shape = seq_unison_store_layer(layer_idx, &u0, &push);
        if (patch_fan_needed) sequencer_core_set_layer_patch(layer_idx, layer->patch);
        else                  seq_unison_apply(layer_idx, shape, push);
    }
    ESP_LOGI(TAG, "L%u patch scope -> %s", (unsigned)layer_idx + 1u,
             scope == SEQ_PATCH_SCOPE_TRACK ? "TRACK" : "LAYER");
}

/* Re-apply the layer's patch and every authored parameter to its synth slots.
 * The exact-state restore for cancelling a live preview on a never-authored
 * row, whose state came from the patch and cannot be re-pushed from the store. */
void sequencer_core_reload_layer_synth(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_MELODIC) return;
    sequencer_reconfigure_layer_paused(layer_idx);
    ESP_LOGI(TAG, "L%u synth reloaded (preview cancel)", (unsigned)layer_idx + 1u);
}

/* ── Live FM voice edits ──────────────────────────────────────────────────── */

#if CONFIG_SYNTH_CUSTOM_FM
void sequencer_core_fm_voice_changed(uint8_t what)
{
    for (uint8_t i = 0; i < s_num_layers; i++) {
        seq_layer_t *layer = &s_layers[i];
        if (layer->type != SEQ_LAYER_MELODIC) continue;
        for (uint8_t t = 0; t < layer->num_tracks; t++) {
            if (layer->track_patch[t] != SEQ_PATCH_FM_CUSTOM) continue;
            fm_voice_push(layer->synth_id[t], &s_fm_voice, what);
        }
    }
    /* The other engines can play FM_CUSTOM too; each checks its own patch. */
    arp_core_fm_voice_changed(what);
    drone_core_fm_voice_changed(what);
    drop_core_fm_voice_changed(what);
#if CONFIG_SYNTH_WIRELESS
    live_play_fm_voice_changed(what);
#endif
}
#endif

/* ── Live FM algorithm stepping (Shift+Turn on the SEQ screen) ──────────── */

/* Baked algorithm number of each built-in DX7 patch (the 'o' command in its
 * patch string), so stepping starts from where the patch actually is instead
 * of jumping to 0. Transcribed from components/amy/src/patches.h; regenerate
 * after an AMY re-vendor with:
 *   python3 -c "import re; s=open('components/amy/src/patches.h').read();
 *     print([int(re.search(r'o(\d+)', p[1]).group(1)) for p in
 *     re.findall(r'/\*\s*(\d+):[^*]*\*+/\s*\"((?:[^\"\\\\]|\\\\.)*)\"', s)
 *     if 128 <= int(p[0]) <= 255])" */
static const uint8_t s_dx7_baked_algo[128] = {
    22, 22, 18,  2,  2, 15,  2, 19, 18,  3,  5,  8, 16, 18, 16, 17,
    32, 19,  5,  3, 23,  7,  2, 16,  5,  5, 15, 16, 18,  7,  5, 10,
    18,  3, 12,  5,  5,  5, 31, 30,  3,  3,  4,  4, 29, 29,  5, 29,
     3, 25,  6, 16,  3,  8, 14, 14, 14,  3, 14,  8,  3,  3, 17, 17,
     5, 18,  3, 17, 18,  2,  2,  2, 15,  2,  2, 22,  2, 22,  8, 22,
     6,  1,  1,  7,  5,  7,  5,  7,  6, 16, 17, 27,  6, 18,  7, 14,
    22, 22, 22,  1, 16,  7,  2,  5, 22, 22, 22,  3, 25, 25,  3,  9,
     3,  5,  5,  5,  5,  3,  5,  1, 32, 18, 31,  1,  7, 17, 17, 16,
};

/* True when the layer's patch puts an ALGO control osc at voice-relative
 * osc 0, i.e. an algorithm event has something to land on. FM_CUSTOM is
 * excluded: its algorithm lives in s_fm_voice (stepped separately below). */
static bool seq_layer_patch_has_algo(uint16_t patch)
{
    if (patch >= SEQ_PATCH_DX7_BASE && patch <= SEQ_PATCH_DX7_MAX) return true;
#if CONFIG_SYNTH_CUSTOM_FM
    if (patch >= SEQ_PATCH_FM_BASE && patch < SEQ_PATCH_FM_CUSTOM) return true;
#endif
    return false;
}

/* Send one algorithm value to osc 0 (the ALGO control osc) of every ALGO-capable
 * row of the layer (osc addressing: voice_config.h, "Reach"). One override per
 * layer, applied to every ALGO row - rows on some other patch have no control
 * osc for it to land on and are skipped. The FM-preset voices
 * author ENVELOPE_NORMAL on osc 0, which the ALGORITHM delta force-switches to
 * DX7 curves - re-assert it in the same event (the eg_type delta applies after
 * the algorithm one). DX7-bank patches keep the DX7 curves their own patch load
 * installs, so nothing to re-assert there. */
static void seq_push_layer_fm_algo(const seq_layer_t *layer, uint8_t algo,
                                   uint8_t rows)
{
    for (uint8_t t = 0; t < rows; t++) {
        if (!seq_layer_patch_has_algo(layer->track_patch[t])) continue;
        amy_event *e = amy_helpers_event_begin();
        e->synth     = layer->synth_id[t];
        e->osc       = 0;
        e->algorithm = algo;
        if (layer->track_patch[t] >= SEQ_PATCH_FM_BASE) e->eg_type[0] = ENVELOPE_NORMAL;
        amy_helpers_event_send(e);
    }
}

/* Reconfigure-path reassert: a patch (re)load rewrites osc 0 with the baked
 * algorithm, so the override must ride every configure - the same discipline
 * as the portamento and FX reasserts above. No-op without an override. */
static void seq_reassert_layer_fm_algo(const seq_layer_t *layer, uint8_t rows)
{
    if (layer->fm_algo_override == SEQ_FM_ALGO_NONE) return;
    seq_push_layer_fm_algo(layer, layer->fm_algo_override, rows);
}

int sequencer_core_cycle_layer_fm_algo(uint8_t layer_idx, int dir)
{
    if (layer_idx >= s_num_layers) return -1;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return -1;

    int n = (int)amy_num_algorithms;
    int step = (dir > 0) ? 1 : -1;

#if CONFIG_SYNTH_CUSTOM_FM
    for (uint8_t t = 0; t < layer->num_tracks; t++) {
        if (layer->track_patch[t] != SEQ_PATCH_FM_CUSTOM) continue;
        /* The custom voice's algorithm is an authored field: step the voice
         * store itself (shared with the FM screen and the arp), no shadow. One
         * row on the patch is enough - the voice is global. The ring is rows
         * 1..N-1 then the authored custom topology, which the banner shows as
         * DISPLAY_ALGO_BANNER_CUSTOM. */
        uint8_t a = fm_voice_step_algorithm(&s_fm_voice, step);
        sequencer_core_fm_voice_changed(FM_PUSH_ROUTING);
        return (a == FM_ALGO_CUSTOM) ? DISPLAY_ALGO_BANNER_CUSTOM : (int)a;
    }
#endif
    /* The layer acts if ANY row is ALGO-capable; the first such row supplies
     * the baked baseline, since the override itself is one per layer. */
    uint16_t p = 0;
    bool has_algo = false;
    for (uint8_t t = 0; t < layer->num_tracks; t++) {
        if (seq_layer_patch_has_algo(layer->track_patch[t])) {
            p = layer->track_patch[t];
            has_algo = true;
            break;
        }
    }
    if (!has_algo) return -1;

    int base;
    if (layer->fm_algo_override != SEQ_FM_ALGO_NONE) {
        base = layer->fm_algo_override;
    } else if (p <= SEQ_PATCH_DX7_MAX) {
        base = s_dx7_baked_algo[p - SEQ_PATCH_DX7_BASE];
    } else {
        base = 0;   /* every fixed FM preset bakes algorithm 0 */
    }
    int a = (base + step + n) % n;
    layer->fm_algo_override = (uint8_t)a;
    seq_push_layer_fm_algo(layer, (uint8_t)a, layer->num_tracks);
    ESP_LOGI(TAG, "L%u FM algo -> %d", (unsigned)layer_idx + 1u, a);
    return a;
}

/* ── Live additive voice edits ────────────────────────────────────────────── */

#if CONFIG_SYNTH_ADDITIVE
void sequencer_core_additive_voice_changed(void)
{
    for (uint8_t i = 0; i < s_num_layers; i++) {
        seq_layer_t *layer = &s_layers[i];
        if (layer->type != SEQ_LAYER_MELODIC) continue;
        for (uint8_t t = 0; t < layer->num_tracks; t++) {
            if (layer->track_patch[t] != SEQ_PATCH_ADDITIVE_CUSTOM) continue;
            additive_voice_push_live(layer->synth_id[t], &s_additive_voice);
        }
    }
    /* The arp and the drone can play ADDITIVE_CUSTOM too; each checks its
     * own patch. */
    arp_core_additive_voice_changed();
    drone_core_additive_voice_changed();
}
#endif

/* ── Drum per-track patch (curated Juno list) ────────────────────────────── */

/* Set one drum track's patch (expected to be a curated-list member) and reload
 * just that track's synth slot. */
void sequencer_core_set_drum_patch(uint8_t layer_idx, uint8_t track,
                                   uint16_t patch_number)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_DRUM) return;
    if (layer->track_patch[track] == patch_number) return;

    layer->track_patch[track] = patch_number;
    if (track == 0) layer->patch = patch_number;  /* keep display fallback live */

    /* In PCM mode the slot is a PCM player: store the selection for the switch
     * back to SYNTH, but pushing a patch load now would clobber the PCM osc. */
    if (s_drum_engine == SEQ_DRUM_PCM) {
        ESP_LOGI(TAG, "drum L%u T%u patch -> %u (stored; PCM active)",
                 layer_idx + 1u, track + 1u, (unsigned)patch_number);
        return;
    }

    /* Reload only this track's slot, with the layer's schedule paused around
     * the load (see sequencer_reconfigure_layer_paused for why). */
    sequencer_clear_layer_tags(layer_idx);
    sequencer_kill_synth_voices(layer->synth_id[track]);
    amy_send_patch(layer->synth_id[track], patch_number,
                   seq_clamp_patch_voices(patch_number, layer->num_voices),
                   layer->synth_flags);
    sequencer_resync_layer(layer_idx);

    /* A drum patch is always a string, so the flush is always owed. */
    seq_flush_patch_fx(true, layer->synth_id[track]);

    ESP_LOGI(TAG, "drum L%u T%u patch -> %u",
             layer_idx + 1u, track + 1u, (unsigned)patch_number);
}

uint16_t sequencer_core_get_drum_patch(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return 0;
    return s_layers[layer_idx].track_patch[track];
}

/* Step one drum track's patch `dir` entries through the curated list, wrapping.
 * Returns the newly-applied patch number. */
uint16_t sequencer_core_cycle_drum_patch(uint8_t layer_idx, uint8_t track,
                                         int dir)
{
#if CONFIG_SYNTH_DRUM_SYNTH_MODE
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return 0;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_DRUM) return 0;

    uint16_t next = patch_domain_step(&s_drum_domain, layer->track_patch[track], dir);
    sequencer_core_set_drum_patch(layer_idx, track, next);
    return next;
#else
    (void)layer_idx; (void)track; (void)dir;
    return 0;
#endif
}

/* ── Drum sound source (Synth vs PCM) ───────────────────────────────────── */

void sequencer_core_set_drum_engine(seq_drum_engine_t engine)
{
    if (engine != SEQ_DRUM_SYNTH && engine != SEQ_DRUM_PCM) return;
#if !CONFIG_SYNTH_DRUM_SYNTH_MODE
    /* Synth engine compiled out: coerce to PCM so a stored SYNTH selection
     * does not mute the drum layer. */
    engine = SEQ_DRUM_PCM;
#endif
    if (s_drum_engine == engine) return;
    s_drum_engine = engine;

    /* Reconfigure every drum layer's slots in place. Grid/velocity/pitch and
     * scheduled events are untouched, so the pattern keeps playing. */
    for (uint8_t i = 0; i < s_num_layers; i++) {
        if (s_layers[i].type == SEQ_LAYER_DRUM) {
            sequencer_reconfigure_layer_paused(i);
        }
    }
    ESP_LOGI(TAG, "drum engine -> %s",
             engine == SEQ_DRUM_PCM ? "PCM" : "SYNTH");
}

seq_drum_engine_t sequencer_core_get_drum_engine(void)
{
    return s_drum_engine;
}

void sequencer_core_set_drum_pcm_preset(uint8_t layer_idx, uint8_t track,
                                        uint16_t preset_number)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_DRUM) return;

    (void)drum_pcm_preset_for(layer_idx, track);   /* seed defaults first */
    s_drum_pcm_preset[layer_idx][track] = preset_number;
    /* Window the new preset in (and let the old one go) before the osc is
     * pointed at it; the reset below stops the osc reading the old one. */
    drum_cache_sync();

    /* A row the layer has not built has no osc to reload; the store above is
     * what a later grow or save reads. */
    if (s_drum_engine == SEQ_DRUM_PCM && track < s_layers[layer_idx].num_tracks) {
        /* Reset the osc before reconfiguring, so any stray coefficient state
         * (a software-LFO push, filter residue) is wiped on every preset
         * change instead of surviving until the next full re-alloc. reset_osc
         * is voice-relative when synth is set. */
        amy_event *e = amy_helpers_event_begin();
        e->synth     = s_layers[layer_idx].synth_id[track];
        e->reset_osc = 0;
        amy_helpers_event_send(e);

        /* Live-reload just this track's osc. */
        e = amy_helpers_event_begin();
        e->synth  = s_layers[layer_idx].synth_id[track];
        e->osc    = 0;
        e->wave   = PCM;
        e->preset = preset_number;
        if (s_drum_pcm_mode[layer_idx][track])
            e->mode = s_drum_pcm_mode[layer_idx][track];
        amy_helpers_event_send(e);

        /* The reset also cleared the envelope and filter - re-seed and
         * re-apply the row's voice params. */
        sequencer_configure_drum_pcm_track_params(layer_idx, track);
    }
    ESP_LOGI(TAG, "drum L%u T%u PCM preset -> %u",
             layer_idx + 1u, track + 1u, (unsigned)preset_number);
}

void sequencer_core_set_drum_pcm_mode(uint8_t layer_idx, uint8_t track,
                                      uint8_t pcm_mode)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_DRUM) return;
    if (s_drum_pcm_mode[layer_idx][track] == pcm_mode) return;

    s_drum_pcm_mode[layer_idx][track] = pcm_mode;

    /* Mode is applied together with wave/preset on the osc (AMY assigns MODE
     * and PRESET as one block), so a live change rides the preset reload
     * path - which also re-applies envelope and hat HPF after its reset. */
    if (s_drum_engine == SEQ_DRUM_PCM) {
        sequencer_core_set_drum_pcm_preset(layer_idx, track,
                                           drum_pcm_preset_for(layer_idx, track));
    }
}

uint8_t sequencer_core_get_drum_pcm_mode(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return 0;
    return s_drum_pcm_mode[layer_idx][track];
}

void seq_drum_copy_row_sound(uint8_t layer_idx, uint8_t dst, uint8_t src)
{
    if (layer_idx >= MAX_LAYERS || dst >= SEQ_TRACKS || src >= SEQ_TRACKS) return;
    s_drum_pcm_preset[layer_idx][dst] = drum_pcm_preset_for(layer_idx, src);
    s_drum_pcm_mode[layer_idx][dst]   = s_drum_pcm_mode[layer_idx][src];
}

uint16_t sequencer_core_cycle_drum_pcm_preset(uint8_t layer_idx, uint8_t track,
                                              int dir)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return 0;
    if (s_layers[layer_idx].type != SEQ_LAYER_DRUM) return 0;

    /* Combined drum sample domain: the ROM bank (0 .. pcm_wavetable_base-1,
     * that base being the first non-drum map entry) then the gamma9001 banks
     * (256..391) when their blob is mounted, walked as one wrapping list via a
     * linear index. Memory presets (sample_rec overrides, outside both ranges)
     * step back into the domain at the near end. */
    uint16_t bound = pcm_wavetable_base;
    if (bound == 0) return 0;
    uint16_t total = bound + (drum_gamma_available() ? SEQ_GAMMA_PCM_COUNT : 0);

    uint16_t cur = drum_pcm_preset_for(layer_idx, track);
    int li_cur;
    if (cur < bound) {
        li_cur = (int)cur;
    } else if (cur >= SEQ_GAMMA_PCM_FIRST &&
               cur < SEQ_GAMMA_PCM_FIRST + SEQ_GAMMA_PCM_COUNT &&
               total > bound) {
        li_cur = (int)bound + (int)(cur - SEQ_GAMMA_PCM_FIRST);
    } else {
        /* Memory preset (or unreachable gamma preset): enter at the near end. */
        li_cur = (dir > 0) ? -1 : 0;
    }

    int li_next = (li_cur + (dir > 0 ? 1 : -1) + (int)total) % (int)total;
    uint16_t next = (li_next < (int)bound)
        ? (uint16_t)li_next
        : (uint16_t)(SEQ_GAMMA_PCM_FIRST + (uint16_t)(li_next - (int)bound));
    sequencer_core_set_drum_pcm_preset(layer_idx, track, next);
    return next;
}

/* ── Drum source selector (see sequencer_core.h) ──
 * Domain layout: [Synth]* + s_drum_banks[0] (808 ROM) + gamma banks. The
 * Synth entry exists only when compiled in; the gamma entries only while the
 * sample blob is mounted. */
#if CONFIG_SYNTH_DRUM_SYNTH_MODE
#define DRUM_SOURCE_SYNTH_ENTRIES 1u
#else
#define DRUM_SOURCE_SYNTH_ENTRIES 0u
#endif

uint8_t sequencer_core_drum_source_count(void)
{
    uint8_t banks = drum_gamma_available() ? SEQ_DRUM_BANK_COUNT : 1;
    return (uint8_t)(DRUM_SOURCE_SYNTH_ENTRIES + banks);
}

const char *sequencer_core_drum_source_name(uint8_t idx)
{
#if CONFIG_SYNTH_DRUM_SYNTH_MODE
    if (idx == 0) return "Synth";
#endif
    uint8_t bank = (uint8_t)(idx - DRUM_SOURCE_SYNTH_ENTRIES);
    if (bank >= SEQ_DRUM_BANK_COUNT) return "?";
    return s_drum_banks[bank].name;
}

uint8_t sequencer_core_get_drum_source(void)
{
#if CONFIG_SYNTH_DRUM_SYNTH_MODE
    if (s_drum_engine == SEQ_DRUM_SYNTH) return 0;
#endif
    return (uint8_t)(DRUM_SOURCE_SYNTH_ENTRIES + s_drum_bank);
}

uint8_t sequencer_core_get_drum_bank(void)
{
    return s_drum_bank;
}

void sequencer_core_restore_drum_bank(uint8_t bank)
{
    if (DRUM_SOURCE_SYNTH_ENTRIES + bank >= sequencer_core_drum_source_count()) bank = 0;
    s_drum_bank = bank;
}

void sequencer_core_set_drum_source(uint8_t idx)
{
    if (idx >= sequencer_core_drum_source_count()) return;

#if CONFIG_SYNTH_DRUM_SYNTH_MODE
    if (idx == 0) {
        sequencer_core_set_drum_engine(SEQ_DRUM_SYNTH);
        return;
    }
#endif
    uint8_t bank = (uint8_t)(idx - DRUM_SOURCE_SYNTH_ENTRIES);
    s_drum_bank = bank;
    const seq_drum_bank_t *b = &s_drum_banks[bank];

    /* Seed every drum layer's tracks with the bank's role defaults - preset
     * AND pitch (the bank's notes[] are ear-tuned per kit; keeping the old
     * track pitch across a kit change mispitches samples whose useful range
     * differs, e.g. bass drums seeded inaudibly low). set_drum_pcm_preset
     * live-reloads each osc when PCM is already active; the engine switch
     * below covers the Synth->PCM case. set_track_midi_note is the full
     * user-edit path (clamp, step rewrite, live re-emit, preview), so a bank
     * pick also auditions the new kit at its seeded pitches. Preset first:
     * the note preview must sound the new sample. */
    for (uint8_t i = 0; i < s_num_layers; i++) {
        if (s_layers[i].type != SEQ_LAYER_DRUM) continue;
        for (uint8_t t = 0; t < s_layers[i].num_tracks; t++) {
            sequencer_core_set_drum_pcm_preset(i, t, b->roles[seq_default_row(t)]);
            sequencer_core_set_track_midi_note(i, t, b->notes[seq_default_row(t)]);
        }
    }
    sequencer_core_set_drum_engine(SEQ_DRUM_PCM);
    ESP_LOGI(TAG, "drum bank -> %s (presets %u..%u)",
             b->name, (unsigned)b->first, (unsigned)(b->first + b->count - 1));
}

uint16_t sequencer_core_get_drum_pcm_preset(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= s_num_layers || track >= SEQ_TRACKS) return 0;
    return drum_pcm_preset_for(layer_idx, track);
}

/* ── Arpeggiator support ─────────────────────────────────────────────────── */

uint8_t sequencer_core_arp_synth(void)  { return SEQ_ARP_SYNTH; }
uint8_t sequencer_core_arp_voices(void) { return SEQ_ARP_VOICES; }
uint32_t sequencer_core_arp_tag_base(void) { return SEQ_ARP_TAG_BASE; }

/* ── Ball drop support ───────────────────────────────────────────────────── */

uint32_t sequencer_core_drop_tag_base(void) { return SEQ_DROP_TAG_BASE; }

uint8_t sequencer_core_clamp_melodic_note(int32_t midi_note)
{
    return SEQ_CLAMP_U8(midi_note, SEQ_MEL_NOTE_MIN, SEQ_MEL_NOTE_MAX);
}

int sequencer_core_patch_voice_osc(uint16_t patch)
{
    return (patch >= SEQ_PATCH_FM_BASE && patch <= SEQ_PATCH_FM_MAX) ? 0 : -1;
}

void sequencer_core_push_envelope(uint8_t synth, const seq_env_t *env)
{
    sequencer_core_push_envelope_osc(synth, -1, env);
}

void sequencer_core_push_envelope_osc(uint8_t synth, int osc, const seq_env_t *env)
{
    if (env == NULL) return;
    float sustain = (float)env->sustain_pct / 100.0f;

    amy_event *e = amy_helpers_event_begin();
    e->synth         = synth;
    if (osc >= 0) e->osc = (uint16_t)osc;
    e->bp_is_set[0]  = 1;
    e->eg_type[0]    = env->eg_type;
    uint32_t attack_ms  = SEQ_CLAMP_U32(env->attack_ms,
                                        VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    uint32_t release_ms = SEQ_CLAMP_U32(env->release_ms,
                                        VOICE_ENV_RELEASE_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    e->eg0_times[0]  = attack_ms;
    e->eg0_values[0] = 1.0f;
    e->eg0_times[1]  = env->decay_ms;
    e->eg0_values[1] = sustain;
    e->eg0_times[2]  = release_ms;
    e->eg0_values[2] = 0.0f;
    amy_helpers_event_send(e);
}

void sequencer_core_push_envelope_eg1(uint8_t synth, uint8_t osc, const seq_env_t *env)
{
    if (env == NULL) return;
    float sustain = (float)env->sustain_pct / 100.0f;

    amy_event *e = amy_helpers_event_begin();
    e->synth         = synth;
    e->osc           = osc;
    e->bp_is_set[1]  = 1;
    e->eg_type[1]    = env->eg_type;
    uint32_t attack_ms  = SEQ_CLAMP_U32(env->attack_ms,
                                        VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    uint32_t release_ms = SEQ_CLAMP_U32(env->release_ms,
                                        VOICE_ENV_RELEASE_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    e->eg1_times[0]  = attack_ms;
    e->eg1_values[0] = 1.0f;
    e->eg1_times[1]  = env->decay_ms;
    e->eg1_values[1] = sustain;
    e->eg1_times[2]  = release_ms;
    e->eg1_values[2] = 0.0f;
    amy_helpers_event_send(e);
}

/* Push the layer's glide time to each row's slot. Mirrors arp_push_portamento():
 * a bare portamento_ms event (no velocity) fans out to every voice's base osc,
 * where AMY applies portamento_alpha as a logfreq low-pass. 0 ms = off.
 * Melodic-only config path; drum layers never call this. */
static void seq_push_melodic_portamento_rows(const seq_layer_t *layer,
                                             uint8_t rows)
{
    for (uint8_t t = 0; t < rows; t++) {
        amy_event *e = amy_helpers_event_begin();
        e->synth         = layer->synth_id[t];
        e->portamento_ms = layer->portamento_ms;
        amy_helpers_event_send(e);
    }
}

void sequencer_core_push_melodic_portamento(uint8_t layer_idx)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    seq_push_melodic_portamento_rows(layer, layer->num_tracks);
}

void sequencer_core_arp_configure(uint16_t patch_number, uint8_t num_voices,
                                  bool filter_authored, float ks_feedback,
                                  float ks_duty_ofs, const voice_unison_t *uni)
{
    /* Full catalog, same kind dispatch as melodic. */
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_FULL_MAX);
    /* Osc topology changes between kinds, so kill sounding voices before the
     * pool is rebuilt. */
    sequencer_kill_synth_voices(SEQ_ARP_SYNTH);
    bool string_patch = seq_apply_patch(SEQ_ARP_SYNTH, patch_number,
                                        num_voices, 0,
                                        filter_authored, ks_feedback,
                                        ks_duty_ofs, uni);
    seq_flush_patch_fx(string_patch, SEQ_ARP_SYNTH);
    ESP_LOGI(TAG, "arp synth %u patch -> %u (%u voices)",
             (unsigned)SEQ_ARP_SYNTH, (unsigned)patch_number, (unsigned)num_voices);
}

void sequencer_core_drop_configure(uint8_t synth, uint16_t patch_number,
                                   uint8_t num_voices, bool filter_authored,
                                   float ks_feedback, float ks_duty_ofs,
                                   const voice_unison_t *uni)
{
    if (synth != DROP_SYNTH && synth != DROP_SUB_SYNTH) return;
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_FULL_MAX);
    /* As the arp: the osc topology changes between kinds, so kill sounding
     * voices before the pool is rebuilt. */
    sequencer_kill_synth_voices(synth);
    bool string_patch = seq_apply_patch(synth, patch_number, num_voices, 0,
                                        filter_authored, ks_feedback,
                                        ks_duty_ofs, uni);
    seq_flush_patch_fx(string_patch, synth);
    /* A loop re-emitted mid-loop schedules note-offs whose note-ons are
     * already past, which AMY's instrument would report from the render
     * task. The builders of the non-string kinds take no flags, so the flag
     * goes to the built instrument on its own. */
    amy_event *e = amy_helpers_event_begin();
    e->synth       = synth;
    e->synth_flags = SYNTH_FLAGS_NO_NOTE_WARNINGS;
    amy_helpers_config_send(e);
    ESP_LOGI(TAG, "drop synth %u patch -> %u (%u voices)",
             (unsigned)synth, (unsigned)patch_number, (unsigned)num_voices);
}

/* The AMY synth slot backing a layer's row, melodic or drum: synth_id[track],
 * SEQ_DRUM_SYNTH_BASE + track on the drum layer, a slot of the layer's
 * melodic block otherwise. Exposed so UI code addressing the row's real voices
 * (the live filter overlay) need not duplicate the layer/track -> slot
 * mapping, which is assigned at layer build time and is not derivable from
 * the indices. Returns 0 out of range - never a track slot (synth_slots.h) -
 * so 0 means "no such row". */
uint8_t sequencer_core_get_track_synth(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= MAX_LAYERS || track >= SEQ_TRACKS) {
        return 0;
    }
    return s_layers[layer_idx].synth_id[track];
}

void sequencer_core_configure_synth_slot(uint8_t synth_id, uint16_t patch_number,
                                         uint8_t num_voices, const voice_unison_t *uni)
{
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_FULL_MAX);
    /* Kill sounding voices before the pool is rebuilt (as in the arp path). */
    sequencer_kill_synth_voices(synth_id);
    bool string_patch = seq_apply_patch(synth_id, patch_number, num_voices,
                                        0, false, 0.0f, 0.0f, uni);
    seq_flush_patch_fx(string_patch, synth_id);
    ESP_LOGI(TAG, "synth %u patch -> %u (%u voices)",
             (unsigned)synth_id, (unsigned)patch_number, (unsigned)num_voices);
}
