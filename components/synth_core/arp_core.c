#include "arp_core.h"
#include "sequencer_core.h"
#include "custompatches/fm_voice.h"  /* s_fm_voice + fm_voice_push_live (FM_CUSTOM) */
#include "custompatches/additive_voice.h"  /* s_additive_voice + push_live (ADDITIVE_CUSTOM) */
#include "amy_helpers.h"   /* amy_helpers_event_begin/send */
#include "voice_config.h"  /* canonical LFO depth scalars + shared wave map */
#include "lfo_bank.h"      /* shared LFO synths (lfo_bank_bind) */
#include "synth_level.h"   /* synth_level_set_sw_lfo (software-stepper AMP) */
#include "seq_core_config.h" /* SEQ_LFO_SW_MAX_HZ (software-stepper rate cap) */
#include "quantizer.h"
#include "seq_clamp.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "diag_heap.h"
#include <math.h>
#include <string.h>

#ifndef CONFIG_SEQ_ARP_DEFAULT_ENABLED
#define CONFIG_SEQ_ARP_DEFAULT_ENABLED 0
#endif
#ifndef CONFIG_SEQ_ARP_DEFAULT_SCALE
#define CONFIG_SEQ_ARP_DEFAULT_SCALE 0   /* Chromatic */
#endif
#ifndef CONFIG_SEQ_ARP_DEFAULT_ROOT_NOTE
#define CONFIG_SEQ_ARP_DEFAULT_ROOT_NOTE 40  /* E2 */
#endif
#ifndef CONFIG_SEQ_ARP_DEFAULT_GATE_PCT
#define CONFIG_SEQ_ARP_DEFAULT_GATE_PCT 75
#endif
#ifndef CONFIG_SEQ_ARP_DEFAULT_OCTAVES
#define CONFIG_SEQ_ARP_DEFAULT_OCTAVES 1
#endif
#ifndef CONFIG_SEQ_ARP_DEFAULT_PATCH
#define CONFIG_SEQ_ARP_DEFAULT_PATCH 138  /* DX7 E.Piano, matches melodic default */
#endif

/* Octaves of EG1 filter-cutoff sweep once the arp filter is authored+enabled.
 * Fixed: the arp exposes EG1 *timing*, not its depth. */
#define ARP_FILTER_EG1_DEPTH_OCT 3.0f

static const char *TAG = "arp_core";

_Static_assert(NOTE_DIV_PPQ == AMY_SEQUENCER_PPQ, "note_div ticks are AMY sequencer ticks");

typedef struct {
    bool       enabled;
    bool       solo_muted;    /* silenced because something is soloed; kept
                                 apart from `enabled` so the user's own on/off
                                 survives a solo round-trip                 */
    bool       muted;         /* user mute; like solo_muted, leaves `enabled`
                                 alone                                       */
    arp_dir_t  dir;
    uint8_t    octaves;       /* 1..ARP_OCT_MAX */
    note_div_t rate;
    uint8_t    gate_pct;      /* 10..100 */
    int16_t    slots[ARP_MAX_SLOTS];  /* raw chromatic MIDI, -1 = empty */
    uint8_t    scale_index;
    uint8_t    root_note;
    arp_quant_mode_t quant_mode;  /* what arp_snap snaps to; CHORD at init */
    uint16_t     patch;          /* full melodic catalog, 0..SEQ_PATCH_FULL_MAX */
    voice_params_t vp;           /* shared voice params: env, EG1, filter, LFO,
                                    each with its deferred-authority flag, plus
                                    amp_trim scaled into note velocity at emit
                                    time. */
    uint16_t     portamento_ms;  /* glide time, 0=off. The memset default matches
                                    AMY's own reset value, so no explicit init. */
    voice_unison_t unison;       /* count 0 = never set (arp_get_unison defaults) */
    uint8_t      repeat_rate;    /* 1/2/4/8 (arp_params_t) */
} arp_state_t;

static arp_state_t s_arp;

/* Refresh coalescing: setters mark dirty; arp_core_service() re-emits once per
 * UI frame. A re-emit clears + re-schedules up to ARP_MAX_STEPS events through
 * the shared AMY event mutex, so coalescing keeps an encoder spin from bursting
 * mutex traffic on Core 0. */
static volatile bool s_arp_dirty = false;

static inline void arp_mark_dirty(void) { s_arp_dirty = true; }

/* Max distinct arp steps we can schedule: the arp tag window, at two tags per
 * step (on + on+1), sized for the longer of a full cycle and an unrolled bar
 * (seq_core_config.h). */
#define ARP_MAX_STEPS (SEQ_ARP_TAG_COUNT / 2u)

/* ── Helpers ─────────────────────────────────────────────────────────── */

/* Shared ascending bubble sort for collect helpers. */
static void arp_sort_asc(uint8_t *out, uint8_t n)
{
    for (uint8_t i = 0; i + 1 < n; i++)
        for (uint8_t j = 0; j + 1 < n - i; j++)
            if (out[j] > out[j + 1]) { uint8_t t = out[j]; out[j] = out[j+1]; out[j+1] = t; }
}

/* UP mode: REST is a transparent skip — all non-empty notes are collected.
 * Returns sorted ascending; caller uses sorted[note_idx] directly. */
static uint8_t arp_collect_up(uint8_t out[ARP_MAX_SLOTS])
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < ARP_MAX_SLOTS; i++) {
        if (s_arp.slots[i] == -1) break;          /* empty sentinel: stop */
        if (s_arp.slots[i] == ARP_REST) continue; /* REST in UP: skip */
        out[n++] = (uint8_t)s_arp.slots[i];
    }
    arp_sort_asc(out, n);
    return n;
}

/* DOWN mode: identical skip-REST logic to UP; caller reverses with
 * sorted[count-1-note_idx]. */
static uint8_t arp_collect_down(uint8_t out[ARP_MAX_SLOTS])
{
    return arp_collect_up(out);
}

/* Rate rounded down to 1/2/4/8; 0 reads as 1. */
static uint8_t arp_repeat_clamp(uint8_t n)
{
    return (n >= 8u) ? 8u : (n >= 4u) ? 4u : (n >= 2u) ? 2u : 1u;
}

/* Snap a chromatic note per the quant mode. OWN: the arp's own scale/root.
 * CHORD: the progression chord the rows are playing, rooted in octave 4 as the
 * global path is; with no chord applied it falls through to GLOBAL. GLOBAL: the
 * global quantizer, where a disabled quantizer means no snapping at all. */
