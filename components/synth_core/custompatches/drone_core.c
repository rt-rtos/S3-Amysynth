#include "custompatches/drone_core.h"
#include "custompatches/drone_common.h"
#include "sequencer_core.h"
#include "seq_clamp.h"
#include "chord_types.h"
#include "lfo_targets.h"
#include "lfo_bank.h"
#include "synth_slots.h"
#include "synth_ui.h"
#include "custompatches/bass_presets.h"
#include "custompatches/fm_voice.h"
#include "custompatches/additive_voice.h"
#include "amy.h"
#include "amy_helpers.h"
#include "voice_config.h"
#include "sdkconfig.h"
#include "esp_log.h"

#include <math.h>
#include <string.h>

static const char *TAG = "drone_core";

#define SEMITONES_PER_OCTAVE       12
#define QUARTER_OCTAVES_PER_OCTAVE 4
#define ROOT_DEFAULT_A2            45

#define OSC_MASK_BITS 16u

#define SUB_PATCH  SEQ_PATCH_SINE
#define SUB_VOICES 1

#define KNOB_CHANGE_MIN                     0.001f
#define DUCK_RANGE_DB                       40.0f
#define SILENT_LEVEL_THAT_KEEPS_OSC_RUNNING 1e-6f

#define SERVICE_PERIOD_US (SYNTH_UI_FRAME_MS * 1000u)
#define GATE_LOOKAHEAD_US (2u * SERVICE_PERIOD_US)
#define SEND_NOW          0u

#define CUTOFF_DIP_AUDIBLE_MIN            0.0001f
#define CUTOFF_DIP_RECOVERY_RATE_PER_STEP 4.0f
#define CUTOFF_DIP_MIN_HZ                 100.0f
#define CUTOFF_CHANGE_MIN_HZ              1.0f
#define CUTOFF_NONE_SENT                  (-1.0f)

#define PATTERN_STEPS 8
#define PATTERN_MASK(s0, s1, s2, s3, s4, s5, s6, s7)                      \
    ((s0) << 0 | (s1) << 1 | (s2) << 2 | (s3) << 3 | (s4) << 4 | (s5) << 5 \
     | (s6) << 6 | (s7) << 7)

static const uint8_t s_pattern_mask[DRONE_PAT_COUNT] = {
    [DRONE_PAT_FULL]    = PATTERN_MASK(1, 1, 1, 1, 1, 1, 1, 1),
    [DRONE_PAT_FOUR]    = PATTERN_MASK(1, 0, 1, 0, 1, 0, 1, 0),
    [DRONE_PAT_OFFBEAT] = PATTERN_MASK(0, 1, 0, 1, 0, 1, 0, 1),
    [DRONE_PAT_GALLOP]  = PATTERN_MASK(1, 1, 0, 1, 1, 0, 1, 0),
    [DRONE_PAT_DUB]     = PATTERN_MASK(1, 0, 0, 0, 1, 0, 1, 0),
};

static const char *const s_pattern_names[DRONE_PAT_COUNT] = {
    [DRONE_PAT_FULL]    = "FULL",
    [DRONE_PAT_FOUR]    = "FOUR",
    [DRONE_PAT_OFFBEAT] = "OFFBT",
    [DRONE_PAT_GALLOP]  = "GALOP",
    [DRONE_PAT_DUB]     = "DUB",
};

static const char *const s_follow_names[DRONE_FOLLOW_COUNT] = {
    [DRONE_FOLLOW_OFF]   = "OFF",
    [DRONE_FOLLOW_ROOT]  = "ROOT",
    [DRONE_FOLLOW_CHORD] = "CHORD",
};

typedef struct {
    bool            enabled;
    bool            silenced_by_solo;
    bool            silenced_by_stop;
    bool            silenced_by_preroll;

    chord_type_t    chord;
    uint8_t         root_note;
    drone_follow_t  follow;
    bool            sub_enabled;
    int8_t          sub_interval;
    drone_notes_t   notes_ui_task_only;

    uint16_t        patch;
    voice_unison_t  unison;
    voice_params_t  vp;
    uint8_t         built_voices;
    uint16_t        level_osc_mask;

    float           amp_peak;
    float           duck_depth;

    bool            stutter;
    bool            stutter_changed;
    note_div_t      rate;
    drone_pattern_t pattern;
    float           gate_fraction;
    uint8_t         swing_pct;
    bool            gate_running;
    float           last_sent_level;
    uint32_t        gate_sent_until_tick;
    uint32_t        gate_sent_until_ms_at_send_tempo;

    float           cutoff_dip_depth;
    float           filter_cutoff_hz_or_0;
    float           last_sent_cutoff_hz;
} drone_state_t;

static drone_state_t s_drone;

static volatile bool s_revoice_requested = false;
static volatile bool s_rebuild_requested = false;

static inline void drone_request_revoice(void) { s_revoice_requested = true; }
static inline void drone_request_rebuild(void) { s_rebuild_requested = true; }

static inline void drone_request_silence(void)             { drone_request_revoice(); }
static inline void drone_request_sound_at_open_level(void) { drone_request_rebuild(); }

static float drone_open_level(void)
{
    return SEQ_CLAMP_F32(s_drone.amp_peak * s_drone.vp.amp_trim, 0.0f, 1.0f);
}

static float drone_ducked_level(void)
{
    float duck_db = s_drone.duck_depth * DUCK_RANGE_DB;
    return drone_open_level() * powf(10.0f, -duck_db / 20.0f);
}

static float level_that_keeps_osc_running(float level)
{
    return (level < SILENT_LEVEL_THAT_KEEPS_OSC_RUNNING) ? SILENT_LEVEL_THAT_KEEPS_OSC_RUNNING
                                                         : level;
}

