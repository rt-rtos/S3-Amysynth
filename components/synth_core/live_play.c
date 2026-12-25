#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS

#include "live_play.h"
#include "amy_helpers.h"
#include "sequencer_core.h"
#include "seq_core_config.h"
#include "voice_config.h"
#include "lfo_bank.h"
#include "synth_level.h"
#include "synth_slots.h"
#include "synth_ui.h"
#include "seq_clamp.h"
#include "custompatches/fm_voice.h"
#include "esp_log.h"
#include <stdatomic.h>
#include <math.h>
#include <string.h>

#define LIVE_VOICES 4

#define PATCH_DX7_E_PIANO_1 138
#define PATCH_FALLBACK      0

#define MIDI_NOTE_COUNT   128u
#define MIDI_VELOCITY_MAX 127.0f
#define NOTE_OFF_VELOCITY 0.0f

#define PAN_CENTER 0.5f

#define SERVICE_PERIOD_S (SYNTH_UI_FRAME_MS / 1000.0f)
#define SOFTWARE_LFO_CUTOFF_HZ_WHEN_FILTER_OFF 1000.0f

static const char *TAG = "live_play";

static bool     s_ready = false;
static uint16_t s_patch = CONFIG_SEQ_MELODIC_PATCH;

static bool     s_wave_group_selected = SEQ_PATCH_IS_CYCLED_WITH_WAVES(CONFIG_SEQ_MELODIC_PATCH);
static uint16_t s_last_wave_patch     = SEQ_PATCH_SINE;
static uint16_t s_last_non_wave_patch = PATCH_DX7_E_PIANO_1;

static uint16_t       s_glide_ms = 0;
static voice_unison_t s_unison;

static voice_params_t s_params;
static bool           s_params_initialized = false;

void live_play_params_file_defaults(live_play_params_t *out)
{
    memset(out, 0, sizeof(*out));
    out->patch               = SEQ_PATCH_SINE;
    out->wave_group_selected = true;
    out->last_wave_patch     = SEQ_PATCH_SINE;
    out->last_non_wave_patch = PATCH_DX7_E_PIANO_1;

    out->unison.count  = VOICE_UNISON_COUNT_UNSET;
    out->unison.stereo = 1u;
    out->unison.shift  = VOICE_UNISON_SHIFT_CENTER;

    voice_params_t *vp = &out->vp;
    voice_params_init_defaults(vp);
    vp->eg0.attack_ms   = 4;
    vp->eg0.decay_ms    = 250;
    vp->eg0.sustain_pct = 75;
    vp->eg0.release_ms  = 250;
    vp->eg0.eg_type     = ENVELOPE_NORMAL;
    vp->eg1.attack_ms   = 15;
    vp->eg1.decay_ms    = 400;
    vp->eg1.sustain_pct = 20;
    vp->eg1.release_ms  = 300;
    vp->eg1.eg_type     = ENVELOPE_NORMAL;
    vp->filter.filter_type = SEQ_FILTER_NONE;
    vp->filter.cutoff_hz   = 800.0f;
    vp->filter.resonance   = 1.0f;
    vp->lfo.wave    = LFO_WAVE_SINE;
    vp->lfo.rate    = NOTE_DIV_1_1;
    vp->lfo.depth   = 50;
    vp->lfo.targets = LFO_TARGET_BIT(LFO_TARGET_FILTER);
}

static void live_init_params_once(void)
{
    if (s_params_initialized) return;
    live_play_params_t defaults;
    live_play_params_file_defaults(&defaults);
    s_params = defaults.vp;
    s_params_initialized = true;
}

static voice_params_t *live_params(void)
{
    live_init_params_once();
    return &s_params;
}

static bool live_unison_stereo(void)
{
    voice_unison_t unison;
    live_play_get_unison(&unison);
    return unison.stereo != 0u;
}

static uint8_t live_effective_unison_copies(void)
{
    return sequencer_core_unison_copies_for(s_patch, s_unison.bypass ? 1u : s_unison.count,
                                            LIVE_VOICES, live_unison_stereo());
}