static uint8_t arp_snap(uint8_t chromatic)
{
    uint8_t root      = s_arp.root_note;
    uint8_t scale_idx = s_arp.scale_index;
    if (s_arp.quant_mode != ARP_QUANT_OWN) {
        uint8_t pc;
        if (s_arp.quant_mode == ARP_QUANT_CHORD &&
            sequencer_core_progression_arp_chord(&pc, &scale_idx)) {
            root = (uint8_t)(60u + pc);
        } else if (!sequencer_core_get_quantizer_enabled()) {
            return sequencer_core_clamp_melodic_note((int32_t)chromatic);
        } else {
            root      = sequencer_core_get_quantizer_root_note();
            scale_idx = sequencer_core_get_quantizer_scale();
        }
    }
    const musical_scale_t *scale = quantizer_get_scale(scale_idx);
    uint8_t snapped = quantizer_snap_midi_note(chromatic, root, scale);
    return sequencer_core_clamp_melodic_note((int32_t)snapped);
}

/* Clear every possible arp tag slot (removes all scheduled repeating events). */
void arp_core_clear_all(void)
{
    uint32_t base = sequencer_core_arp_tag_base();
    for (uint8_t i = 0; i < ARP_MAX_STEPS; i++) {
        sequencer_core_arp_clear_note(base + (uint32_t)i * 2u);
    }
}

/* All-notes-off for the arp synth. MUST follow every arp_core_clear_all() that
 * can run while notes sound: clearing also removes the scheduled note-OFF tags,
 * so a ringing note loses the only event that would ever silence it and hangs
 * at sustain forever. */
static void arp_kill_voices(void)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth    = sequencer_core_arp_synth();
    e->velocity = 0.0f;
    amy_helpers_event_send(e);
}

/* The spec's stereo flag as arp_get_unison serves it (defaults included). */
static bool arp_unison_stereo(void)
{
    voice_unison_t u;
    arp_get_unison(&u);
    return u.stereo != 0u;
}

/* Effective unison copies the arp slot is built with: the stored count (1
 * under bypass) through the shared clamp (a never-set count of 0 gives 1). */
static uint8_t arp_unison_copies(void)
{
    return sequencer_core_unison_copies_for(s_arp.patch,
                                            s_arp.unison.bypass ? 1u : s_arp.unison.count,
                                            sequencer_core_arp_voices(),
                                            arp_unison_stereo());
}

/* The stored spec carrying the effective count: what the build and the live
 * push take. */
static voice_unison_t arp_unison_eff(void)
{
    voice_unison_t eff;
    arp_get_unison(&eff);
    eff.count = arp_unison_copies();
    return eff;
}

/* Osc layout of one arp voice as built (sequencer_core_voice_layout); false
 * for patches that are not wave-topology. */
static bool arp_voice_layout(seq_voice_layout_t *vl)
{
    return sequencer_core_voice_layout(s_arp.patch, arp_unison_copies(),
                                       arp_unison_stereo(), vl);
}

/* One dist block where the voice carries the stage: each cluster osc under
 * unison, else the base osc (mirrors melodic_dist_apply). */
static void arp_push_dist(const seq_dist_t *d)
{
    uint8_t synth = sequencer_core_arp_synth();
    seq_voice_layout_t vl;
    uint8_t heads = arp_voice_layout(&vl) ? vl.heads_mask : 0u;
    if (!heads) {
        voice_apply_dist(synth, d);
        return;
    }
    for (uint8_t o = 0; (uint8_t)(heads >> o) != 0u; o++)
        if (heads & (uint8_t)(1u << o))
            voice_apply_dist_osc(synth, o, d);
}

/* Push the arp filter plus its envelope routing matrix (seq_filter_t.eg_depth,
 * in its own event). Mirrors melodic_filter_apply(); the EG1 breakpoints ride
 * along whenever an EG1 rail is live (sequencer_core_push_envelope_eg1()). */
static void arp_apply_filter(const seq_filter_t *f)
{
    if (!f) return;
    amy_event *e = amy_helpers_event_begin();
    e->synth = sequencer_core_arp_synth();
    if (f->enabled) {
        e->filter_type = f->filter_type;
        e->filter_freq_coefs[COEF_CONST] = sequencer_core_filter_const_hz(f);
        e->resonance = f->resonance;
    } else {
        e->filter_type = FILTER_NONE;
    }
    /* KS string decay from the authored feedback field; 0 = never authored,
     * keep what the voice configure sent (VOICE_KS_FEEDBACK_DEFAULT,
     * voice_config.h). Pluck duty is written on every KS push: its zero
     * offset IS the 0.5 default, so no authored gate. */
    if (s_arp.patch == SEQ_PATCH_KS) {
        if (f->feedback > 0.0f) {
            e->feedback = SEQ_CLAMP_F32(f->feedback, 0.0f, 1.0f);
        }
        e->duty_coefs[COEF_CONST] = 0.5f + f->ks_duty_ofs;
    }
    amy_helpers_event_send(e);

    sequencer_core_push_eg_depths(sequencer_core_arp_synth(),
                                  sequencer_core_patch_voice_osc(s_arp.patch), f,
                                  s_arp.vp.filter_authored);
    if (sequencer_core_is_wavetable_patch(s_arp.patch)) {
        seq_voice_layout_t vl;
        uint8_t mask = arp_voice_layout(&vl) ? vl.pitch_mask : 0x01u;
        sequencer_core_push_eg_scan(sequencer_core_arp_synth(), mask, f,
                                    s_arp.vp.filter_authored);
    }

    if (seq_filter_eg1_live(f)) {
        sequencer_core_push_envelope_eg1(sequencer_core_arp_synth(), 0,
                                         &s_arp.vp.env1);
    }
}

#if CONFIG_SEQ_LFO_SHARED
/* The shared LFO synth the arp synth holds (lfo_bank.h); LFO_BANK_NONE while
 * the software stepper serves it, or nothing does. s_arp_lfo2_ref is LFO2's
 * (mod slot 0), which has no stepper. */
static uint8_t s_arp_lfo_ref = LFO_BANK_NONE;
static uint8_t s_arp_lfo2_ref = LFO_BANK_NONE;

/* The oscs the arp's shared LFO synths reach: the wave-topology coupled oscs
 * (SCAN rides the pitch mask, as on a row) or the lfo_targets map. False for
 * an unmapped patch. */
static bool arp_lfo_target_map(lfo_target_map_t *map)
{
    seq_voice_layout_t vl;
    if (arp_voice_layout(&vl)) {
        *map = (lfo_target_map_t){ .voice_mask = vl.voice_mask,
                                   .pitch_mask = vl.pitch_mask,
                                   .scan_mask  = vl.pitch_mask };
        return true;
    }
    return lfo_targets_of_patch(s_arp.patch, map);
}
#endif

/* Apply the arp's LFO (`lfo`, or NULL for none) to its synth. Sent after every
 * rebuild (the patch re-apply cleared the wiring) and on every edit.
 * With CONFIG_SEQ_LFO_SHARED: a shared LFO synth over the wave-topology
 * coupled oscs or the lfo_targets map; when the bank is full, the LFO is off
 * or the patch has no map, the software stepper (arp_swlfo_service) serves
 * it. Without it: native-layout patches take their per-voice carriers and
 * every other patch the stepper. */
