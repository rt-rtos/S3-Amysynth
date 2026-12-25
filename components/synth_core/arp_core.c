#include "arp_core.h"
#include "sequencer_core.h"
#include "custompatches/fm_voice.h"
#include "custompatches/additive_voice.h"
#include "amy_helpers.h"
#include "voice_config.h"
#include "lfo_bank.h"
#include "synth_level.h"
#include "synth_ui.h"
#include "seq_core_config.h"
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

#define PATCH_DX7_E_PIANO_1   138
#define SCALE_INDEX_CHROMATIC 0
#define MIDI_NOTE_E2          40
#define MIDI_NOTE_C4          60u
#define SEMITONES_PER_OCTAVE  12

#define ARP_DEFAULT_EG1_CUTOFF_DEPTH_OCT 3.0f

#define NOTE_VELOCITY             0.9f
#define AMP_TRIM_MIN_CHANGE       0.001f
#define TAGS_PER_STEP             2u
#define ARP_MAX_SCHEDULED_STEPS   (SEQ_ARP_TAG_COUNT / TAGS_PER_STEP)

#define PAN_CENTER                0.5f

#define SERVICE_PERIOD_S (SYNTH_UI_FRAME_MS / 1000.0f)
#define SOFTWARE_LFO_CUTOFF_HZ_WHEN_FILTER_OFF 1000.0f

static const char *TAG = "arp_core";

_Static_assert(NOTE_DIV_PPQ == AMY_SEQUENCER_PPQ, "note_div ticks are AMY sequencer ticks");

typedef struct {
    bool       enabled;
    bool       solo_muted;
    bool       muted;
    arp_dir_t  dir;
    uint8_t    octaves;
    note_div_t rate;
    uint8_t    gate_pct;
    int16_t    slots[ARP_MAX_SLOTS];
    uint8_t    scale_index;
    uint8_t    root_note;
    arp_quant_mode_t quant_mode;
    uint16_t   patch;
    voice_params_t vp;
    uint16_t   portamento_ms;
    voice_unison_t unison;
    uint8_t    loops_per_play;
} arp_state_t;

static arp_state_t s_arp;

static volatile bool s_reschedule_requested = false;

static bool arp_active_scale(uint8_t *root_note, uint8_t *scale_index)
{
    if (s_arp.quant_mode == ARP_QUANT_OWN) {
        *root_note   = s_arp.root_note;
        *scale_index = s_arp.scale_index;
        return true;
    }

    uint8_t chord_pitch_class;
    if (s_arp.quant_mode == ARP_QUANT_CHORD &&
        sequencer_core_progression_applied_scale(&chord_pitch_class, scale_index)) {
        *root_note = (uint8_t)(MIDI_NOTE_C4 + chord_pitch_class);
        return true;
    }

    if (!sequencer_core_get_quantizer_enabled()) return false;
    *root_note   = sequencer_core_get_quantizer_root_note();
    *scale_index = sequencer_core_get_quantizer_scale();
    return true;
}

static uint8_t arp_snap(uint8_t chromatic_note)
{
    uint8_t note = chromatic_note;
    uint8_t root_note, scale_index;
    if (arp_active_scale(&root_note, &scale_index))
        note = quantizer_snap_to_scale(chromatic_note, root_note,
                                       quantizer_get_scale(scale_index));
    return sequencer_core_clamp_melodic_note((int32_t)note);
}

void arp_core_cancel_schedule(void)
{
    uint32_t tag_base = sequencer_core_arp_tag_base();
    for (uint8_t step = 0; step < ARP_MAX_SCHEDULED_STEPS; step++) {
        sequencer_core_arp_clear_note(tag_base + (uint32_t)step * TAGS_PER_STEP);
    }
}

static void arp_kill_voices(void)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth    = sequencer_core_arp_synth();
    e->velocity = 0.0f;
    amy_helpers_event_send(e);
}

static void arp_unschedule_and_silence(void)
{
    arp_core_cancel_schedule();
    arp_kill_voices();
}

static bool arp_unison_stereo(void)
{
    voice_unison_t unison;
    arp_get_unison(&unison);
    return unison.stereo != 0u;
}

static uint8_t arp_effective_unison_copies(void)
{
    return sequencer_core_unison_copies_for(s_arp.patch,
                                            s_arp.unison.bypass ? 1u : s_arp.unison.count,
                                            sequencer_core_arp_voices(),
                                            arp_unison_stereo());
}

static voice_unison_t arp_effective_unison(void)
{
    voice_unison_t unison;
    arp_get_unison(&unison);
    unison.count = arp_effective_unison_copies();
    return unison;
}

static bool arp_voice_layout(seq_voice_layout_t *out)
{
    return sequencer_core_voice_layout(s_arp.patch, arp_effective_unison_copies(),
                                       arp_unison_stereo(), out);
}

static void arp_push_eg0(const seq_env_t *env)
{
    sequencer_core_push_eg0_osc(sequencer_core_arp_synth(),
                                sequencer_core_patch_voice_osc_or_all(s_arp.patch), env);
}

static void arp_push_eg1(const seq_env_t *env)
{
    sequencer_core_push_eg1(sequencer_core_arp_synth(), VOICE_BASE_OSC, env);
}