static voice_unison_t live_effective_unison(void)
{
    voice_unison_t unison;
    live_play_get_unison(&unison);
    unison.count = live_effective_unison_copies();
    return unison;
}

static bool live_voice_layout(seq_voice_layout_t *out)
{
    return sequencer_core_voice_layout(s_patch, live_effective_unison_copies(),
                                       live_unison_stereo(), out);
}

static void live_push_eg0(const seq_env_t *env)
{
    sequencer_core_push_eg0_osc(LIVE_SYNTH, sequencer_core_patch_voice_osc_or_all(s_patch), env);
}

static void live_push_eg1(const seq_env_t *env)
{
    sequencer_core_push_eg1(LIVE_SYNTH, VOICE_BASE_OSC, env);
}

static void live_push_dist(const seq_dist_t *dist)
{
    seq_voice_layout_t layout;
    uint8_t unison_osc_mask = live_voice_layout(&layout) ? layout.unison_head_osc_mask : 0u;
    if (!unison_osc_mask) {
        voice_apply_dist_base_osc(LIVE_SYNTH, dist);
        return;
    }
    for (uint8_t osc = 0; (uint8_t)(unison_osc_mask >> osc) != 0u; osc++)
        if (unison_osc_mask & (uint8_t)(1u << osc))
            voice_apply_dist_osc(LIVE_SYNTH, osc, dist);
}

static void live_push_filter_stage(const seq_filter_t *filter)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth = LIVE_SYNTH;
    if (filter->enabled) {
        e->filter_type = filter->filter_type;
        e->filter_freq_coefs[COEF_CONST] = sequencer_core_filter_hz_at_zero_note(filter);
        e->resonance = filter->resonance;
    } else {
        e->filter_type = FILTER_NONE;
    }
    if (s_patch == SEQ_PATCH_KS) {
        bool feedback_authored = filter->ks_feedback > 0.0f;
        if (feedback_authored)
            e->feedback = SEQ_CLAMP_F32(filter->ks_feedback, 0.0f, 1.0f);
        e->duty_coefs[COEF_CONST] = KS_PLUCK_DUTY_CENTER + filter->ks_pluck_duty_offset;
    }
    amy_helpers_event_send(e);
}

static void live_push_filter_eg_routing(const seq_filter_t *filter)
{
    sequencer_core_push_eg_depths(LIVE_SYNTH, sequencer_core_patch_voice_osc_or_all(s_patch), filter,
                                  s_params.filter_authored);
    if (sequencer_core_is_wavetable_patch(s_patch)) {
        seq_voice_layout_t layout;
        uint8_t scan_osc_mask = live_voice_layout(&layout) ? layout.audible_osc_mask : VOICE_BASE_OSC_MASK;
        sequencer_core_push_eg_scan(LIVE_SYNTH, scan_osc_mask, filter, s_params.filter_authored);
    }
    if (seq_filter_routes_eg1(filter)) live_push_eg1(&s_params.eg1);
}

static void live_push_filter(const seq_filter_t *filter)
{
    live_push_filter_stage(filter);
    live_push_filter_eg_routing(filter);
}

static void live_push_glide(void)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth         = LIVE_SYNTH;
    e->portamento_ms = s_glide_ms;
    amy_helpers_event_send(e);
}

#if CONFIG_SEQ_LFO_SHARED
static uint8_t s_lfo1_bank_ref = LFO_BANK_NONE;
static uint8_t s_lfo2_bank_ref = LFO_BANK_NONE;

static bool live_lfo_target_map(lfo_target_map_t *out)
{
    seq_voice_layout_t layout;
    if (live_voice_layout(&layout)) {
        *out = (lfo_target_map_t){
            .filter_amp_pan_dist_osc_mask = layout.filter_amp_osc_mask,
            .pitch_osc_mask = layout.audible_osc_mask,
            .scan_osc_mask  = layout.audible_osc_mask,
        };
        return true;
    }
    return lfo_targets_of_patch(s_patch, out);
}