static uint16_t level_osc_mask_of_patch(uint16_t patch)
{
    uint8_t wave_osc_mask;
    if (sequencer_core_has_voice_layout(patch, &wave_osc_mask)) return wave_osc_mask;
    lfo_target_map_t map;
    return lfo_targets_of_patch(patch, &map) ? map.filter_amp_pan_dist_osc_mask : 0u;
}

static uint8_t drone_effective_unison_copies(void)
{
    return sequencer_core_unison_copies_for(s_drone.patch,
                                            s_drone.unison.bypass ? 1u : s_drone.unison.count,
                                            s_drone.built_voices, s_drone.unison.stereo != 0u);
}

static voice_unison_t drone_effective_unison(void)
{
    voice_unison_t unison = s_drone.unison;
    unison.count = drone_effective_unison_copies();
    return unison;
}

static bool drone_voice_layout(seq_voice_layout_t *out)
{
    return sequencer_core_voice_layout(s_drone.patch, drone_effective_unison_copies(),
                                       s_drone.unison.stereo != 0u, out);
}

static uint8_t drone_unison_osc_mask(void)
{
    seq_voice_layout_t layout;
    return drone_voice_layout(&layout) ? layout.unison_head_osc_mask : 0u;
}

static uint16_t drone_find_level_osc_mask(void)
{
    uint8_t unison_osc_mask = drone_unison_osc_mask();
    if (unison_osc_mask) return unison_osc_mask;
    uint16_t patch_osc_mask = level_osc_mask_of_patch(s_drone.patch);
    return patch_osc_mask ? patch_osc_mask : VOICE_BASE_OSC_MASK;
}

static inline bool mask_has_osc(uint16_t mask, uint8_t osc)
{
    return (mask & (1u << osc)) != 0u;
}

static void push_osc_level(uint8_t synth, uint8_t osc, float level, uint32_t amy_ms)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth                 = synth;
    e->osc                   = osc;
    e->amp_coefs[COEF_CONST] = level_that_keeps_osc_running(level);
    if (amy_ms != SEND_NOW) e->time = amy_ms;
    amy_helpers_event_send(e);
}

static void drone_push_level(float level, uint32_t amy_ms)
{
    voice_unison_t unison = drone_effective_unison();
    for (uint8_t osc = 0; osc < OSC_MASK_BITS; osc++) {
        if (!mask_has_osc(s_drone.level_osc_mask, osc)) continue;
        float osc_share = level * bass_preset_osc_level(s_drone.patch, osc);
        osc_share *= voice_unison_osc_level(&unison, osc, unison.count);
        push_osc_level(DRONE_SYNTH_MAIN, osc, osc_share, amy_ms);
    }
    if (s_drone.sub_enabled) push_osc_level(DRONE_SYNTH_SUB, VOICE_BASE_OSC, level, amy_ms);
    s_drone.last_sent_level = level;
}

static void undo_wave_build_velocity_sensitivity(uint8_t synth, uint16_t osc_mask)
{
    for (uint8_t osc = 0; osc < OSC_MASK_BITS; osc++) {
        if (!mask_has_osc(osc_mask, osc)) continue;
        amy_event *e = amy_helpers_event_begin();
        e->synth               = synth;
        e->osc                 = osc;
        e->amp_coefs[COEF_VEL] = 0.0f;
        amy_helpers_event_send(e);
    }
}

static void drone_push_filter_stage(uint8_t osc, const seq_filter_t *filter, float cutoff_hz)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth = DRONE_SYNTH_MAIN;
    e->osc   = osc;
    if (filter->enabled) {
        e->filter_type = filter->filter_type;
        e->filter_freq_coefs[COEF_CONST] = cutoff_hz;
        e->resonance = filter->resonance;
    } else {
        e->filter_type = FILTER_NONE;
    }
    amy_helpers_event_send(e);
}

static void drone_push_filter(const seq_filter_t *filter)
{
    float cutoff_hz = sequencer_core_filter_hz_at_zero_note(filter);
    bool  authored  = s_drone.vp.filter_authored;
    for (uint8_t osc = 0; osc < OSC_MASK_BITS; osc++) {
        if (!mask_has_osc(s_drone.level_osc_mask, osc)) continue;
        drone_push_filter_stage(osc, filter, cutoff_hz);
        sequencer_core_push_eg_depths(DRONE_SYNTH_MAIN, (int)osc, filter, authored);
        if (seq_filter_routes_eg1(filter))
            sequencer_core_push_eg1(DRONE_SYNTH_MAIN, osc, &s_drone.vp.eg1);
    }
    if (sequencer_core_is_wavetable_patch(s_drone.patch))
        sequencer_core_push_eg_scan(DRONE_SYNTH_MAIN, (uint8_t)s_drone.level_osc_mask, filter,
                                    authored);
    s_drone.filter_cutoff_hz_or_0 = filter->enabled ? cutoff_hz : 0.0f;
    s_drone.last_sent_cutoff_hz   = s_drone.filter_cutoff_hz_or_0;
}

static void drone_push_cutoff(float cutoff_hz)
{
    for (uint8_t osc = 0; osc < OSC_MASK_BITS; osc++) {
        if (!mask_has_osc(s_drone.level_osc_mask, osc)) continue;
        amy_event *e = amy_helpers_event_begin();
        e->synth = DRONE_SYNTH_MAIN;
        e->osc   = osc;
        e->filter_freq_coefs[COEF_CONST] = cutoff_hz;
        amy_helpers_event_send(e);
    }
    s_drone.last_sent_cutoff_hz = cutoff_hz;
}

static void drone_push_main_eg0(const seq_env_t *env)
{
    sequencer_core_push_eg0_osc(DRONE_SYNTH_MAIN,
                                sequencer_core_patch_voice_osc_or_all(s_drone.patch), env);
}