static void arp_push_dist(const seq_dist_t *dist)
{
    uint8_t synth = sequencer_core_arp_synth();
    seq_voice_layout_t layout;
    uint8_t unison_osc_mask = arp_voice_layout(&layout) ? layout.unison_head_osc_mask : 0u;
    if (!unison_osc_mask) {
        voice_apply_dist_base_osc(synth, dist);
        return;
    }
    for (uint8_t osc = 0; (uint8_t)(unison_osc_mask >> osc) != 0u; osc++)
        if (unison_osc_mask & (uint8_t)(1u << osc))
            voice_apply_dist_osc(synth, osc, dist);
}

static void arp_push_filter_stage(const seq_filter_t *filter)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth = sequencer_core_arp_synth();
    if (filter->enabled) {
        e->filter_type = filter->filter_type;
        e->filter_freq_coefs[COEF_CONST] = sequencer_core_filter_hz_at_zero_note(filter);
        e->resonance = filter->resonance;
    } else {
        e->filter_type = FILTER_NONE;
    }
    if (s_arp.patch == SEQ_PATCH_KS) {
        bool feedback_authored = filter->ks_feedback > 0.0f;
        if (feedback_authored)
            e->feedback = SEQ_CLAMP_F32(filter->ks_feedback, 0.0f, 1.0f);
        e->duty_coefs[COEF_CONST] = KS_PLUCK_DUTY_CENTER + filter->ks_pluck_duty_offset;
    }
    amy_helpers_event_send(e);
}

static void arp_push_filter_eg_routing(const seq_filter_t *filter)
{
    uint8_t synth = sequencer_core_arp_synth();
    sequencer_core_push_eg_depths(synth, sequencer_core_patch_voice_osc_or_all(s_arp.patch), filter,
                                  s_arp.vp.filter_authored);
    if (sequencer_core_is_wavetable_patch(s_arp.patch)) {
        seq_voice_layout_t layout;
        uint8_t scan_osc_mask = arp_voice_layout(&layout) ? layout.audible_osc_mask : VOICE_BASE_OSC_MASK;
        sequencer_core_push_eg_scan(synth, scan_osc_mask, filter, s_arp.vp.filter_authored);
    }
    if (seq_filter_routes_eg1(filter)) arp_push_eg1(&s_arp.vp.eg1);
}

static void arp_push_filter(const seq_filter_t *filter)
{
    arp_push_filter_stage(filter);
    arp_push_filter_eg_routing(filter);
}

#if CONFIG_SEQ_LFO_SHARED
static uint8_t s_lfo1_bank_ref = LFO_BANK_NONE;
static uint8_t s_lfo2_bank_ref = LFO_BANK_NONE;

static bool arp_lfo_target_map(lfo_target_map_t *out)
{
    seq_voice_layout_t layout;
    if (arp_voice_layout(&layout)) {
        *out = (lfo_target_map_t){
            .filter_amp_pan_dist_osc_mask = layout.filter_amp_osc_mask,
            .pitch_osc_mask = layout.audible_osc_mask,
            .scan_osc_mask  = layout.audible_osc_mask,
        };
        return true;
    }
    return lfo_targets_of_patch(s_arp.patch, out);
}

static void arp_connect_shared_lfo(uint8_t mod_slot, const seq_lfo_t *lfo_or_null,
                                   uint8_t *bank_ref)
{
    lfo_target_map_t map;
    if (arp_lfo_target_map(&map))
        (void)lfo_bank_bind(sequencer_core_arp_synth(), mod_slot, &map, lfo_or_null,
                            sequencer_core_get_bpm(), bank_ref);
    else
        lfo_bank_release_keep_wiring(bank_ref);
}

static void arp_connect_lfo1(const seq_lfo_t *lfo_or_null)
{
    arp_connect_shared_lfo(VOICE_LFO_SLOT_LFO1, lfo_or_null, &s_lfo1_bank_ref);
}

static void arp_connect_lfo2(const seq_lfo_t *lfo_or_null)
{
    arp_connect_shared_lfo(VOICE_LFO_SLOT_LFO2, lfo_or_null, &s_lfo2_bank_ref);
}

static void arp_release_lfo2_keep_patch_wiring(void)
{
    lfo_bank_release_keep_wiring(&s_lfo2_bank_ref);
}

bool arp_lfo1_on_shared_synth(void) { return s_lfo1_bank_ref != LFO_BANK_NONE; }
bool arp_lfo2_on_shared_synth(void) { return s_lfo2_bank_ref != LFO_BANK_NONE; }

static bool arp_lfo1_runs_in_amy(void) { return arp_lfo1_on_shared_synth(); }

void arp_core_refresh_lfo_freq(void) {}

#else

static bool arp_lfo1_runs_in_amy(void)
{
    return sequencer_core_has_native_lfo_carrier(s_arp.patch, NULL);
}

static void arp_connect_lfo1(const seq_lfo_t *lfo_or_null)
{
    seq_voice_layout_t layout;
    if (arp_lfo1_runs_in_amy() && arp_voice_layout(&layout))
        voice_apply_native_lfo(sequencer_core_arp_synth(), lfo_or_null,
                               sequencer_core_get_bpm(), layout.lfo_carrier_osc,
                               layout.audible_osc_mask, layout.filter_amp_osc_mask);
}