static void live_connect_shared_lfo(uint8_t mod_slot, const seq_lfo_t *lfo_or_null,
                                    uint8_t *bank_ref)
{
    lfo_target_map_t map;
    if (live_lfo_target_map(&map))
        (void)lfo_bank_bind(LIVE_SYNTH, mod_slot, &map, lfo_or_null,
                            sequencer_core_get_bpm(), bank_ref);
    else
        lfo_bank_release_keep_wiring(bank_ref);
}

static void live_connect_lfo1(const seq_lfo_t *lfo_or_null)
{
    live_connect_shared_lfo(VOICE_LFO_SLOT_LFO1, lfo_or_null, &s_lfo1_bank_ref);
}

static void live_connect_lfo2(const seq_lfo_t *lfo)
{
    live_connect_shared_lfo(VOICE_LFO_SLOT_LFO2, lfo, &s_lfo2_bank_ref);
}

static void live_disconnect_lfo2(void)
{
    live_connect_shared_lfo(VOICE_LFO_SLOT_LFO2, NULL, &s_lfo2_bank_ref);
}

static void live_release_lfo2_keep_patch_wiring(void)
{
    lfo_bank_release_keep_wiring(&s_lfo2_bank_ref);
}

bool live_play_lfo1_runs_in_amy(void)     { return s_lfo1_bank_ref != LFO_BANK_NONE; }
bool live_play_lfo2_on_shared_synth(void) { return s_lfo2_bank_ref != LFO_BANK_NONE; }

#else

static void live_connect_lfo1(const seq_lfo_t *lfo_or_null)
{
    seq_voice_layout_t layout;
    if (live_play_lfo1_runs_in_amy() && live_voice_layout(&layout))
        voice_apply_native_lfo(LIVE_SYNTH, lfo_or_null, sequencer_core_get_bpm(),
                               layout.lfo_carrier_osc, layout.audible_osc_mask,
                               layout.filter_amp_osc_mask);
}

static void live_connect_lfo2(const seq_lfo_t *lfo) { (void)lfo; }
static void live_disconnect_lfo2(void) {}
static void live_release_lfo2_keep_patch_wiring(void) {}

bool live_play_lfo1_runs_in_amy(void)
{
    return sequencer_core_has_native_lfo_carrier(s_patch, NULL);
}

bool live_play_lfo2_on_shared_synth(void) { return false; }
#endif

static void live_apply_stored_lfo1(void)
{
    bool lfo_on = s_params.lfo_authored && s_params.lfo.enabled;
    live_connect_lfo1(lfo_on ? &s_params.lfo : NULL);
}

static void live_apply_stored_lfo2(void)
{
    if (s_params.lfo2_authored) live_connect_lfo2(&s_params.lfo2);
    else                        live_release_lfo2_keep_patch_wiring();
}

static void live_push_params_lost_in_configure(void)
{
    bool patch_has_own_envelope = !sequencer_core_is_wave_patch(s_patch);
    if (!patch_has_own_envelope || s_params.eg0_authored) live_push_eg0(&s_params.eg0);
    if (s_params.eg1_authored)   live_push_eg1(&s_params.eg1);
    if (s_params.filter_authored) live_push_filter(&s_params.filter);
    if (s_params.dist_authored)   live_push_dist(&s_params.dist);
    live_apply_stored_lfo1();
    live_apply_stored_lfo2();
    live_push_glide();
}

#define NOTES_PER_WORD   32u
#define NOTE_WORD_COUNT  (MIDI_NOTE_COUNT / NOTES_PER_WORD)

typedef struct { _Atomic uint32_t words[NOTE_WORD_COUNT]; } note_set_t;

static note_set_t    s_held_notes_ble_ui;
static note_set_t    s_pedal_sustained_notes_ble_ui;
static volatile bool s_pedal_down_ble_ui;

static void note_set_add(note_set_t *set, uint8_t note)
{
    atomic_fetch_or(&set->words[note / NOTES_PER_WORD], 1u << (note % NOTES_PER_WORD));
}

static void note_set_remove(note_set_t *set, uint8_t note)
{
    atomic_fetch_and(&set->words[note / NOTES_PER_WORD], ~(1u << (note % NOTES_PER_WORD)));
}