static void drone_push_sub_eg0(const seq_env_t *env)
{
    sequencer_core_push_eg0(DRONE_SYNTH_SUB, env);
}

static void drone_push_eg0(const seq_env_t *env)
{
    drone_push_main_eg0(env);
    if (s_drone.sub_enabled) drone_push_sub_eg0(env);
}

static void drone_push_base_osc_eg1(const seq_env_t *env)
{
    sequencer_core_push_eg1(DRONE_SYNTH_MAIN, VOICE_BASE_OSC, env);
}

static void drone_push_dist(const seq_dist_t *dist)
{
    uint8_t unison_osc_mask = drone_unison_osc_mask();
    if (!unison_osc_mask) {
        voice_apply_dist_base_osc(DRONE_SYNTH_MAIN, dist);
        return;
    }
    for (uint8_t osc = 0; osc < OSC_MASK_BITS; osc++) {
        if (mask_has_osc(unison_osc_mask, osc)) voice_apply_dist_osc(DRONE_SYNTH_MAIN, osc, dist);
    }
}

#if CONFIG_SEQ_LFO_SHARED
static uint8_t s_lfo1_bank_ref = LFO_BANK_NONE;
static uint8_t s_lfo2_bank_ref = LFO_BANK_NONE;

static bool drone_lfo_target_map(lfo_target_map_t *out)
{
    seq_voice_layout_t layout;
    if (drone_voice_layout(&layout)) {
        *out = (lfo_target_map_t){
            .filter_amp_pan_dist_osc_mask = layout.filter_amp_osc_mask,
            .pitch_osc_mask = layout.audible_osc_mask,
            .scan_osc_mask  = layout.audible_osc_mask,
        };
        return true;
    }
    return lfo_targets_of_patch(s_drone.patch, out);
}

static void drone_connect_shared_lfo(uint8_t mod_slot, const seq_lfo_t *lfo_or_null,
                                     uint8_t *bank_ref)
{
    lfo_target_map_t map;
    if (drone_lfo_target_map(&map))
        (void)lfo_bank_bind(DRONE_SYNTH_MAIN, mod_slot, &map, lfo_or_null,
                            sequencer_core_get_bpm(), bank_ref);
    else
        lfo_bank_release_keep_wiring(bank_ref);
}

static void drone_connect_lfo1(const seq_lfo_t *lfo)
{
    drone_connect_shared_lfo(VOICE_LFO_SLOT_LFO1, lfo, &s_lfo1_bank_ref);
}

static void drone_connect_lfo2(const seq_lfo_t *lfo)
{
    drone_connect_shared_lfo(VOICE_LFO_SLOT_LFO2, lfo, &s_lfo2_bank_ref);
}

static void drone_release_lfo2_keep_patch_wiring(void)
{
    lfo_bank_release_keep_wiring(&s_lfo2_bank_ref);
}

bool drone_lfo1_on_shared_synth(void) { return s_lfo1_bank_ref != LFO_BANK_NONE; }
bool drone_lfo2_on_shared_synth(void) { return s_lfo2_bank_ref != LFO_BANK_NONE; }

#else

static void drone_connect_lfo1(const seq_lfo_t *lfo)
{
    seq_voice_layout_t layout;
    if (sequencer_core_has_native_lfo_carrier(s_drone.patch, NULL) && drone_voice_layout(&layout))
        voice_apply_native_lfo(DRONE_SYNTH_MAIN, lfo, sequencer_core_get_bpm(),
                               layout.lfo_carrier_osc, layout.audible_osc_mask,
                               layout.filter_amp_osc_mask);
}

static void drone_connect_lfo2(const seq_lfo_t *lfo) { (void)lfo; }
static void drone_release_lfo2_keep_patch_wiring(void) {}

bool drone_lfo1_on_shared_synth(void) { return false; }
bool drone_lfo2_on_shared_synth(void) { return false; }
#endif

static void drone_disconnect_lfo1(void) { drone_connect_lfo1(NULL); }
static void drone_disconnect_lfo2(void) { drone_connect_lfo2(NULL); }

static bool drone_lfo1_on(void)
{
    return s_drone.vp.lfo_authored && s_drone.vp.lfo.enabled;
}

static void drone_apply_stored_lfo1(void)
{
    if (drone_lfo1_on()) drone_connect_lfo1(&s_drone.vp.lfo);
    else                 drone_disconnect_lfo1();
}

static void drone_apply_stored_lfo2(void)
{
    if (s_drone.vp.lfo2_authored) drone_connect_lfo2(&s_drone.vp.lfo2);
    else                          drone_release_lfo2_keep_patch_wiring();
}

static void drone_build_main_synth(void)
{
    s_drone.built_voices   = drone_voice_count_for_patch(s_drone.patch);
    s_drone.level_osc_mask = drone_find_level_osc_mask();
    voice_unison_t unison = drone_effective_unison();
    sequencer_core_configure_synth_slot(DRONE_SYNTH_MAIN, s_drone.patch, s_drone.built_voices,
                                        (unison.count > 1u) ? &unison : NULL);

    if (s_drone.vp.eg0_authored)  drone_push_main_eg0(&s_drone.vp.eg0);
    if (s_drone.vp.eg1_authored) drone_push_base_osc_eg1(&s_drone.vp.eg1);
    s_drone.filter_cutoff_hz_or_0 = 0.0f;
    if (s_drone.vp.filter_authored) drone_push_filter(&s_drone.vp.filter);
    drone_reapply_dist();
    drone_apply_stored_lfo1();
    drone_apply_stored_lfo2();
}

static void drone_build_sub_synth(void)
{
    sequencer_core_configure_synth_slot(DRONE_SYNTH_SUB, SUB_PATCH, SUB_VOICES, NULL);
    if (s_drone.vp.eg0_authored) drone_push_sub_eg0(&s_drone.vp.eg0);
}