static void arp_connect_lfo2(const seq_lfo_t *lfo_or_null) { (void)lfo_or_null; }
static void arp_release_lfo2_keep_patch_wiring(void) {}

bool arp_lfo1_on_shared_synth(void) { return false; }
bool arp_lfo2_on_shared_synth(void) { return false; }

static void arp_push_osc_rate(uint8_t osc, note_div_t rate)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth                  = sequencer_core_arp_synth();
    e->osc                    = osc;
    e->freq_coefs[COEF_CONST] = lfo_rate_to_capped_hz(rate, sequencer_core_get_bpm());
    amy_helpers_event_send(e);
}

void arp_core_refresh_lfo_freq(void)
{
    const seq_lfo_t *lfo = &s_arp.vp.lfo;
    if (!s_arp.vp.lfo_authored || !lfo->enabled) return;

    seq_voice_layout_t layout;
    if (!arp_lfo1_runs_in_amy() || !arp_voice_layout(&layout)) return;

    uint8_t wobble_osc = (uint8_t)(layout.lfo_carrier_osc + 1u);
    arp_push_osc_rate(layout.lfo_carrier_osc, lfo->rate);
    arp_push_osc_rate(wobble_osc, (note_div_t)lfo->wobble_rate);
}
#endif

static void arp_disconnect_lfo1(void) { arp_connect_lfo1(NULL); }
static void arp_disconnect_lfo2(void) { arp_connect_lfo2(NULL); }

static void arp_apply_stored_lfo1(void)
{
    bool lfo_on = s_arp.vp.lfo_authored && s_arp.vp.lfo.enabled;
    if (lfo_on) arp_connect_lfo1(&s_arp.vp.lfo);
    else        arp_disconnect_lfo1();
}

static void arp_apply_stored_lfo2(void)
{
    if (s_arp.vp.lfo2_authored) arp_connect_lfo2(&s_arp.vp.lfo2);
    else                        arp_release_lfo2_keep_patch_wiring();
}

static void arp_push_portamento(void)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth         = sequencer_core_arp_synth();
    e->portamento_ms = s_arp.portamento_ms;
    amy_helpers_event_send(e);
}

static void arp_configure_synth(void)
{
    voice_unison_t unison = arp_effective_unison();
    sequencer_core_arp_configure(s_arp.patch, sequencer_core_arp_voices(),
                                 s_arp.vp.filter_authored, s_arp.vp.filter.ks_feedback,
                                 s_arp.vp.filter.ks_pluck_duty_offset,
                                 (unison.count > 1u) ? &unison : NULL);
}

static void arp_push_params_lost_in_configure(void)
{
    bool patch_has_own_envelope = !sequencer_core_is_wave_patch(s_arp.patch);
    if (!patch_has_own_envelope || s_arp.vp.eg0_authored) arp_push_eg0(&s_arp.vp.eg0);
    arp_apply_stored_lfo1();
    arp_apply_stored_lfo2();
    if (s_arp.vp.filter_authored) arp_push_filter(&s_arp.vp.filter);
    if (s_arp.vp.eg1_authored)   arp_push_eg1(&s_arp.vp.eg1);
    arp_reapply_dist();
    arp_push_portamento();
}

static void arp_rebuild_synth(void)
{
    /* First: a scheduled note that fires while the voices are rebuilt rings forever. */
    arp_unschedule_and_silence();
    arp_configure_synth();
    arp_push_params_lost_in_configure();
    arp_core_request_reschedule();
}

void arp_params_file_defaults(arp_params_t *file_defaults)
{
    memset(file_defaults, 0, sizeof(*file_defaults));
    file_defaults->enabled        = false;
    file_defaults->patch          = PATCH_DX7_E_PIANO_1;
    file_defaults->dir            = ARP_UP;
    file_defaults->octaves        = 1;
    file_defaults->loops_per_play = SEQ_PLAY_1_IN_1;
    file_defaults->rate           = NOTE_DIV_1_16;
    file_defaults->gate_pct       = 75;
    file_defaults->scale_index    = SCALE_INDEX_CHROMATIC;
    file_defaults->root_note      = MIDI_NOTE_E2;
    file_defaults->quant_mode     = ARP_QUANT_CHORD;
    file_defaults->unison         = (voice_unison_t){ .count  = VOICE_UNISON_COUNT_UNSET,
                                                      .stereo = 1u,
                                                      .shift  = VOICE_UNISON_SHIFT_CENTER };
    for (uint8_t slot = 0; slot < ARP_MAX_SLOTS; slot++)
        file_defaults->slots[slot] = ARP_SLOT_EMPTY;

    voice_params_t *vp = &file_defaults->vp;
    voice_params_init_defaults(vp);
    vp->eg0.attack_ms   = 4;
    vp->eg0.decay_ms    = 250;
    vp->eg0.sustain_pct = 30;
    vp->eg0.release_ms  = 200;
    vp->eg0.eg_type     = ENVELOPE_NORMAL;

    vp->eg1.attack_ms   = 15;
    vp->eg1.decay_ms    = 400;
    vp->eg1.sustain_pct = 20;
    vp->eg1.release_ms  = 300;
    vp->eg1.eg_type     = ENVELOPE_NORMAL;

    vp->filter.eg_depth[SEQ_EG1][SEQ_EG_TARGET_CUTOFF] = ARP_DEFAULT_EG1_CUTOFF_DEPTH_OCT;
    vp->filter.filter_type = SEQ_FILTER_NONE;
    vp->filter.cutoff_hz   = 800.0f;
    vp->filter.resonance   = 1.0f;

    vp->lfo.wave    = LFO_WAVE_SINE;
    vp->lfo.rate    = NOTE_DIV_1_1;
    vp->lfo.depth   = 50;
    vp->lfo.targets = LFO_TARGET_BIT(LFO_TARGET_FILTER);
}