static uint32_t note_set_take_word(note_set_t *set, uint8_t word)
{
    return atomic_exchange(&set->words[word], 0);
}

static void live_send_note(uint8_t note, float velocity)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth     = LIVE_SYNTH;
    e->midi_note = (float)note;
    e->velocity  = velocity * s_params.amp_trim;
    amy_helpers_event_send(e);
}

static void live_release_notes_of_word(uint8_t word, uint32_t notes)
{
    while (notes) {
        uint8_t lowest = (uint8_t)__builtin_ctz(notes);
        notes &= notes - 1u;
        live_send_note((uint8_t)(word * NOTES_PER_WORD + lowest), NOTE_OFF_VELOCITY);
    }
}

static void live_forget_sounding_notes(void)
{
    for (uint8_t word = 0; word < NOTE_WORD_COUNT; word++) {
        s_held_notes_ble_ui.words[word] = 0;
        s_pedal_sustained_notes_ble_ui.words[word] = 0;
    }
}

static void live_rebuild_synth(void)
{
    live_forget_sounding_notes();
    voice_unison_t unison = live_effective_unison();
    sequencer_core_configure_synth_slot(LIVE_SYNTH, s_patch, LIVE_VOICES,
                                        (unison.count > 1u) ? &unison : NULL);
    live_push_params_lost_in_configure();
}

uint8_t live_play_synth_slot(void)
{
    return LIVE_SYNTH;
}

bool live_play_is_ready(void)
{
    return s_ready;
}

void live_play_ensure_ready(void)
{
    if (s_ready) return;
    live_init_params_once();
    live_rebuild_synth();
    s_ready = true;
    ESP_LOGI(TAG, "live slot %u ready (patch %u, %u voices)",
             (unsigned)LIVE_SYNTH, (unsigned)s_patch, (unsigned)LIVE_VOICES);
}

void live_play_note_on(uint8_t channel, uint8_t note, uint8_t velocity)
{
    (void)channel;
    if (!s_ready || note >= MIDI_NOTE_COUNT) return;
    note_set_add(&s_held_notes_ble_ui, note);
    note_set_remove(&s_pedal_sustained_notes_ble_ui, note);
    live_send_note(note, (float)velocity * (1.0f / MIDI_VELOCITY_MAX));
}

void live_play_note_off(uint8_t channel, uint8_t note)
{
    (void)channel;
    if (!s_ready || note >= MIDI_NOTE_COUNT) return;
    note_set_remove(&s_held_notes_ble_ui, note);
    if (s_pedal_down_ble_ui) {
        note_set_add(&s_pedal_sustained_notes_ble_ui, note);
        return;
    }
    live_send_note(note, NOTE_OFF_VELOCITY);
}

void live_play_sustain(bool down)
{
    if (!s_ready) return;
    s_pedal_down_ble_ui = down;
    if (down) return;
    for (uint8_t word = 0; word < NOTE_WORD_COUNT; word++)
        live_release_notes_of_word(word, note_set_take_word(&s_pedal_sustained_notes_ble_ui, word));
}

void live_play_all_notes_off(void)
{
    if (!s_ready) return;
    s_pedal_down_ble_ui = false;
    for (uint8_t word = 0; word < NOTE_WORD_COUNT; word++) {
        uint32_t held      = note_set_take_word(&s_held_notes_ble_ui, word);
        uint32_t sustained = note_set_take_word(&s_pedal_sustained_notes_ble_ui, word);
        live_release_notes_of_word(word, held | sustained);
    }
}

uint16_t live_play_get_patch(void)
{
    return s_patch;
}

void live_play_set_patch(uint16_t patch)
{
    patch = SEQ_CLAMP_U16(patch, 0, SEQ_PATCH_MAX);
    if (s_patch == patch) return;
    s_patch = patch;
    if (s_ready) live_rebuild_synth();
}

void live_play_fm_voice_changed(fm_push_scope_t fm_push_scope)
{
#if CONFIG_SYNTH_CUSTOM_FM
    if (s_ready && s_patch == SEQ_PATCH_FM_CUSTOM)
        fm_voice_push(LIVE_SYNTH, &fm_custom_voice, fm_push_scope);
#else
    (void)fm_push_scope;
#endif
}