static void drone_rebuild_synths(void)
{
    drone_build_main_synth();
    if (s_drone.sub_enabled) drone_build_sub_synth();

    if (sequencer_core_is_wave_patch(s_drone.patch))
        undo_wave_build_velocity_sensitivity(DRONE_SYNTH_MAIN, s_drone.level_osc_mask);
    if (s_drone.sub_enabled) undo_wave_build_velocity_sensitivity(DRONE_SYNTH_SUB, VOICE_BASE_OSC_MASK);
    drone_push_level(drone_open_level(), SEND_NOW);
}

static bool drone_audible(void)
{
    return s_drone.enabled && !s_drone.silenced_by_solo && !s_drone.silenced_by_stop
        && !s_drone.silenced_by_preroll;
}

static uint8_t drone_root_nearest_to_own(uint8_t pitch_class)
{
    int own_root        = s_drone.root_note;
    int own_pitch_class = own_root % SEMITONES_PER_OCTAVE;
    int semitones_up    = (pitch_class - own_pitch_class + SEMITONES_PER_OCTAVE)
                          % SEMITONES_PER_OCTAVE;
    int root = own_root + semitones_up;
    if (semitones_up >= SEMITONES_PER_OCTAVE / 2) root -= SEMITONES_PER_OCTAVE;
    if (root < DRONE_ROOT_MIN) root += SEMITONES_PER_OCTAVE;
    if (root > DRONE_ROOT_MAX) root -= SEMITONES_PER_OCTAVE;
    return (uint8_t)root;
}

static void drone_root_and_chord_after_follow(uint8_t *root, chord_type_t *chord)
{
    *root  = s_drone.root_note;
    *chord = s_drone.chord;
    if (s_drone.follow == DRONE_FOLLOW_OFF) return;

    uint8_t      progression_pitch_class;
    chord_type_t progression_chord;
    if (!sequencer_core_progression_applied_chord(&progression_pitch_class, &progression_chord,
                                                  NULL)) return;
    *root = drone_root_nearest_to_own(progression_pitch_class);
    if (s_drone.follow == DRONE_FOLLOW_CHORD) *chord = progression_chord;
}

static void drone_revoice_ui_task_only(uint32_t land_ms)
{
    drone_voicing_t voicing = {
        .audible         = drone_audible(),
        .max_chord_notes = s_drone.built_voices,
        .sub_enabled     = s_drone.sub_enabled,
        .sub_interval    = s_drone.sub_interval,
    };
    if (voicing.audible) drone_root_and_chord_after_follow(&voicing.root, &voicing.chord);
    drone_notes_change_to(&s_drone.notes_ui_task_only, &voicing, land_ms);
}

static bool pattern_opens_step(uint32_t step)
{
    return (s_pattern_mask[s_drone.pattern] >> (step % PATTERN_STEPS)) & 1u;
}

static uint32_t swing_delay_ticks(uint32_t step, uint32_t step_ticks)
{
    bool swung = (step & 1u) != 0u;
    return swung ? (uint32_t)((float)step_ticks * (float)s_drone.swing_pct / 100.0f) : 0u;
}

static uint32_t gate_open_tick(uint32_t step, uint32_t step_ticks)
{
    return step * step_ticks + swing_delay_ticks(step, step_ticks);
}

static uint32_t gate_close_tick(uint32_t step, uint32_t step_ticks)
{
    uint32_t next_step  = step + 1u;
    uint32_t next_edge  = pattern_opens_step(next_step) ? gate_open_tick(next_step, step_ticks)
                                                        : next_step * step_ticks;
    uint32_t open_ticks = (uint32_t)(s_drone.gate_fraction * (float)step_ticks);
    uint32_t close_tick = gate_open_tick(step, step_ticks) + ((open_ticks > 0u) ? open_ticks : 1u);
    return (close_tick < next_edge) ? close_tick : next_edge - 1u;
}

typedef struct {
    uint32_t start_tick;
    uint32_t end_tick;
} tick_window_t;

static inline bool tick_before(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) < 0;
}

static void push_level_if_in_window(const tick_window_t *window, float level, uint32_t tick)
{
    if (tick_before(tick, window->start_tick) || !tick_before(tick, window->end_tick)) return;
    drone_push_level(level, sequencer_core_tick_to_amy_ms(tick));
}

static uint32_t gate_lookahead_ticks(void)
{
    uint32_t us_per_tick = amy_global.us_per_tick;
    return (us_per_tick > 0u) ? GATE_LOOKAHEAD_US / us_per_tick : 0u;
}

static void drone_send_upcoming_gate_edges(void)
{
    uint32_t now       = sequencer_ticks();
    uint32_t lookahead = gate_lookahead_ticks();

    uint32_t oldest_resendable_tick = now - lookahead;
    if (tick_before(s_drone.gate_sent_until_tick, oldest_resendable_tick))
        s_drone.gate_sent_until_tick = oldest_resendable_tick;
    tick_window_t window = { .start_tick = s_drone.gate_sent_until_tick,
                             .end_tick   = now + lookahead };
    if (!tick_before(window.start_tick, window.end_tick)) return;

    uint32_t step_ticks = note_div_ticks(s_drone.rate);
    if (step_ticks == 0u) return;
    float open_level   = drone_open_level();
    float ducked_level = drone_ducked_level();

    uint32_t step_at_start = window.start_tick / step_ticks;
    uint32_t first_step_with_edges_left = step_at_start > 0u ? step_at_start - 1u : 0u;
    for (uint32_t step = first_step_with_edges_left;
         tick_before(step * step_ticks, window.end_tick); step++) {
        if (pattern_opens_step(step)) {
            push_level_if_in_window(&window, open_level, gate_open_tick(step, step_ticks));
            push_level_if_in_window(&window, ducked_level, gate_close_tick(step, step_ticks));
        } else {
            push_level_if_in_window(&window, ducked_level, step * step_ticks);
        }
    }
    s_drone.gate_sent_until_tick             = window.end_tick;
    s_drone.gate_sent_until_ms_at_send_tempo = sequencer_core_tick_to_amy_ms(window.end_tick);
}