static void arp_state_from_params(const arp_params_t *p)
{
    memset(&s_arp, 0, sizeof(s_arp));
    s_arp.enabled          = p->enabled;
    s_arp.muted            = p->muted;
    s_arp.dir              = p->dir;
    s_arp.octaves          = SEQ_CLAMP_U8(p->octaves, 1, ARP_OCT_MAX);
    s_arp.rate             = p->rate;
    s_arp.loops_per_play   = seq_round_down_loops_per_play(p->loops_per_play);
    s_arp.gate_pct         = p->gate_pct;
    s_arp.scale_index      = (p->scale_index < QUANTIZER_SCALE_COUNT) ? p->scale_index
                                                                     : SCALE_INDEX_CHROMATIC;
    s_arp.root_note        = p->root_note;
    s_arp.quant_mode       = (arp_quant_mode_t)p->quant_mode;
    s_arp.patch            = p->patch;
    s_arp.portamento_ms    = p->portamento_ms;
    s_arp.unison           = p->unison;
    s_arp.vp               = p->vp;
    memcpy(s_arp.slots, p->slots, sizeof(s_arp.slots));
}

void arp_core_init(void)
{
    arp_params_t boot;
    arp_params_file_defaults(&boot);
    boot.enabled     = CONFIG_SEQ_ARP_DEFAULT_ENABLED;
    boot.octaves     = CONFIG_SEQ_ARP_DEFAULT_OCTAVES;
    boot.gate_pct    = CONFIG_SEQ_ARP_DEFAULT_GATE_PCT;
    boot.scale_index = CONFIG_SEQ_ARP_DEFAULT_SCALE;
    boot.root_note   = CONFIG_SEQ_ARP_DEFAULT_ROOT_NOTE;
    boot.patch       = CONFIG_SEQ_ARP_DEFAULT_PATCH;
    arp_state_from_params(&boot);

    DIAG_HEAP_CHECK("arp_init: before arp_configure");
    arp_rebuild_synth();
    DIAG_HEAP_CHECK("arp_init: after arp_configure");
    ESP_LOGI(TAG, "arp_core initialized (synth %u)", sequencer_core_arp_synth());
}

typedef struct {
    int16_t notes[ARP_MAX_SLOTS];
    uint8_t count;
} arp_cycle_t;

static arp_cycle_t arp_cycle_notes_and_rests_skipping_gaps(void)
{
    arp_cycle_t cycle = { .count = 0 };
    for (uint8_t slot = 0; slot < ARP_MAX_SLOTS; slot++) {
        if (s_arp.slots[slot] != ARP_SLOT_EMPTY)
            cycle.notes[cycle.count++] = s_arp.slots[slot];
    }
    return cycle;
}

static void arp_cycle_sort_ascending(arp_cycle_t *cycle)
{
    int16_t *notes = cycle->notes;
    for (uint8_t sorted = 0; sorted + 1 < cycle->count; sorted++) {
        for (uint8_t i = 0; i + 1 < cycle->count - sorted; i++) {
            if (notes[i] > notes[i + 1]) {
                int16_t higher = notes[i];
                notes[i]     = notes[i + 1];
                notes[i + 1] = higher;
            }
        }
    }
}

static bool arp_slot_has_note(uint8_t slot)
{
    return s_arp.slots[slot] >= 0;
}

static uint8_t arp_slots_before_first_gap(void)
{
    uint8_t slots = 0;
    while (slots < ARP_MAX_SLOTS && s_arp.slots[slots] != ARP_SLOT_EMPTY) slots++;
    return slots;
}

static arp_cycle_t arp_cycle_sorted_notes_until_first_gap(void)
{
    arp_cycle_t cycle = { .count = 0 };
    uint8_t slots_before_gap = arp_slots_before_first_gap();
    for (uint8_t slot = 0; slot < slots_before_gap; slot++) {
        if (arp_slot_has_note(slot))
            cycle.notes[cycle.count++] = s_arp.slots[slot];
    }
    arp_cycle_sort_ascending(&cycle);
    return cycle;
}

static bool arp_step_note(const arp_cycle_t *cycle, uint8_t step, uint8_t *out_note)
{
    uint8_t position = step % cycle->count;
    uint8_t octave   = step / cycle->count;
    int16_t note = (s_arp.dir == ARP_DOWN) ? cycle->notes[cycle->count - 1 - position]
                                           : cycle->notes[position];
    if (note == ARP_SLOT_REST) return false;
    int32_t transposed = (int32_t)note + (int32_t)octave * SEMITONES_PER_OCTAVE;
    *out_note = arp_snap(sequencer_core_clamp_melodic_note(transposed));
    return true;
}