void live_play_get_unison(voice_unison_t *out)
{
    if (!out) return;
    *out = (s_unison.count == VOICE_UNISON_COUNT_UNSET) ? voice_unison_defaults() : s_unison;
}

uint8_t live_play_unison_max(void)
{
    return sequencer_core_unison_max_for(s_patch, LIVE_VOICES, live_unison_stereo());
}

void live_play_set_unison(const voice_unison_t *unison)
{
    if (!unison) return;
    uint8_t old_copies = live_effective_unison_copies();
    bool    old_stereo = live_unison_stereo();
    s_unison = voice_unison_clamped(unison, 1u);
    if (!s_ready) return;

    uint8_t copies = live_effective_unison_copies();
    bool    stereo = s_unison.stereo != 0u;
    if (voice_unison_osc_layout_differs(old_copies, old_stereo, copies, stereo)) {
        live_rebuild_synth();
    } else if (copies > 1u) {
        const float base_amp = 1.0f;
        voice_unison_t effective = live_effective_unison();
        voice_push_unison_in_place(LIVE_SYNTH, s_patch, &effective, base_amp);
    }
}

bool live_play_get_wave_group_selected(void)
{
    return s_wave_group_selected;
}

void live_play_set_wave_group_selected(bool wave)
{
    if (wave == s_wave_group_selected) return;
    uint16_t patch_to_restore;
    if (wave) {
        s_last_non_wave_patch = s_patch;
        patch_to_restore = s_last_wave_patch;
    } else {
        s_last_wave_patch = s_patch;
        patch_to_restore = s_last_non_wave_patch;
    }
    s_wave_group_selected = wave;
    live_play_set_patch(patch_to_restore);
}

uint16_t live_play_get_glide_ms(void)
{
    return s_glide_ms;
}

void live_play_set_glide_ms(uint16_t ms)
{
    ms = SEQ_CLAMP_U16(ms, 0, LIVE_PLAY_GLIDE_MAX_MS);
    if (s_glide_ms == ms) return;
    s_glide_ms = ms;
    if (s_ready) live_push_glide();
}

void live_play_refresh_lfo_freq(void)
{
#if !CONFIG_SEQ_LFO_SHARED
    if (!s_ready || !s_params.lfo_authored || !s_params.lfo.enabled) return;
    live_apply_stored_lfo1();
#endif
}

void live_play_refresh_key_track(void)
{
    const seq_filter_t *filter = &s_params.filter;
    if (s_ready && s_params.filter_authored && filter->enabled && filter->key_track != 0.0f)
        live_push_filter(filter);
}

static struct {
    bool    running;
    float   phase;
    float   held_random;
    uint8_t driven_targets;
} s_software_lfo;

static void live_software_lfo_advance(const seq_lfo_t *lfo)
{
    float phase = s_software_lfo.phase +
                  lfo_rate_to_software_hz(lfo->rate, sequencer_core_get_bpm()) * SERVICE_PERIOD_S;
    if (phase >= 1.0f) {
        phase -= 1.0f;
        if (lfo->wave == LFO_WAVE_RANDOM) s_software_lfo.held_random = lfo_random_bipolar();
    }
    s_software_lfo.phase = phase;
}

static float live_software_lfo_value(lfo_wave_t wave)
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

static void live_software_lfo_push(const seq_lfo_t *lfo, float lfo_value)
{
    const seq_filter_t *filter = &s_params.filter;
    float depth = (float)lfo->depth / 100.0f;

    amy_event *e = amy_helpers_event_begin();
    e->synth = LIVE_SYNTH;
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

    if (LFO_HAS_TARGET(lfo, LFO_TARGET_AMP)) {
        float dip = 0.5f - 0.5f * lfo_value;
        synth_level_set_software_lfo(LIVE_SYNTH, 1.0f - depth * dip);
    }

    if (lfo->targets & LFO_TARGETS_DIST)
        voice_push_software_lfo_to_dist(LIVE_SYNTH, &s_params.dist, lfo, lfo_value);

    if (LFO_HAS_TARGET(lfo, LFO_TARGET_PITCH)) {
        amy_event *pitch_event = amy_helpers_event_begin();
        pitch_event->synth = LIVE_SYNTH;
        pitch_event->osc   = VOICE_BASE_OSC;
        pitch_event->freq_coefs[COEF_CONST] =
            ZERO_LOGFREQ_IN_HZ * octaves_to_ratio(depth * VOICE_LFO_DEPTH_PITCH_OCT * lfo_value);
        amy_helpers_event_send(pitch_event);
    }
}