static float cutoff_hz_with_dip(uint32_t step, float step_phase)
{
    float cutoff_hz = s_drone.filter_cutoff_hz_or_0;
    if (!pattern_opens_step(step) || s_drone.cutoff_dip_depth <= CUTOFF_DIP_AUDIBLE_MIN)
        return cutoff_hz;
    float dip_remaining = expf(-CUTOFF_DIP_RECOVERY_RATE_PER_STEP * step_phase);
    cutoff_hz *= 1.0f - s_drone.cutoff_dip_depth * dip_remaining;
    return (cutoff_hz < CUTOFF_DIP_MIN_HZ) ? CUTOFF_DIP_MIN_HZ : cutoff_hz;
}

static void drone_service_cutoff_dip(void)
{
    if (!s_drone.enabled || !s_drone.stutter) return;
    if (s_drone.filter_cutoff_hz_or_0 <= 0.0f) return;

    uint32_t now           = sequencer_ticks();
    uint32_t step_ticks    = note_div_ticks(s_drone.rate);
    uint32_t pattern_ticks = step_ticks * PATTERN_STEPS;

    uint32_t unswung_step   = now % pattern_ticks / step_ticks;
    uint32_t swing_delay    = swing_delay_ticks(unswung_step, step_ticks);
    uint32_t swung_position = (now + pattern_ticks - swing_delay) % pattern_ticks;
    uint32_t step           = swung_position / step_ticks;
    float    step_phase     = (float)(swung_position % step_ticks) / (float)step_ticks;

    float cutoff_hz = cutoff_hz_with_dip(step, step_phase);
    if (fabsf(cutoff_hz - s_drone.last_sent_cutoff_hz) > CUTOFF_CHANGE_MIN_HZ)
        drone_push_cutoff(cutoff_hz);
}

static void drone_set_silenced(bool *silenced_by_reason, bool silenced)
{
    if (*silenced_by_reason == silenced) return;
    *silenced_by_reason = silenced;
    if (!s_drone.enabled) return;
    if (silenced) drone_request_silence();
    else          drone_request_sound_at_open_level();
}

static bool drone_gate_edges_pending(void)
{
    return !AMY_TIME_GEQ(amy_sysclock(), s_drone.gate_sent_until_ms_at_send_tempo);
}

static void drone_rebuild_and_revoice(void)
{
    s_rebuild_requested = false;
    s_revoice_requested = false;
    uint32_t now_ms = amy_sysclock();
    drone_notes_release_all(&s_drone.notes_ui_task_only, now_ms);
    drone_rebuild_synths();
    drone_revoice_ui_task_only(now_ms);
    s_drone.gate_sent_until_tick = sequencer_ticks();
}

static void drone_hold_open_level_after_last_edge(void)
{
    uint32_t last_edge_ms = s_drone.gate_sent_until_ms_at_send_tempo;
    bool     edge_pending = AMY_TIME_GEQ(last_edge_ms, amy_sysclock());
    drone_push_level(drone_open_level(), edge_pending ? last_edge_ms : SEND_NOW);
}

static void drone_service_gate(void)
{
    if (s_drone.stutter_changed) {
        s_drone.stutter_changed = false;
        if (!s_drone.stutter && s_drone.gate_running) {
            drone_hold_open_level_after_last_edge();
            s_drone.gate_running = false;
        }
    }

    if (!drone_audible() || !s_drone.stutter) {
        s_drone.gate_running = false;
        return;
    }
    if (!s_drone.gate_running) s_drone.gate_sent_until_tick = sequencer_ticks();
    s_drone.gate_running = true;
    drone_send_upcoming_gate_edges();
}

void drone_params_file_defaults(drone_params_t *out)
{
    memset(out, 0, sizeof(*out));
    out->enabled          = false;
    out->chord            = CHORD_ROOT_ONLY;
    out->root_note        = ROOT_DEFAULT_A2;
    out->follow           = DRONE_FOLLOW_OFF;
    out->amp_peak         = 0.5f;
    out->duck_depth       = 0.5f;
    out->rate             = NOTE_DIV_1_16;
    out->patch            = SEQ_PATCH_SAW_DOWN;
    out->sub_enabled      = true;
    out->sub_interval     = -SEMITONES_PER_OCTAVE;
    out->gate_fraction    = 0.5f;
    out->swing_pct        = 0;
    out->cutoff_dip_depth = 0.0f;
    out->pattern          = DRONE_PAT_FULL;
    out->stutter          = true;
    out->unison           = voice_unison_defaults();

    voice_params_t *vp = &out->vp;
    voice_params_init_defaults(vp);
    vp->eg0.attack_ms   = 200;
    vp->eg0.decay_ms    = 300;
    vp->eg0.sustain_pct = 100;
    vp->eg0.release_ms  = 600;
    vp->eg0.eg_type     = ENVELOPE_NORMAL;

    vp->eg1.attack_ms   = 15;
    vp->eg1.decay_ms    = 400;
    vp->eg1.sustain_pct = 25;
    vp->eg1.release_ms  = 400;
    vp->eg1.eg_type     = ENVELOPE_NORMAL;

    vp->filter.filter_type = SEQ_FILTER_LPF24;
    vp->filter.cutoff_hz   = DRONE_FILTER_DEFAULT_CUTOFF_HZ;
    vp->filter.resonance   = DRONE_FILTER_DEFAULT_Q;
    vp->filter.enabled     = true;
    vp->filter_authored    = true;

    vp->lfo.enabled                = true;
    vp->lfo.mode                   = LFO_MODE_FREE;
    vp->lfo.wave                   = LFO_WAVE_SINE;
    vp->lfo.rate                   = NOTE_DIV_4BAR;
    vp->lfo.depth                  = 50;
    vp->lfo.targets                = LFO_TARGET_BIT(LFO_TARGET_FILTER);
    vp->lfo.filter_quarter_octaves = QUARTER_OCTAVES_PER_OCTAVE;
    vp->lfo_authored               = true;
}