static void arp_reschedule(void)
{
    arp_unschedule_and_silence();
    if (!s_arp.enabled || s_arp.solo_muted || s_arp.muted) return;

    arp_cycle_t cycle = (s_arp.dir == ARP_SLOT_ORDER)
                            ? arp_cycle_notes_and_rests_skipping_gaps()
                            : arp_cycle_sorted_notes_until_first_gap();
    if (cycle.count == 0) return;

    uint8_t  pattern_steps = (uint8_t)(cycle.count * s_arp.octaves);
    uint32_t step_ticks    = note_div_ticks(s_arp.rate);
    uint32_t gate_ticks    = (step_ticks * s_arp.gate_pct) / 100u;
    if (gate_ticks < 1) gate_ticks = 1;

    uint32_t scheduled_steps = pattern_steps;
    uint32_t loop_ticks      = (uint32_t)pattern_steps * step_ticks;
    bool plays_first_bar_of_every_n = s_arp.loops_per_play > 1u;
    if (plays_first_bar_of_every_n) {
        uint32_t steps_starting_in_bar = (SEQ_TICKS_PER_BAR + step_ticks - 1u) / step_ticks;
        scheduled_steps = steps_starting_in_bar;
        loop_ticks      = SEQ_TICKS_PER_BAR * (uint32_t)s_arp.loops_per_play;
    }

    float velocity = NOTE_VELOCITY * s_arp.vp.amp_trim;
    if (velocity > 1.0f) velocity = 1.0f;

    uint32_t tag_base = sequencer_core_arp_tag_base();
    for (uint32_t step = 0; step < scheduled_steps; step++) {
        uint8_t note;
        if (!arp_step_note(&cycle, step % pattern_steps, &note)) continue;
        sequencer_core_arp_emit_note(tag_base + step * TAGS_PER_STEP, note, velocity,
                                     SEQ_LOOP_POS_OF_STEP_0 + step * step_ticks,
                                     gate_ticks, loop_ticks);
    }
}

void arp_set_enabled(bool enabled)
{
    if (s_arp.enabled == enabled) return;
    s_arp.enabled = enabled;
    arp_core_request_reschedule();
    ESP_LOGI(TAG, "arp %s", enabled ? "enabled" : "disabled");
}

void arp_set_solo_muted(bool muted)
{
    if (s_arp.solo_muted == muted) return;
    s_arp.solo_muted = muted;
    arp_reschedule();
}

void arp_set_muted(bool muted)
{
    if (s_arp.muted == muted) return;
    s_arp.muted = muted;
    if (muted) arp_reschedule();
    else       arp_core_request_reschedule();
}

void arp_set_direction(arp_dir_t dir)
{
    if (s_arp.dir == dir) return;
    s_arp.dir = dir;
    arp_core_request_reschedule();
}

void arp_set_octaves(uint8_t octaves)
{
    octaves = SEQ_CLAMP_U8(octaves, 1, ARP_OCT_MAX);
    if (s_arp.octaves == octaves) return;
    s_arp.octaves = octaves;
    arp_core_request_reschedule();
}

void arp_set_loops_per_play(uint8_t loops_per_play)
{
    loops_per_play = seq_round_down_loops_per_play(loops_per_play);
    if (s_arp.loops_per_play == loops_per_play) return;
    s_arp.loops_per_play = loops_per_play;
    arp_core_request_reschedule();
}

void arp_set_rate(note_div_t rate)
{
    if (rate >= NOTE_DIV_STD_COUNT) return;
    if (s_arp.rate == rate) return;
    s_arp.rate = rate;
    arp_core_request_reschedule();
}

void arp_set_gate_pct(uint8_t gate_pct)
{
    gate_pct = SEQ_CLAMP_U8(gate_pct, ARP_GATE_PCT_MIN, ARP_GATE_PCT_MAX);
    if (s_arp.gate_pct == gate_pct) return;
    s_arp.gate_pct = gate_pct;
    arp_core_request_reschedule();
}

void arp_set_scale(uint8_t scale_index)
{
    if (scale_index >= QUANTIZER_SCALE_COUNT) scale_index = SCALE_INDEX_CHROMATIC;
    if (s_arp.scale_index == scale_index) return;
    s_arp.scale_index = scale_index;
    arp_core_request_reschedule();
}

void arp_set_root_note(uint8_t root_note)
{
    root_note = SEQ_CLAMP_U8(root_note, 0, 127);
    if (s_arp.root_note == root_note) return;
    s_arp.root_note = root_note;
    arp_core_request_reschedule();
}

void arp_set_quant_mode(arp_quant_mode_t mode)
{
    if ((unsigned)mode >= ARP_QUANT_COUNT) mode = ARP_QUANT_CHORD;
    if (s_arp.quant_mode == mode) return;
    s_arp.quant_mode = mode;
    arp_core_request_reschedule();
}

void arp_set_patch(uint16_t patch)
{
    patch = SEQ_CLAMP_U16(patch, 0, SEQ_PATCH_MAX);
    if (s_arp.patch == patch) return;
    s_arp.patch = patch;
    arp_rebuild_synth();
}

void arp_get_unison(voice_unison_t *out)
{
    if (!out) return;
    bool never_set = s_arp.unison.count == VOICE_UNISON_COUNT_UNSET;
    *out = never_set ? voice_unison_defaults() : s_arp.unison;
}