static void arp_apply_lfo(const seq_lfo_t *lfo)
{
    uint8_t synth = sequencer_core_arp_synth();
    uint16_t bpm  = sequencer_core_get_bpm();
#if CONFIG_SEQ_LFO_SHARED
    lfo_target_map_t map;
    if (arp_lfo_target_map(&map))
        (void)lfo_bank_bind(synth, VOICE_LFO_SLOT_LFO1, &map, lfo, bpm, &s_arp_lfo_ref);
    else
        lfo_bank_unbind(&s_arp_lfo_ref);   /* the patch re-apply unwired it */
#else
    seq_voice_layout_t vl;
    if (sequencer_core_lfo_native_layout(s_arp.patch, NULL, NULL) && arp_voice_layout(&vl))
        voice_apply_native_lfo_topo(synth, lfo, bpm, vl.carrier, vl.pitch_mask,
                                    vl.voice_mask);
#endif
}

bool arp_lfo_bound(void)
{
#if CONFIG_SEQ_LFO_SHARED
    return s_arp_lfo_ref != LFO_BANK_NONE;
#else
    return false;
#endif
}

/* Send `lfo` (NULL = unwire) to the arp synth's mod slot 0 where the patch
 * has a target map; drop LFO2's reference otherwise. */
static void arp_wire_lfo2(const seq_lfo_t *lfo)
{
#if CONFIG_SEQ_LFO_SHARED
    lfo_target_map_t map;
    if (arp_lfo_target_map(&map))
        (void)lfo_bank_bind(sequencer_core_arp_synth(), VOICE_LFO_SLOT_LFO2, &map,
                            lfo, sequencer_core_get_bpm(), &s_arp_lfo2_ref);
    else
        lfo_bank_unbind(&s_arp_lfo2_ref);
#else
    (void)lfo;
#endif
}

/* LFO2 by the slot-0 rule (ENGINE-SEMANTICS.md, "LFO: native carrier vs
 * software stepper"): open, wired or unwired with the stored LFO2; collapsed,
 * no send, so a Juno/DX7 patch keeps its own LFO. After arp_apply_lfo() at
 * every rebuild. */
static void arp_apply_lfo2(void)
{
    if (s_arp.vp.lfo2_authored) {
        arp_wire_lfo2(&s_arp.vp.lfo2);
        return;
    }
#if CONFIG_SEQ_LFO_SHARED
    lfo_bank_unbind(&s_arp_lfo2_ref);
#endif
}

bool arp_lfo2_bound(void)
{
#if CONFIG_SEQ_LFO_SHARED
    return s_arp_lfo2_ref != LFO_BANK_NONE;
#else
    return false;
#endif
}

/* Recompute and push the LFO carrier frequency at the current BPM. Called by
 * sequencer_core_set_bpm() after s_bpm updates. Must NOT be called from the
 * render body - amy_queue_lock is held there; set_bpm() runs on the UI task.
 * A no-op with CONFIG_SEQ_LFO_SHARED: no per-voice carriers, and the shared
 * synth is retuned by lfo_bank_set_bpm(). */
void arp_core_refresh_lfo_freq(void)
{
#if !CONFIG_SEQ_LFO_SHARED
    if (!s_arp.vp.lfo_authored || !s_arp.vp.lfo.enabled)
        return;
    /* Only native-layout patches carry a BPM-synced carrier; the software
     * stepper tracks BPM per step on its own. The carrier sits above the
     * unison oscs (sequencer_core_voice_layout). */
    seq_voice_layout_t vl;
    if (!sequencer_core_lfo_native_layout(s_arp.patch, NULL, NULL) || !arp_voice_layout(&vl))
        return;
    uint8_t carrier = vl.carrier;

    amy_event *e = amy_helpers_event_begin();
    e->synth                  = sequencer_core_arp_synth();
    e->osc                    = carrier;
    e->freq_coefs[COEF_CONST] = lfo_rate_to_hz(s_arp.vp.lfo.rate,
                                                     sequencer_core_get_bpm());
    amy_helpers_event_send(e);

    /* Keep the wobble modulator (carrier+1) BPM-synced as well. */
    e = amy_helpers_event_begin();
    e->synth                  = sequencer_core_arp_synth();
    e->osc                    = (uint8_t)(carrier + 1u);
    e->freq_coefs[COEF_CONST] = lfo_rate_to_hz((note_div_t)s_arp.vp.lfo.wob_rate,
                                                     sequencer_core_get_bpm());
    amy_helpers_event_send(e);
#endif
}

/* Push the current glide time to the arp synth. Leaving e->osc and e->velocity
 * unset makes patches_event_has_voices() fan this out to every voice's base
 * osc (amy.c/patches.c dispatch). */
static void arp_push_portamento(void)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth         = sequencer_core_arp_synth();
    e->portamento_ms = s_arp.portamento_ms;
    amy_helpers_event_send(e);
}

/* (Re)build the arp synth slot for the current patch and params, then
 * re-impose any authored ADSR / filter. Mirrors drone_rebuild().
 *
 * Scheduled events are cleared FIRST and re-emitted afterwards (arp_mark_dirty
 * at the end); why: see sequencer_reconfigure_layer_paused(). Cost: the
 * arp is quiet for at most one UI frame around a rebuild. */
static void arp_rebuild(void)
{
    arp_core_clear_all();
    arp_kill_voices();

    voice_unison_t eff = arp_unison_eff();
    sequencer_core_arp_configure(s_arp.patch, sequencer_core_arp_voices(),
                                 s_arp.vp.filter_authored, s_arp.vp.filter.feedback,
                                 s_arp.vp.filter.ks_duty_ofs,
                                 (eff.count > 1u) ? &eff : NULL);
    /* Raw wave/wavetable patches have no built-in EG0; always push the
     * envelope so notes decay. Juno/DX7 strings and bass/FM presets carry
     * their own envelope as part of their character: only override when
     * the user authored one. */
    if (sequencer_core_is_wave_patch(s_arp.patch) || s_arp.vp.env_authored) {
        sequencer_core_push_envelope_osc(sequencer_core_arp_synth(),
                                     sequencer_core_patch_voice_osc(s_arp.patch), &s_arp.vp.env);
    }
    /* Native-layout patches take the native LFO here; the software stepper
     * skips them. */
    bool lfo_on = s_arp.vp.lfo_authored && s_arp.vp.lfo.enabled;
    arp_apply_lfo(lfo_on ? &s_arp.vp.lfo : NULL);
    arp_apply_lfo2();
    /* arp_apply_filter also pushes the routing matrix, and the EG1 breakpoints
     * whenever an EG1 rail is live. */
    if (s_arp.vp.filter_authored) {
        arp_apply_filter(&s_arp.vp.filter);
    }
    /* EG1: push only when authored. Otherwise an instrument that routes its
     * own bp1 keeps its patch-string values. */
    if (s_arp.vp.env1_authored) {
        sequencer_core_push_envelope_eg1(sequencer_core_arp_synth(), 0, &s_arp.vp.env1);
    }
    /* Distortion is per-osc state the reconfigure above cleared - reassert. */
    arp_reapply_dist();
    /* Any reconfigure above resets AMY's per-osc portamento_alpha to 0 -
     * reassert. */
    arp_push_portamento();

    /* Re-emit the schedule cleared at the top (coalesced onto the next
     * arp_core_service() frame; no-op while disabled). */
    arp_mark_dirty();
}