static void drone_state_from_params(const drone_params_t *p)
{
    memset(&s_drone, 0, sizeof(s_drone));
    s_drone.enabled             = p->enabled;
    s_drone.chord               = p->chord;
    s_drone.root_note           = p->root_note;
    s_drone.follow              = p->follow;
    s_drone.sub_enabled         = p->sub_enabled;
    s_drone.sub_interval        = p->sub_interval;
    s_drone.patch               = p->patch;
    s_drone.unison              = p->unison;
    s_drone.vp                  = p->vp;
    s_drone.amp_peak            = p->amp_peak;
    s_drone.duck_depth          = p->duck_depth;
    s_drone.stutter             = p->stutter;
    s_drone.rate                = p->rate;
    s_drone.pattern             = p->pattern;
    s_drone.gate_fraction       = p->gate_fraction;
    s_drone.swing_pct           = p->swing_pct;
    s_drone.cutoff_dip_depth    = p->cutoff_dip_depth;
    s_drone.last_sent_cutoff_hz = CUTOFF_NONE_SENT;
    drone_notes_init(&s_drone.notes_ui_task_only);
}

void drone_core_init(void)
{
    amy_helpers_init();

    drone_params_t defaults;
    drone_params_file_defaults(&defaults);
    drone_state_from_params(&defaults);

    drone_rebuild_synths();
    ESP_LOGI(TAG, "drone_core initialized (synths %u/%u)",
             DRONE_SYNTH_MAIN, DRONE_SYNTH_SUB);
}

void drone_core_service(void)
{
    drone_set_silenced(&s_drone.silenced_by_preroll, sequencer_core_in_silent_preroll());

    if (s_rebuild_requested) {
        /* Queued edges address absolute oscs, which a rebuild now would hand to another synth. */
        if (drone_gate_edges_pending()) return;
        drone_rebuild_and_revoice();
    } else if (s_revoice_requested) {
        s_revoice_requested = false;
        drone_revoice_ui_task_only(amy_sysclock());
    }

    drone_service_gate();
    drone_service_cutoff_dip();
}

void drone_core_refresh_lfo_freq(void)
{
#if !CONFIG_SEQ_LFO_SHARED
    if (drone_lfo1_on()) drone_apply_stored_lfo1();
#endif
}

void drone_core_fm_voice_changed(fm_push_scope_t fm_push_scope)
{
#if CONFIG_SYNTH_CUSTOM_FM
    if (s_drone.patch == SEQ_PATCH_FM_CUSTOM)
        fm_voice_push(DRONE_SYNTH_MAIN, &fm_custom_voice, fm_push_scope);
#else
    (void)fm_push_scope;
#endif
}

void drone_core_additive_voice_changed(void)
{
#if CONFIG_SYNTH_ADDITIVE
    if (s_drone.patch == SEQ_PATCH_ADDITIVE_CUSTOM)
        additive_voice_push_ratios_and_levels(DRONE_SYNTH_MAIN, &additive_custom_voice);
#endif
}

void drone_core_progression_chord_changed(void)
{
    if (s_drone.follow == DRONE_FOLLOW_OFF) return;
    uint32_t chord_land_tick = 0;
    (void)sequencer_core_progression_applied_chord(NULL, NULL, &chord_land_tick);
    drone_revoice_ui_task_only(sequencer_core_tick_to_amy_ms(chord_land_tick));
}

void drone_set_enabled(bool on)
{
    if (s_drone.enabled == on) return;
    s_drone.enabled = on;
    if (on) drone_request_sound_at_open_level();
    else    drone_request_silence();
    ESP_LOGI(TAG, "drone %s", on ? "ON" : "OFF");
}

void drone_set_solo_muted(bool muted)
{
    drone_set_silenced(&s_drone.silenced_by_solo, muted);
}

void drone_set_transport_stopped(bool paused)
{
    drone_set_silenced(&s_drone.silenced_by_stop, paused);
}

void drone_set_chord(chord_type_t chord)
{
    if (chord >= CHORD_TYPE_COUNT) return;
    if (s_drone.chord == chord) return;
    s_drone.chord = chord;
    drone_request_revoice();
}

void drone_set_root_note(uint8_t midi_note)
{
    uint8_t clamped = (uint8_t)SEQ_CLAMP_INT((int)midi_note, DRONE_ROOT_MIN, DRONE_ROOT_MAX);
    if (s_drone.root_note == clamped) return;
    s_drone.root_note = clamped;
    drone_request_revoice();
    ESP_LOGI(TAG, "drone root -> %u", (unsigned)clamped);
}

void drone_set_follow(drone_follow_t follow)
{
    if (follow >= DRONE_FOLLOW_COUNT) return;
    if (s_drone.follow == follow) return;
    s_drone.follow = follow;
    drone_request_revoice();
}

static void drone_push_open_level_unless_silent_or_gated(void)
{
    if (!s_drone.stutter && drone_audible() && !s_rebuild_requested)
        drone_push_level(drone_open_level(), SEND_NOW);
}