static void live_software_lfo_stop(void)
{
    uint8_t driven = s_software_lfo.driven_targets;
    s_software_lfo.running = false;

    if (driven & LFO_TARGET_BIT(LFO_TARGET_FILTER)) live_push_filter(&s_params.filter);

    for (int target = 0; target < LFO_TARGET_COUNT; target++) {
        uint8_t target_bit = LFO_TARGET_BIT(target);
        bool rests_at_stored_value = target == LFO_TARGET_FILTER ||
                                     (target_bit & LFO_TARGETS_DIST);
        if ((driven & target_bit) && !rests_at_stored_value)
            lfo_push_target_neutral(LIVE_SYNTH, (lfo_target_t)target);
    }

    if (driven & LFO_TARGETS_DIST) voice_apply_dist_base_osc(LIVE_SYNTH, &s_params.dist);
}

void live_play_software_lfo_service(void)
{
    const seq_lfo_t *lfo = &s_params.lfo;
    bool needed = s_ready && s_params.lfo_authored && lfo->enabled && lfo->targets != 0 &&
                  !live_play_lfo1_runs_in_amy();
    if (!needed) {
        if (s_software_lfo.running) live_software_lfo_stop();
        return;
    }

    if (!s_software_lfo.running) {
        s_software_lfo.running = true;
        s_software_lfo.phase   = 0.0f;
    }
    s_software_lfo.driven_targets = lfo->targets;
    live_software_lfo_advance(lfo);
    live_software_lfo_push(lfo, live_software_lfo_value(lfo->wave));
}