/* ── Public API ──────────────────────────────────────────────────────── */

void arp_params_defaults(arp_params_t *out)
{
    memset(out, 0, sizeof(*out));
    voice_params_t vp;
    voice_params_init_defaults(&vp);   /* unauthored, amp trim at unity */
    out->enabled    = false;
    out->patch      = 138;             /* DX7 E.Piano, matches melodic default */
    out->dir        = ARP_UP;
    out->octaves    = 1;
    out->repeat_rate = 1;
    out->rate       = NOTE_DIV_1_16;
    out->gate_pct   = 75;
    out->scale      = 0;               /* Chromatic */
    out->root       = 40;              /* E2 */
    out->quant_mode = ARP_QUANT_CHORD;
    out->amp_scale  = vp.amp_trim;
    out->unison.stereo = 1u;           /* as seq_layer_defaults */
    out->unison.shift  = 100u;
    for (uint8_t i = 0; i < ARP_MAX_SLOTS; i++) out->slots[i] = -1;
    /* Default ADSR mirrors the melodic compile-time defaults; unauthored until
     * the user commits in the ADSR editor (the patch's own env wins). */
    out->env = vp.env;
    out->env.attack_ms   = 4;    /* tiny curve, prevents a digital click */
    out->env.decay_ms    = 250;
    out->env.sustain_pct = 30;   /* low sustain keeps the sequence energetic */
    out->env.release_ms  = 200;
    out->env.eg_type     = 0;    /* ENVELOPE_NORMAL */
    /* EG1 is deliberately slower than the amp env: the classic "plucky amp
     * decay, slower filter tail" shape. */
    out->env2 = vp.env1;
    out->env2.attack_ms   = 15;
    out->env2.decay_ms    = 400;
    out->env2.sustain_pct = 20;
    out->env2.release_ms  = 300;
    out->env2.eg_type     = 0;   /* ENVELOPE_NORMAL */
    /* Default filter: bypass (unauthored; patch's filter wins until commit).
     * The bipolar EG1->cutoff sweep gives an enabled arp filter its
     * plucky-sweep character; the ADSR editor's EG1 page edits it
     * (-8..+8 oct, 0 = no sweep). */
    out->filter = vp.filter;
    out->filter.eg_depth[1][SEQ_EGT_CUTOFF] = ARP_FILTER_EG1_DEPTH_OCT;
    out->filter.filter_type = 0;   /* SEQ_FILTER_NONE */
    out->filter.cutoff_hz   = 800.0f;
    out->filter.resonance   = 1.0f;
    /* Default LFO: disabled (bypass until the user commits). */
    out->lfo = vp.lfo;
    out->lfo.wave    = LFO_WAVE_SINE;
    out->lfo.rate    = NOTE_DIV_1_1;
    out->lfo.depth   = 50;
    out->lfo.targets = LFO_TGT_BIT(LFO_TARGET_FILTER);
    out->lfo2          = vp.lfo2;
    out->lfo2_authored = vp.lfo2_authored;
    out->dist          = vp.dist;
    out->env_authored    = vp.env_authored;
    out->env2_authored   = vp.env1_authored;
    out->filter_authored = vp.filter_authored;
    out->lfo_authored    = vp.lfo_authored;
    out->dist_authored   = vp.dist_authored;
}

void arp_core_init(void)
{
    arp_params_t p;
    arp_params_defaults(&p);
    /* Kconfig overlay: the boot arp. */
    p.enabled  = CONFIG_SEQ_ARP_DEFAULT_ENABLED;
    p.octaves  = CONFIG_SEQ_ARP_DEFAULT_OCTAVES;
    p.gate_pct = CONFIG_SEQ_ARP_DEFAULT_GATE_PCT;
    p.scale    = CONFIG_SEQ_ARP_DEFAULT_SCALE;
    p.root     = CONFIG_SEQ_ARP_DEFAULT_ROOT_NOTE;
    p.patch    = CONFIG_SEQ_ARP_DEFAULT_PATCH;

    memset(&s_arp, 0, sizeof(s_arp));
    voice_params_init_defaults(&s_arp.vp);
    s_arp.enabled       = p.enabled;
    s_arp.dir           = p.dir;
    s_arp.octaves       = p.octaves;
    s_arp.rate          = p.rate;
    s_arp.gate_pct      = p.gate_pct;
    s_arp.scale_index   = p.scale;
    s_arp.root_note     = p.root;
    s_arp.patch         = p.patch;
    s_arp.quant_mode    = (arp_quant_mode_t)p.quant_mode;
    s_arp.portamento_ms = p.portamento_ms;
    s_arp.muted         = p.muted;
    s_arp.unison        = p.unison;
    s_arp.repeat_rate   = arp_repeat_clamp(p.repeat_rate);
    memcpy(s_arp.slots, p.slots, sizeof(s_arp.slots));
    s_arp.vp.amp_trim      = p.amp_scale;
    s_arp.vp.env           = p.env;
    s_arp.vp.env1          = p.env2;
    s_arp.vp.filter        = p.filter;
    s_arp.vp.lfo           = p.lfo;
    s_arp.vp.lfo2          = p.lfo2;
    s_arp.vp.lfo2_authored = p.lfo2_authored;
    s_arp.vp.dist          = p.dist;
    s_arp.vp.env_authored    = p.env_authored;
    s_arp.vp.env1_authored   = p.env2_authored;
    s_arp.vp.filter_authored = p.filter_authored;
    s_arp.vp.lfo_authored    = p.lfo_authored;
    s_arp.vp.dist_authored   = p.dist_authored;
    s_arp.octaves = SEQ_CLAMP_U8(s_arp.octaves, 1, ARP_OCT_MAX);
    if (s_arp.scale_index >= quantizer_scale_count()) s_arp.scale_index = 0;

    DIAG_HEAP_CHECK("arp_init: before arp_configure");
    arp_rebuild();
    DIAG_HEAP_CHECK("arp_init: after arp_configure");
    /* If the arp boots enabled, let the first service tick emit rather than
     * emitting inline during init. */
    arp_mark_dirty();
    ESP_LOGI(TAG, "arp_core initialized (synth %u)", sequencer_core_arp_synth());
}