static bool store_knob(float *stored, float value, float min, float max)
{
    value = SEQ_CLAMP_F32(value, min, max);
    if (fabsf(*stored - value) < KNOB_CHANGE_MIN) return false;
    *stored = value;
    return true;
}

void drone_set_amp_peak(float level)
{
    if (store_knob(&s_drone.amp_peak, level, 0.0f, 1.0f))
        drone_push_open_level_unless_silent_or_gated();
}

void drone_set_amp_trim(float trim)
{
    if (store_knob(&s_drone.vp.amp_trim, trim, 0.0f, 1.0f))
        drone_push_open_level_unless_silent_or_gated();
}

void drone_set_duck_depth(float depth)
{
    (void)store_knob(&s_drone.duck_depth, depth, 0.0f, 1.0f);
}

void drone_set_gate_fraction(float step_fraction)
{
    (void)store_knob(&s_drone.gate_fraction, step_fraction, DRONE_GATE_FRACTION_MIN,
                     DRONE_GATE_FRACTION_MAX);
}

void drone_set_rate(note_div_t rate)
{
    if (rate >= NOTE_DIV_STD_COUNT) return;
    s_drone.rate = rate;
}

void drone_set_stutter(bool on)
{
    if (s_drone.stutter == on) return;
    s_drone.stutter = on;
    s_drone.stutter_changed = true;
}

bool drone_cannot_play_patch(uint16_t patch)
{
    bool cannot_hold_a_chord = patch == SEQ_PATCH_NOISE || patch == SEQ_PATCH_KS;
    return cannot_hold_a_chord || patch > SEQ_PATCH_MAX
        || sequencer_core_patch_unavailable(patch) || level_osc_mask_of_patch(patch) == 0u;
}

void drone_set_patch(uint16_t patch)
{
    if (drone_cannot_play_patch(patch)) patch = SEQ_PATCH_TRIANGLE;
    if (s_drone.patch == patch) return;
    s_drone.patch = patch;
    drone_request_rebuild();
}

void drone_set_sub_enabled(bool on)
{
    if (s_drone.sub_enabled == on) return;
    s_drone.sub_enabled = on;
    if (on) drone_request_rebuild();
    else    drone_request_revoice();
}

void drone_set_sub_interval(int8_t semitones)
{
    int8_t clamped = (int8_t)SEQ_CLAMP_INT((int)semitones, DRONE_SUB_INTERVAL_MIN,
                                           DRONE_SUB_INTERVAL_MAX);
    if (s_drone.sub_interval == clamped) return;
    s_drone.sub_interval = clamped;
    if (s_drone.sub_enabled) drone_request_revoice();
}

static void drone_force_cutoff_resend(void)
{
    s_drone.last_sent_cutoff_hz = CUTOFF_NONE_SENT;
}

void drone_set_swing_pct(uint8_t pct)
{
    s_drone.swing_pct = SEQ_CLAMP_U8((int)pct, 0, DRONE_SWING_PCT_MAX);
    drone_force_cutoff_resend();
}

void drone_set_cutoff_dip_depth(float cutoff_dip_depth)
{
    s_drone.cutoff_dip_depth = SEQ_CLAMP_F32(cutoff_dip_depth, 0.0f, 1.0f);
    drone_force_cutoff_resend();
}

void drone_set_pattern(drone_pattern_t pattern)
{
    if (pattern >= DRONE_PAT_COUNT) return;
    s_drone.pattern = pattern;
    drone_force_cutoff_resend();
}

static void store_envelope(seq_env_t *stored, const seq_env_t *env)
{
    *stored = *env;
    if (env->attack_ms < VOICE_ENV_ATTACK_MIN_MS)   stored->attack_ms  = VOICE_ENV_ATTACK_MIN_MS;
    if (env->release_ms < VOICE_ENV_RELEASE_MIN_MS) stored->release_ms = VOICE_ENV_RELEASE_MIN_MS;
}

void drone_get_eg0(seq_env_t *out)
{
    if (out) *out = s_drone.vp.eg0;
}

void drone_set_eg0(const seq_env_t *env)
{
    if (!env) return;
    store_envelope(&s_drone.vp.eg0, env);
    s_drone.vp.eg0_authored = true;
    drone_push_eg0(&s_drone.vp.eg0);
    ESP_LOGI(TAG, "drone env -> A%u D%u S%u%% R%u",
             (unsigned)s_drone.vp.eg0.attack_ms, (unsigned)s_drone.vp.eg0.decay_ms,
             (unsigned)s_drone.vp.eg0.sustain_pct, (unsigned)s_drone.vp.eg0.release_ms);
}

void drone_preview_eg0(const seq_env_t *env)
{
    if (env) drone_push_eg0(env);
}

void drone_preview_eg1(const seq_env_t *env)
{
    if (env) drone_push_base_osc_eg1(env);
}

void drone_get_eg1(seq_env_t *out)
{
    if (out) *out = s_drone.vp.eg1;
}

void drone_set_eg1(const seq_env_t *env)
{
    if (!env) return;
    store_envelope(&s_drone.vp.eg1, env);
    s_drone.vp.eg1_authored = true;
    drone_push_base_osc_eg1(&s_drone.vp.eg1);
    ESP_LOGI(TAG, "drone env1 -> A%u D%u S%u%% R%u",
             (unsigned)s_drone.vp.eg1.attack_ms, (unsigned)s_drone.vp.eg1.decay_ms,
             (unsigned)s_drone.vp.eg1.sustain_pct, (unsigned)s_drone.vp.eg1.release_ms);
}

void drone_get_filter(seq_filter_t *out)
{
    if (out) *out = s_drone.vp.filter;
}

void drone_set_filter(const seq_filter_t *filter)
{
    if (!filter) return;
    s_drone.vp.filter = *filter;
    s_drone.vp.filter_authored = true;
    drone_push_filter(&s_drone.vp.filter);
}