uint8_t arp_unison_max(void)
{
    return sequencer_core_unison_max_for(s_arp.patch, sequencer_core_arp_voices(),
                                         arp_unison_stereo());
}

void arp_set_unison(const voice_unison_t *unison)
{
    if (!unison) return;
    uint8_t old_copies = arp_effective_unison_copies();
    bool    old_stereo = arp_unison_stereo();

    s_arp.unison = voice_unison_clamped(unison, 1u);

    uint8_t copies = arp_effective_unison_copies();
    bool    stereo = s_arp.unison.stereo != 0u;
    if (voice_unison_osc_layout_differs(old_copies, old_stereo, copies, stereo)) {
        arp_rebuild_synth();
    } else if (copies > 1u) {
        voice_unison_t effective = arp_effective_unison();
        voice_push_unison_in_place(sequencer_core_arp_synth(), s_arp.patch, &effective, 1.0f);
    }
}

void arp_core_fm_voice_changed(fm_push_scope_t fm_push_scope)
{
#if CONFIG_SYNTH_CUSTOM_FM
    if (s_arp.patch == SEQ_PATCH_FM_CUSTOM) {
        fm_voice_push(sequencer_core_arp_synth(), &fm_custom_voice, fm_push_scope);
    }
#else
    (void)fm_push_scope;
#endif
}

void arp_core_additive_voice_changed(void)
{
#if CONFIG_SYNTH_ADDITIVE
    if (s_arp.patch == SEQ_PATCH_ADDITIVE_CUSTOM) {
        additive_voice_push_ratios_and_levels(sequencer_core_arp_synth(), &additive_custom_voice);
    }
#endif
}