/* One octave of the cycle in play order, before octave transposition: SLOT
 * the used slots in stored order with rests kept, UP/DOWN the notes sorted
 * ascending with rests skipped. */
typedef struct {
    int16_t note[ARP_MAX_SLOTS];
    uint8_t count;
} arp_cycle_t;

static void arp_cycle_collect(arp_cycle_t *c)
{
    c->count = 0;
    if (s_arp.dir == ARP_SLOT) {
        for (uint8_t i = 0; i < ARP_MAX_SLOTS; i++)
            if (s_arp.slots[i] != -1) c->note[c->count++] = s_arp.slots[i];
        return;
    }
    uint8_t sorted[ARP_MAX_SLOTS];
    c->count = (s_arp.dir == ARP_DOWN) ? arp_collect_down(sorted) : arp_collect_up(sorted);
    for (uint8_t i = 0; i < c->count; i++) c->note[i] = sorted[i];
}

/* The note of cycle step i (i < count * octaves): the cycle's entry, advancing
 * by octave every `count` steps; DOWN walks the sorted set in reverse. False
 * for a SLOT rest, which occupies its time and plays nothing. */
static bool arp_step_note(const arp_cycle_t *c, uint8_t i, uint8_t *out)
{
    uint8_t idx    = i % c->count;
    uint8_t octave = i / c->count;
    int16_t v = (s_arp.dir == ARP_DOWN) ? c->note[c->count - 1 - idx] : c->note[idx];
    if (v == ARP_REST) return false;
    int32_t chromatic = (int32_t)v + (int32_t)octave * 12;
    *out = arp_snap(sequencer_core_clamp_melodic_note(chromatic));
    return true;
}

void arp_core_refresh(void)
{
    arp_core_clear_all();
    /* The clear above deleted the scheduled note-offs of anything still
     * sounding - silence them now or they hang forever. On disable this is the
     * only note-off they will ever get. */
    arp_kill_voices();

    if (!s_arp.enabled || s_arp.solo_muted || s_arp.muted) {
        return;
    }

    arp_cycle_t c;
    arp_cycle_collect(&c);
    if (c.count == 0) {
        return;  /* nothing to play */
    }

    uint32_t rate    = note_div_ticks(s_arp.rate);
    uint8_t  steps   = (uint8_t)(c.count * s_arp.octaves);
    uint32_t emits   = steps;
    uint32_t period  = (uint32_t)steps * rate;
    uint32_t gate    = (rate * s_arp.gate_pct) / 100u;
    if (gate < 1) gate = 1;
    if (s_arp.repeat_rate > 1u) {
        /* The cycle is not a bar, but one loop of the arp is defined as one
         * bar: unroll the bar's steps so the N-bar window restarts the
         * pattern at its top. */
        emits  = (SEQ_TICKS_PER_BAR + rate - 1u) / rate;   /* j * rate < bar */
        period = SEQ_TICKS_PER_BAR * (uint32_t)s_arp.repeat_rate;
    }

    uint32_t tag_base = sequencer_core_arp_tag_base();

    /* Per-target amp trim; clamp so velocity stays <=1 (AMY cap). */
    float arp_vel = 0.9f * s_arp.vp.amp_trim;
    if (arp_vel > 1.0f) arp_vel = 1.0f;

    for (uint32_t j = 0; j < emits; j++) {
        uint8_t play_note;
        /* REST: tag stays cleared (arp_clear_all already ran); j still advances. */
        if (!arp_step_note(&c, j % steps, &play_note)) continue;
        sequencer_core_arp_emit_note(tag_base + j * 2u, play_note, arp_vel,
                                     1u + j * rate, gate, period);
    }
}

void arp_set_enabled(bool enabled)
{
    if (s_arp.enabled == enabled) return;
    s_arp.enabled = enabled;
    arp_mark_dirty();
    ESP_LOGI(TAG, "arp %s", enabled ? "enabled" : "disabled");
}

void arp_set_solo_muted(bool muted)
{
    if (s_arp.solo_muted == muted) return;
    s_arp.solo_muted = muted;
    /* Refresh immediately rather than marking dirty: solo is toggled from the
     * UI task, the same task that services the arp, so there is no reason to
     * let up to one frame of arp notes through after the user hits solo. */
    arp_core_refresh();
}

void arp_set_muted(bool muted)
{
    if (s_arp.muted == muted) return;
    s_arp.muted = muted;
    /* Muting clears the schedule and silences the sounding notes at once, as
     * disable does; unmuting lets the next service frame re-emit. */
    if (muted) arp_core_refresh();
    else       arp_mark_dirty();
}

void arp_set_direction(arp_dir_t dir)
{
    if (s_arp.dir == dir) return;
    s_arp.dir = dir;
    arp_mark_dirty();
}

void arp_set_octaves(uint8_t octaves)
{
    octaves = SEQ_CLAMP_U8(octaves, 1, ARP_OCT_MAX);
    if (s_arp.octaves == octaves) return;
    s_arp.octaves = octaves;
    arp_mark_dirty();
}

void arp_set_repeat_rate(uint8_t n)
{
    n = arp_repeat_clamp(n);
    if (s_arp.repeat_rate == n) return;
    s_arp.repeat_rate = n;
    arp_mark_dirty();
}

void arp_set_rate(note_div_t rate)
{
    if (rate >= NOTE_DIV_STD_COUNT) return;
    if (s_arp.rate == rate) return;
    s_arp.rate = rate;
    arp_mark_dirty();
}

void arp_set_gate_pct(uint8_t gate_pct)
{
    gate_pct = SEQ_CLAMP_U8(gate_pct, 10, 100);
    if (s_arp.gate_pct == gate_pct) return;
    s_arp.gate_pct = gate_pct;
    arp_mark_dirty();
}

void arp_set_scale(uint8_t scale_index)
{
    if (scale_index >= quantizer_scale_count()) scale_index = 0;
    if (s_arp.scale_index == scale_index) return;
    s_arp.scale_index = scale_index;
    arp_mark_dirty();
}

void arp_set_root_note(uint8_t root_note)
{
    root_note = SEQ_CLAMP_U8(root_note, 0, 127);
    if (s_arp.root_note == root_note) return;
    s_arp.root_note = root_note;
    arp_mark_dirty();
}

void arp_set_quant_mode(arp_quant_mode_t mode)
{
    if ((unsigned)mode >= ARP_QUANT_COUNT) mode = ARP_QUANT_CHORD;
    if (s_arp.quant_mode == mode) return;
    s_arp.quant_mode = mode;
    arp_mark_dirty();
}