void drone_preview_filter(const seq_filter_t *filter)
{
    if (filter) drone_push_filter(filter);
}

void drone_get_dist(seq_dist_t *out)
{
    if (out) *out = s_drone.vp.dist;
}

void drone_set_dist(const seq_dist_t *dist)
{
    if (!dist) return;
    s_drone.vp.dist = *dist;
    voice_dist_clamp(&s_drone.vp.dist);
    s_drone.vp.dist_authored = true;
    drone_push_dist(&s_drone.vp.dist);
}

void drone_preview_dist(const seq_dist_t *dist)
{
    if (dist) drone_push_dist(dist);
}

void drone_reapply_dist(void)
{
    if (s_drone.vp.dist_authored) drone_push_dist(&s_drone.vp.dist);
}

void drone_get_lfo(seq_lfo_t *out)
{
    if (out) *out = s_drone.vp.lfo;
}

static bool drone_take_lfo1_targets_from_lfo2(void)
{
    uint8_t shared_targets = s_drone.vp.lfo2.targets & s_drone.vp.lfo.targets;
    s_drone.vp.lfo2.targets &= (uint8_t)~shared_targets;
    return shared_targets != 0u;
}

void drone_set_lfo(const seq_lfo_t *lfo)
{
    if (!lfo) return;
    s_drone.vp.lfo = *lfo;
    s_drone.vp.lfo_authored = true;
    if (drone_take_lfo1_targets_from_lfo2()) drone_apply_stored_lfo2();
    drone_apply_stored_lfo1();
}

bool drone_get_lfo2(seq_lfo_t *out)
{
    if (out) *out = s_drone.vp.lfo2;
    return s_drone.vp.lfo2_authored;
}

void drone_set_lfo2(const seq_lfo_t *lfo, bool authored)
{
    if (!lfo) return;
    s_drone.vp.lfo2 = *lfo;
    (void)drone_take_lfo1_targets_from_lfo2();

    bool giving_up_slot = s_drone.vp.lfo2_authored && !authored;
    bool only_rebuild_restores_patch_lfo = lfo_targets_patch_has_own_lfo(s_drone.patch);
    s_drone.vp.lfo2_authored = authored;
    if (giving_up_slot && only_rebuild_restores_patch_lfo) {
        drone_request_rebuild();
        return;
    }
    if (giving_up_slot) drone_disconnect_lfo2();
    drone_apply_stored_lfo2();
}

void drone_get_voice_params(voice_params_t *out)
{
    if (out) *out = s_drone.vp;
}

void drone_set_voice_params(const voice_params_t *vp)
{
    if (!vp) return;
    s_drone.vp = *vp;
    voice_params_clamp(&s_drone.vp);
    drone_request_rebuild();
}

void drone_get_unison(voice_unison_t *out)
{
    if (!out) return;
    bool never_set = s_drone.unison.count == VOICE_UNISON_COUNT_UNSET;
    *out = never_set ? voice_unison_defaults() : s_drone.unison;
}

uint8_t drone_unison_max(void)
{
    return sequencer_core_unison_max_for(s_drone.patch, s_drone.built_voices,
                                         s_drone.unison.stereo != 0u);
}

void drone_set_unison(const voice_unison_t *unison)
{
    if (!unison) return;
    uint8_t old_copies = drone_effective_unison_copies();
    bool    old_stereo = s_drone.unison.stereo != 0u;

    s_drone.unison = voice_unison_clamped(unison, VOICE_UNISON_COUNT_UNSET);

    voice_unison_t effective = drone_effective_unison();
    bool stereo = effective.stereo != 0u;
    if (voice_unison_osc_layout_differs(old_copies, old_stereo, effective.count, stereo)) {
        drone_request_rebuild();
    } else if (effective.count > 1u) {
        voice_push_unison_in_place(DRONE_SYNTH_MAIN, s_drone.patch, &effective,
                                   level_that_keeps_osc_running(s_drone.last_sent_level));
    }
}

bool           drone_get_enabled(void)          { return s_drone.enabled; }
chord_type_t   drone_get_chord(void)            { return s_drone.chord; }
uint8_t        drone_get_root_note(void)        { return s_drone.root_note; }
drone_follow_t drone_get_follow(void)           { return s_drone.follow; }
float          drone_get_amp_peak(void)         { return s_drone.amp_peak; }
float          drone_get_duck_depth(void)       { return s_drone.duck_depth; }
float          drone_get_amp_trim(void)         { return s_drone.vp.amp_trim; }
bool           drone_get_stutter(void)          { return s_drone.stutter; }
note_div_t     drone_get_rate(void)             { return s_drone.rate; }
uint16_t       drone_get_patch(void)            { return s_drone.patch; }
bool           drone_get_sub_enabled(void)      { return s_drone.sub_enabled; }
int8_t         drone_get_sub_interval(void)     { return s_drone.sub_interval; }
float          drone_get_gate_fraction(void)    { return s_drone.gate_fraction; }
uint8_t        drone_get_swing_pct(void)        { return s_drone.swing_pct; }
float          drone_get_cutoff_dip_depth(void) { return s_drone.cutoff_dip_depth; }
drone_pattern_t drone_get_pattern(void)         { return s_drone.pattern; }

uint8_t drone_pattern_mask(drone_pattern_t pattern)
{
    return (pattern < DRONE_PAT_COUNT) ? s_pattern_mask[pattern] : 0u;
}

const char *drone_pattern_name(drone_pattern_t pattern)
{
    return (pattern < DRONE_PAT_COUNT) ? s_pattern_names[pattern] : "?";
}

const char *drone_follow_name(drone_follow_t follow)
{
    return (follow < DRONE_FOLLOW_COUNT) ? s_follow_names[follow] : "?";
}