static void arp_clamp_envelope(seq_env_t *env)
{
    env->attack_ms  = SEQ_CLAMP_U32(env->attack_ms,
                                    VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    env->release_ms = SEQ_CLAMP_U32(env->release_ms,
                                    VOICE_ENV_RELEASE_MIN_MS, VOICE_ENV_TIME_MAX_MS);
}

void arp_get_eg0(seq_env_t *out)
{
    if (out) *out = s_arp.vp.eg0;
}

void arp_set_eg0(const seq_env_t *env)
{
    if (!env) return;
    s_arp.vp.eg0 = *env;
    arp_clamp_envelope(&s_arp.vp.eg0);
    s_arp.vp.eg0_authored = true;
    arp_push_eg0(&s_arp.vp.eg0);
    ESP_LOGI(TAG, "arp env -> A%u D%u S%u%% R%u",
             (unsigned)s_arp.vp.eg0.attack_ms, (unsigned)s_arp.vp.eg0.decay_ms,
             (unsigned)s_arp.vp.eg0.sustain_pct, (unsigned)s_arp.vp.eg0.release_ms);
}

void arp_get_eg1(seq_env_t *out)
{
    if (out) *out = s_arp.vp.eg1;
}

void arp_set_eg1(const seq_env_t *env)
{
    if (!env) return;
    s_arp.vp.eg1 = *env;
    arp_clamp_envelope(&s_arp.vp.eg1);
    s_arp.vp.eg1_authored = true;
    arp_push_eg1(&s_arp.vp.eg1);
    ESP_LOGI(TAG, "arp env1 -> A%u D%u S%u%% R%u",
             (unsigned)s_arp.vp.eg1.attack_ms, (unsigned)s_arp.vp.eg1.decay_ms,
             (unsigned)s_arp.vp.eg1.sustain_pct, (unsigned)s_arp.vp.eg1.release_ms);
}

void arp_get_filter(seq_filter_t *out)
{
    if (out) *out = s_arp.vp.filter;
}

void arp_preview_eg0(const seq_env_t *env)
{
    if (env) arp_push_eg0(env);
}

void arp_preview_eg1(const seq_env_t *env)
{
    if (env) arp_push_eg1(env);
}

void arp_preview_filter(const seq_filter_t *filter)
{
    if (filter) arp_push_filter(filter);
}

void arp_set_filter(const seq_filter_t *filter)
{
    if (!filter) return;
    s_arp.vp.filter = *filter;
    s_arp.vp.filter_authored = true;
    arp_push_filter(&s_arp.vp.filter);
    ESP_LOGI(TAG, "arp filter -> type%u %.0fHz Q%.2f en=%d",
             s_arp.vp.filter.filter_type, (double)s_arp.vp.filter.cutoff_hz,
             (double)s_arp.vp.filter.resonance, s_arp.vp.filter.enabled);
}

void arp_get_dist(seq_dist_t *out)
{
    if (out) *out = s_arp.vp.dist;
}

void arp_preview_dist(const seq_dist_t *dist)
{
    arp_push_dist(dist);
}

void arp_set_dist(const seq_dist_t *dist)
{
    if (!dist) return;
    s_arp.vp.dist = *dist;
    voice_dist_clamp(&s_arp.vp.dist);
    s_arp.vp.dist_authored = true;
    arp_push_dist(&s_arp.vp.dist);
    ESP_LOGI(TAG, "arp dist -> type%u drv%u bit%u rte%u mix%u",
             s_arp.vp.dist.stages, s_arp.vp.dist.drive, s_arp.vp.dist.bits,
             s_arp.vp.dist.rate, s_arp.vp.dist.mix);
}

void arp_reapply_dist(void)
{
    if (s_arp.vp.dist_authored) arp_push_dist(&s_arp.vp.dist);
}

void arp_core_refresh_key_track(void)
{
    const seq_filter_t *filter = &s_arp.vp.filter;
    if (s_arp.vp.filter_authored && filter->enabled && filter->key_track != 0.0f)
        arp_push_filter(filter);
}

static bool arp_drop_lfo2_targets_taken_by_lfo1(void)
{
    uint8_t taken = s_arp.vp.lfo2.targets & s_arp.vp.lfo.targets;
    s_arp.vp.lfo2.targets &= (uint8_t)~taken;
    return taken != 0;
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
    if (arp_drop_lfo2_targets_taken_by_lfo1()) arp_apply_stored_lfo2();
    arp_apply_stored_lfo1();
    ESP_LOGI(TAG, "arp LFO -> en=%d wave=%u rate=%u depth=%u tgt=0x%02x",
             lfo->enabled, (unsigned)lfo->wave, (unsigned)lfo->rate,
             (unsigned)lfo->depth, (unsigned)lfo->targets);
}

bool arp_get_lfo2(seq_lfo_t *out)
{
    if (out) *out = s_arp.vp.lfo2;
    return s_arp.vp.lfo2_authored;
}

void arp_set_lfo2(const seq_lfo_t *lfo, bool authored)
{
    if (!lfo) return;
    bool gives_up_mod_slot = s_arp.vp.lfo2_authored && !authored;
    s_arp.vp.lfo2 = *lfo;
    (void)arp_drop_lfo2_targets_taken_by_lfo1();
    s_arp.vp.lfo2_authored = authored;
    ESP_LOGI(TAG, "arp LFO2 -> %s en=%d wave=%u rate=%u depth=%u tgt=0x%02x",
             authored ? "open" : "collapsed", lfo->enabled, (unsigned)lfo->wave,
             (unsigned)lfo->rate, (unsigned)lfo->depth,
             (unsigned)s_arp.vp.lfo2.targets);

    bool only_a_rebuild_restores_patch_lfo =
        gives_up_mod_slot && lfo_targets_patch_has_own_lfo(s_arp.patch);
    if (only_a_rebuild_restores_patch_lfo) {
        arp_rebuild_synth();
        return;
    }
    if (gives_up_mod_slot) arp_disconnect_lfo2();
    else                   arp_apply_stored_lfo2();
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
    arp_rebuild_synth();
}

void arp_set_slot(uint8_t slot, int16_t note_or_sentinel)
{
    if (slot >= ARP_MAX_SLOTS) return;
    int16_t value = note_or_sentinel;
    if (value >= 0)                  value = (int16_t)sequencer_core_clamp_melodic_note(value);
    else if (value != ARP_SLOT_REST) value = ARP_SLOT_EMPTY;
    if (s_arp.slots[slot] == value) return;
    s_arp.slots[slot] = value;
    arp_core_request_reschedule();
}

static struct {
    bool    running;
    float   phase;
    float   held_random;
    uint8_t driven_targets;
} s_software_lfo;

static void arp_software_lfo_advance(const seq_lfo_t *lfo)
{
    float phase = s_software_lfo.phase +
                  lfo_rate_to_software_hz(lfo->rate, sequencer_core_get_bpm()) * SERVICE_PERIOD_S;
    if (phase >= 1.0f) {
        phase -= 1.0f;
        if (lfo->wave == LFO_WAVE_RANDOM) s_software_lfo.held_random = lfo_random_bipolar();
    }
    s_software_lfo.phase = phase;
}

static float arp_software_lfo_value(lfo_wave_t wave)
{
    float phase = s_software_lfo.phase;
    switch (wave) {
        case LFO_WAVE_SINE:     return sinf(2.0f * (float)M_PI * phase);
        case LFO_WAVE_TRIANGLE: return (phase < 0.5f) ? (4.0f * phase - 1.0f)
                                                      : (3.0f - 4.0f * phase);
        case LFO_WAVE_SAW_UP:   return 2.0f * phase - 1.0f;
        case LFO_WAVE_SAW_DOWN: return 1.0f - 2.0f * phase;
        case LFO_WAVE_SQUARE:   return (phase < 0.5f) ? 1.0f : -1.0f;
        case LFO_WAVE_RANDOM:   return s_software_lfo.held_random;
        default:                return 0.0f;
    }
}

static float octaves_to_ratio(float octaves)
{
    return powf(2.0f, octaves);
}

static void arp_software_lfo_push(const seq_lfo_t *lfo, float lfo_value)
{
    uint8_t synth = sequencer_core_arp_synth();
    const seq_filter_t *filter = &s_arp.vp.filter;
    float depth = (float)lfo->depth / 100.0f;

    amy_event *e = amy_helpers_event_begin();
    e->synth = synth;
    if (LFO_HAS_TARGET(lfo, LFO_TARGET_FILTER)) {
        float center_hz = (filter->enabled && filter->cutoff_hz > 0.0f)
                          ? sequencer_core_filter_hz_at_zero_note(filter)
                          : SOFTWARE_LFO_CUTOFF_HZ_WHEN_FILTER_OFF;
        e->filter_freq_coefs[COEF_CONST] =
            center_hz * octaves_to_ratio(voice_lfo_filter_octaves(lfo) * lfo_value);
    }
    if (LFO_HAS_TARGET(lfo, LFO_TARGET_PAN))
        e->pan_coefs[COEF_CONST] = PAN_CENTER + depth * VOICE_LFO_DEPTH_PAN * lfo_value;
    amy_helpers_event_send(e);

    if (LFO_HAS_TARGET(lfo, LFO_TARGET_AMP))
        synth_level_set_software_lfo(synth, 1.0f - depth * (0.5f - 0.5f * lfo_value));

    if (lfo->targets & LFO_TARGETS_DIST)
        voice_push_software_lfo_to_dist(synth, &s_arp.vp.dist, lfo, lfo_value);

    if (LFO_HAS_TARGET(lfo, LFO_TARGET_PITCH)) {
        amy_event *pitch_event = amy_helpers_event_begin();
        pitch_event->synth = synth;
        pitch_event->osc   = VOICE_BASE_OSC;
        pitch_event->freq_coefs[COEF_CONST] =
            ZERO_LOGFREQ_IN_HZ * octaves_to_ratio(depth * VOICE_LFO_DEPTH_PITCH_OCT * lfo_value);
        amy_helpers_event_send(pitch_event);
    }
}

static void arp_software_lfo_stop(void)
{
    uint8_t synth  = sequencer_core_arp_synth();
    uint8_t driven = s_software_lfo.driven_targets;
    s_software_lfo.running = false;

    if (driven & LFO_TARGET_BIT(LFO_TARGET_FILTER))
        sequencer_core_push_filter(synth, &s_arp.vp.filter, s_arp.patch == SEQ_PATCH_KS);

    for (int target = 0; target < LFO_TARGET_COUNT; target++) {
        uint8_t target_bit = LFO_TARGET_BIT(target);
        bool rests_at_stored_value = target == LFO_TARGET_FILTER ||
                                     (target_bit & LFO_TARGETS_DIST);
        if ((driven & target_bit) && !rests_at_stored_value)
            lfo_push_target_neutral(synth, (lfo_target_t)target);
    }

    if (driven & LFO_TARGETS_DIST) voice_apply_dist_base_osc(synth, &s_arp.vp.dist);
}

static void arp_software_lfo_service(void)
{
    const seq_lfo_t *lfo = &s_arp.vp.lfo;
    bool needed = s_arp.enabled && lfo->enabled && lfo->targets != 0 &&
                  !arp_lfo1_runs_in_amy();
    if (!needed) {
        if (s_software_lfo.running) arp_software_lfo_stop();
        return;
    }

    if (!s_software_lfo.running) {
        s_software_lfo.running = true;
        s_software_lfo.phase   = 0.0f;
    }
    s_software_lfo.driven_targets = lfo->targets;
    arp_software_lfo_advance(lfo);
    arp_software_lfo_push(lfo, arp_software_lfo_value(lfo->wave));
}

void arp_core_request_reschedule(void)
{
    s_reschedule_requested = true;
}

void arp_core_service(void)
{
    arp_software_lfo_service();
    if (!s_reschedule_requested) return;
    s_reschedule_requested = false;
    arp_reschedule();
}

bool arp_get_enabled(void) { return s_arp.enabled; }
bool arp_get_muted(void) { return s_arp.muted; }
arp_dir_t arp_get_direction(void) { return s_arp.dir; }
uint8_t arp_get_octaves(void) { return s_arp.octaves; }
uint8_t arp_get_loops_per_play(void) { return s_arp.loops_per_play; }
note_div_t arp_get_rate(void) { return s_arp.rate; }
uint8_t arp_get_gate_pct(void) { return s_arp.gate_pct; }
uint8_t arp_get_scale(void) { return s_arp.scale_index; }
uint8_t arp_get_root_note(void) { return s_arp.root_note; }
arp_quant_mode_t arp_get_quant_mode(void) { return s_arp.quant_mode; }
uint16_t arp_get_patch(void) { return s_arp.patch; }

int16_t arp_get_slot(uint8_t slot)
{
    if (slot >= ARP_MAX_SLOTS) return ARP_SLOT_EMPTY;
    return s_arp.slots[slot];
}

int16_t arp_get_slot_snapped(uint8_t slot)
{
    if (slot >= ARP_MAX_SLOTS || !arp_slot_has_note(slot)) return ARP_SLOT_EMPTY;
    return (int16_t)arp_snap((uint8_t)s_arp.slots[slot]);
}

void arp_set_amp_trim(float amp_scale)
{
    amp_scale = SEQ_CLAMP_F32(amp_scale, 0.0f, 1.0f);
    if (fabsf(s_arp.vp.amp_trim - amp_scale) < AMP_TRIM_MIN_CHANGE) return;
    s_arp.vp.amp_trim = amp_scale;
    arp_core_request_reschedule();
}

float arp_get_amp_trim(void) { return s_arp.vp.amp_trim; }

void arp_set_portamento_ms(uint16_t ms)
{
    ms = SEQ_CLAMP_U16(ms, 0, ARP_PORTAMENTO_MAX_MS);
    if (s_arp.portamento_ms == ms) return;
    s_arp.portamento_ms = ms;
    arp_push_portamento();
}

uint16_t arp_get_portamento_ms(void) { return s_arp.portamento_ms; }