static void live_clamp_envelope(seq_env_t *env)
{
    env->attack_ms  = SEQ_CLAMP_U32(env->attack_ms,
                                    VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    env->release_ms = SEQ_CLAMP_U32(env->release_ms,
                                    VOICE_ENV_RELEASE_MIN_MS, VOICE_ENV_TIME_MAX_MS);
}

void live_play_get_eg0(seq_env_t *out)
{
    if (out) *out = live_params()->eg0;
}

void live_play_set_eg0(const seq_env_t *env)
{
    if (!env) return;
    voice_params_t *params = live_params();
    params->eg0 = *env;
    live_clamp_envelope(&params->eg0);
    params->eg0_authored = true;
    if (s_ready) live_push_eg0(&params->eg0);
}

void live_play_preview_eg0(const seq_env_t *env)
{
    if (env && s_ready) live_push_eg0(env);
}

void live_play_get_eg1(seq_env_t *out)
{
    if (out) *out = live_params()->eg1;
}

void live_play_set_eg1(const seq_env_t *env)
{
    if (!env) return;
    voice_params_t *params = live_params();
    params->eg1 = *env;
    live_clamp_envelope(&params->eg1);
    params->eg1_authored = true;
    if (s_ready) live_push_eg1(&params->eg1);
}

void live_play_preview_eg1(const seq_env_t *env)
{
    if (env && s_ready) live_push_eg1(env);
}

void live_play_get_filter(seq_filter_t *out)
{
    if (out) *out = live_params()->filter;
}

void live_play_set_filter(const seq_filter_t *filter)
{
    if (!filter) return;
    voice_params_t *params = live_params();
    params->filter = *filter;
    params->filter_authored = true;
    if (s_ready) live_push_filter(&params->filter);
}

void live_play_preview_filter(const seq_filter_t *filter)
{
    if (filter && s_ready) live_push_filter(filter);
}

void live_play_get_dist(seq_dist_t *out)
{
    if (out) *out = live_params()->dist;
}

void live_play_set_dist(const seq_dist_t *dist)
{
    if (!dist) return;
    voice_params_t *params = live_params();
    params->dist = *dist;
    voice_dist_clamp(&params->dist);
    params->dist_authored = true;
    if (s_ready) live_push_dist(&params->dist);
}

void live_play_preview_dist(const seq_dist_t *dist)
{
    if (dist && s_ready) live_push_dist(dist);
}

void live_play_reapply_dist(void)
{
    const voice_params_t *params = live_params();
    if (params->dist_authored && s_ready) live_push_dist(&params->dist);
}

static bool live_drop_lfo2_targets_taken_by_lfo1(voice_params_t *params)
{
    uint8_t taken = params->lfo2.targets & params->lfo.targets;
    params->lfo2.targets &= (uint8_t)~taken;
    return taken != 0;
}

void live_play_get_lfo(seq_lfo_t *out)
{
    if (out) *out = live_params()->lfo;
}

void live_play_set_lfo(const seq_lfo_t *lfo)
{
    if (!lfo) return;
    voice_params_t *params = live_params();
    params->lfo = *lfo;
    params->lfo_authored = true;
    bool lfo2_lost_targets = live_drop_lfo2_targets_taken_by_lfo1(params);
    if (!s_ready) return;
    if (lfo2_lost_targets) live_apply_stored_lfo2();
    live_apply_stored_lfo1();
}

bool live_play_get_lfo2(seq_lfo_t *out)
{
    const voice_params_t *params = live_params();
    if (out) *out = params->lfo2;
    return params->lfo2_authored;
}

void live_play_set_lfo2(const seq_lfo_t *lfo, bool authored)
{
    if (!lfo) return;
    voice_params_t *params = live_params();
    bool gives_up_mod_slot = params->lfo2_authored && !authored;
    params->lfo2 = *lfo;
    (void)live_drop_lfo2_targets_taken_by_lfo1(params);
    params->lfo2_authored = authored;
    if (!s_ready) return;

    bool only_a_rebuild_restores_patch_lfo =
        gives_up_mod_slot && lfo_targets_patch_has_own_lfo(s_patch);
    if (only_a_rebuild_restores_patch_lfo) {
        live_rebuild_synth();
        return;
    }
    if (gives_up_mod_slot) live_disconnect_lfo2();
    live_apply_stored_lfo2();
}

float live_play_get_amp_trim(void)
{
    return live_params()->amp_trim;
}

void live_play_set_amp_trim(float amp_scale)
{
    live_params()->amp_trim = SEQ_CLAMP_F32(amp_scale, 0.0f, 1.0f);
}

void live_play_export(live_play_params_t *out)
{
    if (!out) return;
    out->patch               = s_patch;
    out->wave_group_selected = s_wave_group_selected;
    out->last_wave_patch     = s_last_wave_patch;
    out->last_non_wave_patch = s_last_non_wave_patch;
    out->glide_ms            = s_glide_ms;
    out->unison              = s_unison;
    out->vp                  = *live_params();
}

static uint16_t playable_patch_or_fallback(uint16_t patch)
{
    bool playable = patch <= SEQ_PATCH_MAX && !sequencer_core_patch_unavailable(patch);
    return playable ? patch : PATCH_FALLBACK;
}

void live_play_import(const live_play_params_t *in)
{
    if (!in) return;
    s_patch               = playable_patch_or_fallback(in->patch);
    s_wave_group_selected = in->wave_group_selected;
    s_last_wave_patch     = playable_patch_or_fallback(in->last_wave_patch);
    s_last_non_wave_patch = playable_patch_or_fallback(in->last_non_wave_patch);
    s_glide_ms            = SEQ_CLAMP_U16(in->glide_ms, 0, LIVE_PLAY_GLIDE_MAX_MS);
    s_unison              = voice_unison_clamped(&in->unison, VOICE_UNISON_COUNT_UNSET);
    s_params              = in->vp;
    voice_params_clamp(&s_params);
    s_params_initialized = true;
    if (s_ready) live_rebuild_synth();
}

#endif