void arp_set_patch(uint16_t patch_number)
{
    /* Same ceiling as melodic; kind dispatch happens in
     * sequencer_core_arp_configure(). */
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_FULL_MAX);
    if (s_arp.patch == patch_number) return;
    s_arp.patch = patch_number;
    arp_rebuild();
    /* arp_rebuild() clears the schedule and marks dirty; the re-emit lands on
     * the next arp_core_service(). */
}

void arp_get_unison(voice_unison_t *out)
{
    if (!out) return;
    /* First-turn defaults, as on a row; count 1 keeps them inert. */
    voice_unison_t u = voice_unison_defaults();
    if (s_arp.unison.count != 0u) u = s_arp.unison;
    *out = u;
}

uint8_t arp_unison_max(void)
{
    return sequencer_core_unison_max_for(s_arp.patch, sequencer_core_arp_voices(),
                                         arp_unison_stereo());
}

void arp_set_unison(const voice_unison_t *u)
{
    if (!u) return;
    uint8_t was        = arp_unison_copies();
    bool    was_stereo = arp_unison_stereo();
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
    s_arp.unison = v;
    uint8_t now = arp_unison_copies();
    if (now != was || (now > 1u && (v.stereo != 0u) != was_stereo)) {
        /* The pool shape moved: full rebuild, as a patch change. */
        arp_rebuild();
    } else if (now > 1u) {
        voice_unison_t eff = arp_unison_eff();
        voice_push_unison_live(sequencer_core_arp_synth(), s_arp.patch, &eff, 1.0f);
    }
}

void arp_core_fm_voice_changed(uint8_t what)
{
#if CONFIG_SYNTH_CUSTOM_FM
    if (s_arp.patch == SEQ_PATCH_FM_CUSTOM) {
        fm_voice_push(sequencer_core_arp_synth(), &s_fm_voice, what);
    }
#else
    (void)what;
#endif
}

void arp_core_additive_voice_changed(void)
{
#if CONFIG_SYNTH_ADDITIVE
    if (s_arp.patch == SEQ_PATCH_ADDITIVE_CUSTOM) {
        additive_voice_push_live(sequencer_core_arp_synth(), &s_additive_voice);
    }
#endif
}

void arp_get_envelope(seq_env_t *out)
{
    if (out) *out = s_arp.vp.env;
}

void arp_set_envelope(const seq_env_t *env)
{
    if (!env) return;
    s_arp.vp.env = *env;
    s_arp.vp.env.attack_ms  = SEQ_CLAMP_U32(s_arp.vp.env.attack_ms,
                                            VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    s_arp.vp.env.release_ms = SEQ_CLAMP_U32(s_arp.vp.env.release_ms,
                                            VOICE_ENV_RELEASE_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    s_arp.vp.env_authored = true;
    sequencer_core_push_envelope_osc(sequencer_core_arp_synth(),
                                     sequencer_core_patch_voice_osc(s_arp.patch), &s_arp.vp.env);
    ESP_LOGI(TAG, "arp env -> A%u D%u S%u%% R%u",
             (unsigned)s_arp.vp.env.attack_ms, (unsigned)s_arp.vp.env.decay_ms,
             (unsigned)s_arp.vp.env.sustain_pct, (unsigned)s_arp.vp.env.release_ms);
}

void arp_get_envelope2(seq_env_t *out)
{
    if (out) *out = s_arp.vp.env1;
}

void arp_set_envelope2(const seq_env_t *env)
{
    if (!env) return;
    s_arp.vp.env1 = *env;
    s_arp.vp.env1.attack_ms  = SEQ_CLAMP_U32(s_arp.vp.env1.attack_ms,
                                             VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    s_arp.vp.env1.release_ms = SEQ_CLAMP_U32(s_arp.vp.env1.release_ms,
                                             VOICE_ENV_RELEASE_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    s_arp.vp.env1_authored = true;
    sequencer_core_push_envelope_eg1(sequencer_core_arp_synth(), 0, &s_arp.vp.env1);
    ESP_LOGI(TAG, "arp env1 -> A%u D%u S%u%% R%u",
             (unsigned)s_arp.vp.env1.attack_ms, (unsigned)s_arp.vp.env1.decay_ms,
             (unsigned)s_arp.vp.env1.sustain_pct, (unsigned)s_arp.vp.env1.release_ms);
}

void arp_get_filter(seq_filter_t *out)
{
    if (out) *out = s_arp.vp.filter;
}

/* ── Editor live-preview (AMY only; arp store + authored flags untouched) ── */

void arp_preview_envelope(const seq_env_t *env)
{
    if (!env) return;
    sequencer_core_push_envelope_osc(sequencer_core_arp_synth(),
                                     sequencer_core_patch_voice_osc(s_arp.patch), env);
}

void arp_preview_envelope2(const seq_env_t *env)
{
    if (!env) return;
    sequencer_core_push_envelope_eg1(sequencer_core_arp_synth(), 0, env);
}

void arp_preview_filter(const seq_filter_t *f)
{
    arp_apply_filter(f);
}

void arp_set_filter(const seq_filter_t *f)
{
    if (!f) return;
    s_arp.vp.filter = *f;
    s_arp.vp.filter_authored = true;
    arp_apply_filter(&s_arp.vp.filter);
    ESP_LOGI(TAG, "arp filter -> type%u %.0fHz Q%.2f en=%d",
             s_arp.vp.filter.filter_type, (double)s_arp.vp.filter.cutoff_hz,
             (double)s_arp.vp.filter.resonance, s_arp.vp.filter.enabled);
}

void arp_get_dist(seq_dist_t *out)
{
    if (out) *out = s_arp.vp.dist;
}

void arp_preview_dist(const seq_dist_t *d)
{
    arp_push_dist(d);
}

void arp_set_dist(const seq_dist_t *d)
{
    if (!d) return;
    s_arp.vp.dist = *d;
    voice_dist_clamp(&s_arp.vp.dist);
    s_arp.vp.dist_authored = true;
    arp_push_dist(&s_arp.vp.dist);
    ESP_LOGI(TAG, "arp dist -> type%u drv%u bit%u rte%u mix%u",
             s_arp.vp.dist.type, s_arp.vp.dist.drive, s_arp.vp.dist.bits,
             s_arp.vp.dist.rate, s_arp.vp.dist.mix);
}

/* Re-assert after any voice rebuild (patch change): AMY drops the stage with
 * the osc pool, and the arp's rebuild path is not the wave-cfg one. */
void arp_reapply_dist(void)
{
    if (s_arp.vp.dist_authored)
        arp_push_dist(&s_arp.vp.dist);
}

void arp_core_refresh_key_track(void)
{
    const seq_filter_t *f = &s_arp.vp.filter;
    if (s_arp.vp.filter_authored && f->enabled && f->key_track != 0.0f)
        arp_apply_filter(f);
}

void arp_get_lfo(seq_lfo_t *out)
{
    if (out) *out = s_arp.vp.lfo;
}

void arp_set_lfo(const seq_lfo_t *lfo)
{
    if (!lfo) return;
    s_arp.vp.lfo = *lfo;
    s_arp.vp.lfo_authored = true;
    /* One LFO per target (seq_model.h): LFO1 keeps a shared one. */
    uint8_t shared = s_arp.vp.lfo2.targets & s_arp.vp.lfo.targets;
    s_arp.vp.lfo2.targets &= (uint8_t)~shared;
    if (shared) arp_apply_lfo2();
    /* A shared LFO synth or the native carriers take the edit immediately
     * (arp_apply_lfo; mirrors the melodic editor path); software-stepper
     * patches read s_arp.vp.lfo live each frame. */
    arp_apply_lfo(lfo->enabled ? &s_arp.vp.lfo : NULL);
    ESP_LOGI(TAG, "arp LFO -> en=%d wave=%u rate=%u depth=%u tgt=0x%02x",
             lfo->enabled, (unsigned)lfo->wave, (unsigned)lfo->rate,
             (unsigned)lfo->depth, (unsigned)lfo->targets);
}

bool arp_get_lfo2(seq_lfo_t *out)
{
    if (out) *out = s_arp.vp.lfo2;
    return s_arp.vp.lfo2_authored;
}

void arp_set_lfo2(const seq_lfo_t *lfo, bool open)
{
    if (!lfo) return;
    bool collapse = s_arp.vp.lfo2_authored && !open;
    s_arp.vp.lfo2 = *lfo;
    s_arp.vp.lfo2.targets &= (uint8_t)~s_arp.vp.lfo.targets;   /* one LFO per target */
    ESP_LOGI(TAG, "arp LFO2 -> %s en=%d wave=%u rate=%u depth=%u tgt=0x%02x",
             open ? "open" : "collapsed", lfo->enabled, (unsigned)lfo->wave,
             (unsigned)lfo->rate, (unsigned)lfo->depth,
             (unsigned)s_arp.vp.lfo2.targets);
    if (collapse && lfo_targets_patch_owns_slot0(s_arp.patch)) {
        /* Only a patch re-apply brings the patch's own LFO back. */
        s_arp.vp.lfo2_authored = false;
        arp_rebuild();
        return;
    }
    if (collapse) arp_wire_lfo2(NULL);   /* plain unwire: the patch leaves slot 0 free */
    s_arp.vp.lfo2_authored = open;
    arp_apply_lfo2();
}

void arp_get_voice_params(voice_params_t *out)
{
    if (out) *out = s_arp.vp;
}

void arp_set_voice_params(const voice_params_t *vp)
{
    if (!vp) return;
    s_arp.vp = *vp;
    voice_params_clamp(&s_arp.vp);
    /* The rebuild re-imposes only the authored groups, rebinds or unbinds
     * both LFOs and re-emits, which carries the trim. */
    arp_rebuild();
}

void arp_set_slot(uint8_t idx, int16_t chromatic_note)
{
    if (idx >= ARP_MAX_SLOTS) return;
    if (chromatic_note >= 0) {
        chromatic_note = (int16_t)sequencer_core_clamp_melodic_note(chromatic_note);
    } else if (chromatic_note == ARP_REST) {
        /* leave as -2: deliberate silent step */
    } else {
        chromatic_note = -1;
    }
    if (s_arp.slots[idx] == chromatic_note) return;
    s_arp.slots[idx] = chromatic_note;
    arp_mark_dirty();
}

/* Public dirty-mark: lets the transport request a coalesced re-emit on resume,
 * since emission is gated on the sequencer playing and nothing re-arms the
 * schedule while paused. */
void arp_core_mark_dirty(void)
{
    arp_mark_dirty();
}

/* ── Software LFO fallback ───────────────────────────────────────────────
 * A shared LFO synth (with CONFIG_SEQ_LFO_SHARED) or, without it, the
 * AMY-native carriers of a native-layout patch serve the arp (arp_apply_lfo);
 * anything else runs the 20 Hz software stepper (canonical impl:
 * sequencer_core_lfo_service; split: ENGINE-SEMANTICS.md, "LFO: native carrier
 * vs software stepper"). */
static float   s_swlfo_phase   = 0.0f;
static float   s_swlfo_rnd    = 0.0f;
static bool    s_swlfo_active = false;
static uint8_t s_swlfo_targets = 0;   /* targets driven while active - the set
                                       * to restore, even if edited since */

/* seq_core_tempo.c internals shared with this stepper. Mirrored prototypes:
 * seq_core_internal.h cannot be included here (it defines a TU-local TAG). */
float lfo_next_rand(void);
void  lfo_push_target_neutral(uint8_t synth_id, uint16_t patch,
                              lfo_target_t target);

/* lfo_rate_to_hz capped to the stepper's usable band - mirrors seq_lfo_sw_hz
 * (seq_core_internal.h); needs >= 4 stepper samples per LFO cycle. */
static inline float arp_swlfo_hz(note_div_t rate, uint16_t bpm)
{
    float hz = lfo_rate_to_hz(rate, bpm);
    return (hz > SEQ_LFO_SW_MAX_HZ) ? SEQ_LFO_SW_MAX_HZ : hz;
}

static float arp_swlfo_eval(lfo_wave_t wave, float ph)
{
    switch (wave) {
        case LFO_WAVE_SINE:     return sinf(2.0f * 3.14159265f * ph);
        case LFO_WAVE_TRIANGLE: return (ph < 0.5f) ? (4.0f * ph - 1.0f)
                                                   : (3.0f - 4.0f * ph);
        case LFO_WAVE_SAW_UP:   return 2.0f * ph - 1.0f;
        case LFO_WAVE_SAW_DOWN: return 1.0f - 2.0f * ph;
        case LFO_WAVE_SQUARE:   return (ph < 0.5f) ? 1.0f : -1.0f;
        case LFO_WAVE_RANDOM:   return s_swlfo_rnd;
        default:                return 0.0f;
    }
}

static void arp_swlfo_service(void)
{
    const seq_lfo_t *lfo = &s_arp.vp.lfo;
#if CONFIG_SEQ_LFO_SHARED
    /* A shared LFO synth serves the arp: stand down (restoring below). With
     * no per-voice carriers, every unbound patch, wave or string, is ours. */
    const bool native = false;
    bool want = s_arp.enabled && lfo->enabled && lfo->targets != 0 &&
                s_arp_lfo_ref == LFO_BANK_NONE;
#else
    /* Native-layout patches are served by arp_rebuild; stepping them here
     * would double-modulate (mirrors sequencer_core_lfo_service). */
    bool native = sequencer_core_lfo_native_layout(s_arp.patch, NULL, NULL);
    bool want = s_arp.enabled && lfo->enabled && lfo->targets != 0 && !native;
#endif

    if (!want) {
        if (s_swlfo_active) {
            /* Restore every rail the stepper was driving (mirrors
             * lfo_restore_target_neutrals in seq_core_lfo.c). */
            s_swlfo_active = false;
            uint8_t syn = sequencer_core_arp_synth();
            for (int t = 0; t < LFO_TARGET_COUNT; t++) {
                if (!(s_swlfo_targets & LFO_TGT_BIT(t))) continue;
                if (t == LFO_TARGET_FILTER)
                    sequencer_core_push_filter(syn, &s_arp.vp.filter,
                                               s_arp.patch == SEQ_PATCH_KS);
                else if (t == LFO_TARGET_DIST_DRIVE || t == LFO_TARGET_DIST_MIX) {
                    /* One restore event covers both dist bits. */
                    if (t == LFO_TARGET_DIST_DRIVE ||
                        !(s_swlfo_targets & LFO_TGT_BIT(LFO_TARGET_DIST_DRIVE)))
                        voice_apply_dist(syn, &s_arp.vp.dist);
                }
                else
                    lfo_push_target_neutral(syn, s_arp.patch, (lfo_target_t)t);
            }
        }
        return;
    }

    if (!s_swlfo_active) {
        s_swlfo_active = true;
        s_swlfo_phase  = 0.0f;
    }
    /* want requires !native, so the stepper only ever runs on PATCH-mode
     * tracks - record the full target set for the deactivation restore. */
    s_swlfo_targets = lfo->targets;

    float ph = s_swlfo_phase +
               arp_swlfo_hz(lfo->rate, sequencer_core_get_bpm()) * 0.05f;
    if (ph >= 1.0f) {
        ph -= 1.0f;
        if (lfo->wave == LFO_WAVE_RANDOM) s_swlfo_rnd = lfo_next_rand();
    }
    s_swlfo_phase = ph;

    float val = arp_swlfo_eval(lfo->wave, ph);
    float d   = (float)lfo->depth / 100.0f;

    if (!native) {
    amy_event *e = amy_helpers_event_begin();
    e->synth = sequencer_core_arp_synth();
    if (LFO_HAS_TGT(lfo, LFO_TARGET_FILTER)) {
        float base = (s_arp.vp.filter.enabled && s_arp.vp.filter.cutoff_hz > 0.0f)
                     ? sequencer_core_filter_const_hz(&s_arp.vp.filter) : 1000.0f;
        e->filter_freq_coefs[COEF_CONST] =
            base * powf(2.0f, voice_lfo_filter_octaves(lfo) * val);
    }
    if (LFO_HAS_TGT(lfo, LFO_TARGET_PAN))
        e->pan_coefs[COEF_CONST] = 0.5f + d * 0.5f * val;
    /* SCAN needs a wavetable voice - WAVE mode / native only. */
    amy_helpers_event_send(e);
    if (LFO_HAS_TGT(lfo, LFO_TARGET_AMP))
        synth_level_set_sw_lfo(sequencer_core_arp_synth(),
                               1.0f - d * (0.5f - 0.5f * val));
    } /* !native */

    /* DIST on a PATCH-mode arp: step around the committed dist block
     * (voice_push_dist_lfo). */
    if (!native && (lfo->targets & LFO_TGT_DIST_MASK))
        voice_push_dist_lfo(sequencer_core_arp_synth(), &s_arp.vp.dist, lfo, val);

    if (!native && LFO_HAS_TGT(lfo, LFO_TARGET_PITCH)) {
        /* Absolute Hz anchored on SEQ_LFO_PITCH_BASE_HZ, sent to osc 0 only
         * (ENGINE-SEMANTICS.md, software stepper). */
        amy_event *pe = amy_helpers_event_begin();
        pe->synth = sequencer_core_arp_synth();
        pe->osc   = 0;
        pe->freq_coefs[COEF_CONST] = SEQ_LFO_PITCH_BASE_HZ * powf(2.0f, d * VOICE_LFO_DEPTH_PITCH * val);
        amy_helpers_event_send(pe);
    }
}

void arp_core_service(void)
{
    /* The software LFO runs every frame regardless of the dirty flag - it is a
     * modulator, not a re-emit. */
    arp_swlfo_service();
    if (!s_arp_dirty) return;
    s_arp_dirty = false;
    arp_core_refresh();
}

/* ── Getters ─────────────────────────────────────────────────────────── */

bool         arp_get_enabled(void)    { return s_arp.enabled; }
bool         arp_get_muted(void)      { return s_arp.muted; }
arp_dir_t    arp_get_direction(void)  { return s_arp.dir; }
uint8_t      arp_get_octaves(void)    { return s_arp.octaves; }
uint8_t      arp_get_repeat_rate(void) { return s_arp.repeat_rate; }
note_div_t   arp_get_rate(void)       { return s_arp.rate; }
uint8_t      arp_get_gate_pct(void)   { return s_arp.gate_pct; }
uint8_t      arp_get_scale(void)      { return s_arp.scale_index; }
uint8_t      arp_get_root_note(void)  { return s_arp.root_note; }
arp_quant_mode_t arp_get_quant_mode(void) { return s_arp.quant_mode; }
uint16_t     arp_get_patch(void)      { return s_arp.patch; }

int16_t arp_get_slot(uint8_t idx)
{
    if (idx >= ARP_MAX_SLOTS) return -1;
    return s_arp.slots[idx];
}

int16_t arp_get_slot_snapped(uint8_t idx)
{
    if (idx >= ARP_MAX_SLOTS || s_arp.slots[idx] < 0) return -1;
    return (int16_t)arp_snap((uint8_t)s_arp.slots[idx]);
}

/* ── Per-target amplitude trim (ADSR editor amp mode) ──────────────────── */

void arp_set_amp_scale(float v)
{
    v = SEQ_CLAMP_F32(v, 0.0f, 1.0f);
    if (fabsf(s_arp.vp.amp_trim - v) < 0.001f) return;
    s_arp.vp.amp_trim = v;
    arp_mark_dirty();   /* coalesced re-emit on next arp_core_service() */
}

float arp_get_amp_scale(void) { return s_arp.vp.amp_trim; }

/* ── Portamento / glide ──────────────────────────────────────────────────── */

void arp_set_portamento_ms(uint16_t ms)
{
    ms = SEQ_CLAMP_U16(ms, 0, ARP_PORTAMENTO_MAX_MS);
    if (s_arp.portamento_ms == ms) return;
    s_arp.portamento_ms = ms;
    arp_push_portamento();   /* not a scheduling change: push directly, no re-emit */
}

uint16_t arp_get_portamento_ms(void) { return s_arp.portamento_ms; }
