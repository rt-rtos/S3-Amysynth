#include "sequencer_core/seq_core_internal.h"
#include "voice_config.h"
#include "lfo_bank.h"
#include "lfo_targets.h"
#include "synth_level.h"
#include "synth_ui.h"
#include "xorshift32.h"

#define TRACKS_RESERVE_OWN_LFO_OSCS       (CONFIG_SEQ_MELODIC_AMY_NATIVE_LFO && !CONFIG_SEQ_LFO_SHARED)
#define WAVE_TRACKS_MAP_FROM_VOICE_LAYOUT CONFIG_SEQ_MELODIC_AMY_NATIVE_LFO

#define LFO_DEPTH_MAX_PCT 100
#define PAN_CENTER        0.5f

#define TARGETS_RESTING_AT_TRACK_VALUES      (LFO_TARGET_BIT(LFO_TARGET_FILTER) | LFO_TARGETS_DIST)
#define TARGETS_RESTING_AT_NEUTRAL           (LFO_TARGET_BIT(LFO_TARGET_AMP) | \
                                              LFO_TARGET_BIT(LFO_TARGET_PITCH) | \
                                              LFO_TARGET_BIT(LFO_TARGET_PAN))
#define TARGETS_THE_SOFTWARE_LFO_NEVER_MOVES LFO_TARGET_BIT(LFO_TARGET_SCAN)
_Static_assert((TARGETS_RESTING_AT_TRACK_VALUES | TARGETS_RESTING_AT_NEUTRAL |
                TARGETS_THE_SOFTWARE_LFO_NEVER_MOVES) == LFO_TARGETS_ALL,
               "every LFO target the software LFO moves needs a resting value");

#define SOFTWARE_LFO_PERIOD_S (SYNTH_UI_FRAME_MS / 1000.0f)
_Static_assert(SYNTH_UI_FRAME_MS * (int)SEQ_LFO_SW_UPDATE_HZ == 1000,
               "the software LFO runs once per UI frame");
#define SOFTWARE_LFO_STOPPED_HZ               0.0f
#define SOFTWARE_LFO_CUTOFF_HZ_WITHOUT_FILTER 1000.0f
#define SOFTWARE_LFO_MATH \
    __attribute__((optimize("O3", "unroll-loops", "fast-math")))

float s_software_lfo_phase[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];
float s_software_lfo_hz[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];
float s_software_lfo_held_random[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];
#if CONFIG_SEQ_LFO_SHARED
uint8_t s_held_lfo1_synth[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];
uint8_t s_held_lfo2_synth[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];
#endif

typedef struct {
    bool         active;
    uint8_t      layer_idx, track;
    bool         filter_valid;
    seq_filter_t filter;
    bool         lfo_valid;
    seq_lfo_t    lfo;
    bool         lfo2_valid;
    seq_lfo_t    lfo2;
} melodic_preview_t;

static melodic_preview_t s_preview;
static volatile uint32_t s_preview_seqlock;

static seq_lfo_t lfo_with_depth_clamped(const seq_lfo_t *lfo)
{
    seq_lfo_t clamped = *lfo;
    if (clamped.depth > LFO_DEPTH_MAX_PCT) clamped.depth = LFO_DEPTH_MAX_PCT;
    return clamped;
}

float lfo_rate_to_capped_hz(note_div_t rate, uint16_t bpm)
{
    return fminf(note_div_hz(rate, (float)bpm), SEQ_LFO_NATIVE_MAX_HZ);
}

static uint32_t s_lfo_rng_state = 0xDEADBEEFu;

float lfo_random_bipolar(void)
{
    uint32_t random_15_bits = xorshift32_next(&s_lfo_rng_state) >> 17;
    float unipolar = (float)random_15_bits / 32767.0f;
    return unipolar * 2.0f - 1.0f;
}

void lfo_push_target_neutral(uint8_t synth_id, lfo_target_t target)
{
    if (target == LFO_TARGET_AMP) {
        synth_level_set_software_lfo(synth_id, 1.0f);
        return;
    }
    amy_event *neutral = amy_helpers_event_begin();
    neutral->synth = synth_id;
    if (target == LFO_TARGET_PITCH) {
        neutral->osc = VOICE_BASE_OSC;
        neutral->freq_coefs[COEF_CONST] = ZERO_LOGFREQ_IN_HZ;
    } else if (target == LFO_TARGET_PAN) {
        neutral->pan_coefs[COEF_CONST] = PAN_CENTER;
    }
    amy_helpers_event_send(neutral);
}

static void drop_lfo1_synth_ref(uint8_t layer_idx, uint8_t track)
{
#if CONFIG_SEQ_LFO_SHARED
    lfo_bank_release_keep_wiring(&s_held_lfo1_synth[layer_idx][track]);
#else
    (void)layer_idx; (void)track;
#endif
}

static void drop_lfo2_synth_ref(uint8_t layer_idx, uint8_t track)
{
#if CONFIG_SEQ_LFO_SHARED
    lfo_bank_release_keep_wiring(&s_held_lfo2_synth[layer_idx][track]);
#else
    (void)layer_idx; (void)track;
#endif
}

void melodic_drop_track_lfo_refs(uint8_t layer_idx, uint8_t track)
{
    drop_lfo1_synth_ref(layer_idx, track);
    drop_lfo2_synth_ref(layer_idx, track);
}

void melodic_drop_layer_lfo_refs(uint8_t layer_idx)
{
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++)
        melodic_drop_track_lfo_refs(layer_idx, track);
}

bool sequencer_core_track_lfo1_on_shared_synth(uint8_t layer_idx, uint8_t track)
{
#if CONFIG_SEQ_LFO_SHARED
    return seq_track_exists(layer_idx, track) &&
           s_held_lfo1_synth[layer_idx][track] != LFO_BANK_NONE;
#else
    (void)layer_idx; (void)track;
    return false;
#endif
}

bool sequencer_core_track_lfo2_on_shared_synth(uint8_t layer_idx, uint8_t track)
{
#if CONFIG_SEQ_LFO_SHARED
    return seq_track_exists(layer_idx, track) &&
           s_held_lfo2_synth[layer_idx][track] != LFO_BANK_NONE;
#else
    (void)layer_idx; (void)track;
    return false;
#endif
}

static void preview_write_begin(void)
{
    s_preview_seqlock++;
}

static void preview_write_end(void)
{
    s_preview_seqlock++;
}

static void preview_write_begin_for_track(uint8_t layer_idx, uint8_t track)
{
    preview_write_begin();
    if (!s_preview.active || s_preview.layer_idx != layer_idx || s_preview.track != track)
        s_preview = (melodic_preview_t){ .active = true, .layer_idx = layer_idx, .track = track };
}

void melodic_preview_publish_filter(uint8_t layer_idx, uint8_t track, const seq_filter_t *filter)
{
    preview_write_begin_for_track(layer_idx, track);
    s_preview.filter       = *filter;
    s_preview.filter_valid = true;
    preview_write_end();
}

void sequencer_core_end_melodic_preview(void)
{
    preview_write_begin();
    s_preview = (melodic_preview_t){0};
    preview_write_end();
}

static bool preview_is_for_track(const melodic_preview_t *preview, uint8_t layer_idx, uint8_t track)
{
    return preview->active && preview->layer_idx == layer_idx && preview->track == track;
}

static bool preview_read_untorn(melodic_preview_t *out)
{
    uint32_t gen_before = s_preview_seqlock;
    bool write_in_progress = gen_before & 1u;
    if (write_in_progress) return false;
    *out = s_preview;
    bool torn = s_preview_seqlock != gen_before;
    return !torn && out->active;
}

static void restate_unison_gain_and_pan(uint8_t layer_idx, uint8_t track)
{
    uint8_t copies = seq_track_unison_copies(layer_idx, track);
    if (copies <= 1u) return;
    voice_unison_t as_built = sequencer_core_get_track_unison(layer_idx, track);
    as_built.count = copies;
    const float full_amp = 1.0f;
    voice_push_unison_in_place(s_layers[layer_idx].synth_id[track],
                               s_layers[layer_idx].track_patch[track], &as_built, full_amp);
}

static void overwrite_targets_with_track_values(uint8_t layer_idx, uint8_t track,
                                                const seq_lfo_t *lfo)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    const voice_params_t *vp = seq_track_active_vp(layer_idx, track);

    if (LFO_HAS_TARGET(lfo, LFO_TARGET_FILTER))
        seq_track_apply_filter(layer_idx, track, &vp->filter);
    uint8_t targets_without_track_value = lfo->targets & (uint8_t)~TARGETS_RESTING_AT_TRACK_VALUES;
    for (int target = 0; target < LFO_TARGET_COUNT; target++)
        if (targets_without_track_value & LFO_TARGET_BIT(target))
            lfo_push_target_neutral(layer->synth_id[track], (lfo_target_t)target);
    if (lfo->targets & LFO_TARGETS_DIST) seq_track_apply_dist(layer_idx, track, &vp->dist);

    restate_unison_gain_and_pan(layer_idx, track);
}

#if CONFIG_SEQ_LFO_SHARED

static bool track_lfo_target_map(uint8_t layer_idx, uint8_t track, lfo_target_map_t *map)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return false;
#if WAVE_TRACKS_MAP_FROM_VOICE_LAYOUT
    seq_voice_layout_t layout;
    if (seq_track_voice_layout(layer_idx, track, &layout)) {
        *map = (lfo_target_map_t){
            .filter_amp_pan_dist_osc_mask = layout.filter_amp_osc_mask,
            .pitch_osc_mask = layout.audible_osc_mask,
            .scan_osc_mask  = layout.audible_osc_mask,
        };
        return true;
    }
#endif
    return lfo_targets_of_patch(layer->track_patch[track], map);
}

static bool patch_has_lfo_target_map(uint16_t patch)
{
#if WAVE_TRACKS_MAP_FROM_VOICE_LAYOUT
    if (sequencer_core_has_voice_layout(patch, NULL)) return true;
#endif
    return lfo_targets_of_patch(patch, NULL);
}

static bool bind_track_to_lfo_bank(uint8_t layer_idx, uint8_t track, uint8_t mod_slot,
                                   const seq_lfo_t *lfo_or_disconnect, uint8_t *held_lfo_synth)
{
    lfo_target_map_t map;
    if (track_lfo_target_map(layer_idx, track, &map))
        return lfo_bank_bind(s_layers[layer_idx].synth_id[track], mod_slot, &map,
                             lfo_or_disconnect, s_bpm, held_lfo_synth);
    lfo_bank_release_keep_wiring(held_lfo_synth);
    return false;
}

#endif

static inline bool track_reserves_own_lfo_oscs(uint8_t layer_idx, uint8_t track)
{
#if TRACKS_RESERVE_OWN_LFO_OSCS
    const seq_layer_t *layer = &s_layers[layer_idx];
    return layer->type == SEQ_LAYER_MELODIC &&
           sequencer_core_has_native_lfo_carrier(layer->track_patch[track], NULL);
#else
    (void)layer_idx; (void)track;
    return false;
#endif
}

#if TRACKS_RESERVE_OWN_LFO_OSCS

static void run_lfo_on_own_oscs(uint8_t layer_idx, uint8_t track, const seq_lfo_t *lfo)
{
    seq_voice_layout_t layout;
    if (!seq_track_voice_layout(layer_idx, track, &layout)) return;
    voice_apply_native_lfo(s_layers[layer_idx].synth_id[track],
                           lfo->enabled ? lfo : NULL, s_bpm,
                           layout.lfo_carrier_osc, layout.audible_osc_mask,
                           layout.filter_amp_osc_mask);
}

#endif

static bool hand_lfo1_to_amy(uint8_t layer_idx, uint8_t track, const seq_lfo_t *lfo)
{
#if CONFIG_SEQ_LFO_SHARED
    if (!bind_track_to_lfo_bank(layer_idx, track, VOICE_LFO_SLOT_LFO1, lfo,
                                &s_held_lfo1_synth[layer_idx][track])) return false;
    bool software_lfo_was_running = s_software_lfo_hz[layer_idx][track] != SOFTWARE_LFO_STOPPED_HZ;
    if (software_lfo_was_running) overwrite_targets_with_track_values(layer_idx, track, lfo);
    return true;
#elif TRACKS_RESERVE_OWN_LFO_OSCS
    if (!track_reserves_own_lfo_oscs(layer_idx, track)) return false;
    run_lfo_on_own_oscs(layer_idx, track, lfo);
    if (!lfo->enabled) overwrite_targets_with_track_values(layer_idx, track, lfo);
    return true;
#else
    (void)layer_idx; (void)track; (void)lfo;
    return false;
#endif
}

void melodic_apply_lfo1(uint8_t layer_idx, uint8_t track, const seq_lfo_t *lfo)
{
    float *software_lfo_hz = &s_software_lfo_hz[layer_idx][track];
    bool amy_took_lfo1 = hand_lfo1_to_amy(layer_idx, track, lfo);
    bool fall_back_to_software_lfo = !amy_took_lfo1 && lfo->enabled;
    if (fall_back_to_software_lfo) {
        *software_lfo_hz = lfo_rate_to_software_hz(lfo->rate, s_bpm);
        return;
    }
    if (!amy_took_lfo1) overwrite_targets_with_track_values(layer_idx, track, lfo);
    *software_lfo_hz = SOFTWARE_LFO_STOPPED_HZ;
}

static void melodic_apply_lfo2(uint8_t layer_idx, uint8_t track, const seq_lfo_t *lfo)
{
#if CONFIG_SEQ_LFO_SHARED
    (void)bind_track_to_lfo_bank(layer_idx, track, VOICE_LFO_SLOT_LFO2, lfo,
                                 &s_held_lfo2_synth[layer_idx][track]);
#else
    (void)layer_idx; (void)track; (void)lfo;
#endif
}

void melodic_disconnect_lfo2_track(uint8_t layer_idx, uint8_t track)
{
#if CONFIG_SEQ_LFO_SHARED
    (void)bind_track_to_lfo_bank(layer_idx, track, VOICE_LFO_SLOT_LFO2, LFO_BANK_DISCONNECT,
                                 &s_held_lfo2_synth[layer_idx][track]);
#else
    (void)layer_idx; (void)track;
#endif
}

seq_lfo_t melodic_effective_lfo(uint8_t layer_idx, uint8_t track, uint8_t lfo_idx)
{
    bool previewed = preview_is_for_track(&s_preview, layer_idx, track);
    if (previewed && lfo_idx == LFO1_IDX && s_preview.lfo_valid)  return s_preview.lfo;
    if (previewed && lfo_idx == LFO2_IDX && s_preview.lfo2_valid) return s_preview.lfo2;

    const voice_params_t *vp = seq_track_active_vp(layer_idx, track);
    seq_lfo_t stored = (lfo_idx == LFO1_IDX) ? vp->lfo : vp->lfo2;
    bool authored    = (lfo_idx == LFO1_IDX) ? vp->lfo_authored : vp->lfo2_authored;
    if (!authored) stored.enabled = false;
    return stored;
}

bool melodic_lfo2_replaces_patch_lfo(uint8_t layer_idx, uint8_t track)
{
    if (preview_is_for_track(&s_preview, layer_idx, track) && s_preview.lfo2_valid) return true;
    return seq_track_active_vp(layer_idx, track)->lfo2_authored;
}

void melodic_reapply_lfo1_track(uint8_t layer_idx, uint8_t track)
{
    seq_lfo_t lfo = melodic_effective_lfo(layer_idx, track, LFO1_IDX);
    melodic_apply_lfo1(layer_idx, track, &lfo);
}

void melodic_reapply_lfo2_track(uint8_t layer_idx, uint8_t track)
{
    if (!melodic_lfo2_replaces_patch_lfo(layer_idx, track)) {
        drop_lfo2_synth_ref(layer_idx, track);
        return;
    }
    seq_lfo_t lfo2 = melodic_effective_lfo(layer_idx, track, LFO2_IDX);
    melodic_apply_lfo2(layer_idx, track, &lfo2);
}

void sequencer_core_set_melodic_lfo1(uint8_t layer_idx, uint8_t track, const seq_lfo_t *lfo)
{
    if (!lfo || !seq_track_exists(layer_idx, track)) return;
    voice_params_t *vp = seq_track_active_vp(layer_idx, track);

    vp->lfo = lfo_with_depth_clamped(lfo);
    vp->lfo_authored = true;
    uint8_t targets_taken_from_lfo2 = vp->lfo2.targets & vp->lfo.targets;
    vp->lfo2.targets &= (uint8_t)~targets_taken_from_lfo2;

    if (targets_taken_from_lfo2)
        seq_push_tracks_sharing_vp(layer_idx, track, melodic_reapply_lfo2_track);
    seq_push_tracks_sharing_vp(layer_idx, track, melodic_reapply_lfo1_track);
    ESP_LOGI(TAG, "LFO L%u T%u [%s] %s %.2f Hz d=%u tgt=0x%02x",
             layer_idx + 1u, track + 1u, seq_vp_source_name(layer_idx, track),
             lfo->enabled ? "ON" : "OFF",
             (double)s_software_lfo_hz[layer_idx][track], lfo->depth, lfo->targets);
}

void sequencer_core_set_melodic_lfo2(uint8_t layer_idx, uint8_t track,
                                     const seq_lfo_t *lfo, bool authored)
{
    if (!lfo || !seq_track_exists(layer_idx, track)) return;
    voice_params_t *vp = seq_track_active_vp(layer_idx, track);

    vp->lfo2 = lfo_with_depth_clamped(lfo);
    vp->lfo2.targets &= (uint8_t)~vp->lfo.targets;
    ESP_LOGI(TAG, "LFO2 L%u T%u [%s] %s %s d=%u tgt=0x%02x",
             layer_idx + 1u, track + 1u, seq_vp_source_name(layer_idx, track),
             authored ? "OPEN" : "COLLAPSED", lfo->enabled ? "ON" : "OFF",
             lfo->depth, vp->lfo2.targets);
    if (authored) {
        vp->lfo2_authored = true;
        seq_push_tracks_sharing_vp(layer_idx, track, melodic_reapply_lfo2_track);
    } else if (vp->lfo2_authored) {
        sequencer_core_release_melodic_group(layer_idx, track, SEQ_VP_GROUP_LFO2);
    }
}

void sequencer_core_reapply_melodic_lfo1(uint8_t layer_idx, uint8_t track)
{
    if (seq_track_exists(layer_idx, track)) melodic_reapply_lfo1_track(layer_idx, track);
}

void sequencer_core_reapply_melodic_lfo2(uint8_t layer_idx, uint8_t track)
{
    if (seq_track_exists(layer_idx, track)) melodic_reapply_lfo2_track(layer_idx, track);
}

bool sequencer_core_get_melodic_lfo1(uint8_t layer_idx, uint8_t track, seq_lfo_t *out)
{
    if (!out || !seq_track_exists(layer_idx, track)) return false;
    *out = seq_track_active_vp(layer_idx, track)->lfo;
    return true;
}

bool sequencer_core_get_melodic_lfo2(uint8_t layer_idx, uint8_t track, seq_lfo_t *out)
{
    if (!out || !seq_track_exists(layer_idx, track)) return false;
    *out = seq_track_active_vp(layer_idx, track)->lfo2;
    return true;
}

static inline SOFTWARE_LFO_MATH float software_lfo_wave_value(lfo_wave_t wave, float phase,
                                                              float held_random)
{
    switch (wave) {
        case LFO_WAVE_SINE:     return sinf(2.0f * 3.14159265f * phase);
        case LFO_WAVE_TRIANGLE: return (phase < 0.5f) ? (4.0f*phase - 1.0f)
                                                      : (3.0f - 4.0f*phase);
        case LFO_WAVE_SAW_UP:   return 2.0f*phase - 1.0f;
        case LFO_WAVE_SAW_DOWN: return 1.0f - 2.0f*phase;
        case LFO_WAVE_SQUARE:   return (phase < 0.5f) ? 1.0f : -1.0f;
        case LFO_WAVE_RANDOM:   return held_random;
        default:                return 0.0f;
    }
}

static inline SOFTWARE_LFO_MATH float software_lfo_advance(uint8_t layer_idx, uint8_t track,
                                                           lfo_wave_t wave)
{
    float phase = s_software_lfo_phase[layer_idx][track]
                + s_software_lfo_hz[layer_idx][track] * SOFTWARE_LFO_PERIOD_S;
    if (phase >= 1.0f) {
        phase -= 1.0f;
        if (wave == LFO_WAVE_RANDOM) s_software_lfo_held_random[layer_idx][track] = lfo_random_bipolar();
    }
    s_software_lfo_phase[layer_idx][track] = phase;
    return software_lfo_wave_value(wave, phase, s_software_lfo_held_random[layer_idx][track]);
}

static inline SOFTWARE_LFO_MATH void software_lfo_push_cutoff_and_pan(uint8_t synth, const seq_lfo_t *lfo,
                                                                      const seq_filter_t *filter,
                                                                      float depth, float wave_value)
{
    amy_event *event = amy_helpers_event_begin();
    event->synth = synth;
    if (LFO_HAS_TARGET(lfo, LFO_TARGET_FILTER)) {
        float mid_hz = (filter->enabled && filter->cutoff_hz > 0.0f)
                     ? sequencer_core_filter_hz_at_zero_note(filter)
                     : SOFTWARE_LFO_CUTOFF_HZ_WITHOUT_FILTER;
        event->filter_freq_coefs[COEF_CONST] =
            mid_hz * powf(2.0f, voice_lfo_filter_octaves(lfo) * wave_value);
    }
    if (LFO_HAS_TARGET(lfo, LFO_TARGET_PAN))
        event->pan_coefs[COEF_CONST] = PAN_CENTER + depth*VOICE_LFO_DEPTH_PAN*wave_value;
    amy_helpers_event_send(event);
}

static inline SOFTWARE_LFO_MATH void software_lfo_push_pitch(uint8_t synth, float depth, float wave_value)
{
    amy_event *event = amy_helpers_event_begin();
    event->synth = synth;
    event->osc   = VOICE_BASE_OSC;
    event->freq_coefs[COEF_CONST] =
        ZERO_LOGFREQ_IN_HZ * powf(2.0f, depth * VOICE_LFO_DEPTH_PITCH_OCT * wave_value);
    amy_helpers_event_send(event);
}

static inline SOFTWARE_LFO_MATH void software_lfo_push_targets(uint8_t synth, const seq_lfo_t *lfo,
                                                               const seq_filter_t *filter,
                                                               const seq_dist_t *dist, float wave_value)
{
    float depth = (float)lfo->depth / LFO_DEPTH_MAX_PCT;
    software_lfo_push_cutoff_and_pan(synth, lfo, filter, depth, wave_value);
    if (LFO_HAS_TARGET(lfo, LFO_TARGET_AMP))
        synth_level_set_software_lfo(synth, 1.0f - depth*(0.5f - 0.5f*wave_value));
    if (lfo->targets & LFO_TARGETS_DIST)
        voice_push_software_lfo_to_dist(synth, dist, lfo, wave_value);
    if (LFO_HAS_TARGET(lfo, LFO_TARGET_PITCH))
        software_lfo_push_pitch(synth, depth, wave_value);
}

SOFTWARE_LFO_MATH void sequencer_core_software_lfo_service(void)
{
    melodic_preview_t preview;
    bool have_preview = preview_read_untorn(&preview);
    for (uint8_t layer_idx = 0; layer_idx < s_num_layers; layer_idx++) {
        const seq_layer_t *layer = &s_layers[layer_idx];
        for (uint8_t track = 0; track < layer->num_tracks; track++) {
            bool previewed = have_preview && preview_is_for_track(&preview, layer_idx, track);
            const voice_params_t *vp = seq_track_active_vp(layer_idx, track);
            bool lfo_previewed = previewed && preview.lfo_valid;
            if (!lfo_previewed && !vp->lfo_authored) continue;

            const seq_lfo_t *lfo = lfo_previewed ? &preview.lfo : &vp->lfo;
            bool software_lfo_runs = lfo->enabled &&
                                     s_software_lfo_hz[layer_idx][track] > SOFTWARE_LFO_STOPPED_HZ;
            if (!software_lfo_runs) continue;

            float wave_value = software_lfo_advance(layer_idx, track, lfo->wave);
            bool amy_moves_targets = track_reserves_own_lfo_oscs(layer_idx, track);
            if (amy_moves_targets) continue;
            const seq_filter_t *filter = (previewed && preview.filter_valid) ? &preview.filter
                                                                             : &vp->filter;
            software_lfo_push_targets(layer->synth_id[track], lfo, filter, &vp->dist, wave_value);
        }
    }
}

#if CONFIG_SEQ_LFO_SHARED

static void rewire_track_after_patch_load(uint8_t layer_idx, uint8_t track)
{
    if (!patch_has_lfo_target_map(s_layers[layer_idx].track_patch[track])) {
        melodic_drop_track_lfo_refs(layer_idx, track);
        return;
    }

    seq_lfo_t lfo1 = melodic_effective_lfo(layer_idx, track, LFO1_IDX);
    bool lfo1_modulates = lfo1.enabled && lfo1.targets;
    bool applying_lfo1_would_overwrite_loaded_patch = !lfo1_modulates;
    if (applying_lfo1_would_overwrite_loaded_patch) drop_lfo1_synth_ref(layer_idx, track);
    else                                            melodic_apply_lfo1(layer_idx, track, &lfo1);

    melodic_reapply_lfo2_track(layer_idx, track);
}

#elif TRACKS_RESERVE_OWN_LFO_OSCS

static void rewire_track_after_patch_load(uint8_t layer_idx, uint8_t track)
{
    const voice_params_t *vp = seq_track_active_vp(layer_idx, track);
    if (!track_reserves_own_lfo_oscs(layer_idx, track) || !vp->lfo_authored) return;
    run_lfo_on_own_oscs(layer_idx, track, &vp->lfo);
    s_software_lfo_hz[layer_idx][track] = SOFTWARE_LFO_STOPPED_HZ;
}

#else

static void rewire_track_after_patch_load(uint8_t layer_idx, uint8_t track)
{
    (void)layer_idx; (void)track;
}

#endif

void sequencer_configure_melodic_lfo(uint8_t layer_idx, uint8_t row_count)
{
    if (s_layers[layer_idx].type != SEQ_LAYER_MELODIC) {
        melodic_drop_layer_lfo_refs(layer_idx);
        return;
    }
    for (uint8_t track = 0; track < row_count; track++)
        rewire_track_after_patch_load(layer_idx, track);
    for (uint8_t track = row_count; track < SEQ_MAX_TRACKS; track++)
        melodic_drop_track_lfo_refs(layer_idx, track);
}

void melodic_retune_software_lfos(void)
{
    for (uint8_t layer_idx = 0; layer_idx < s_num_layers; layer_idx++) {
        for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
            bool runs_in_amy = sequencer_core_track_lfo1_on_shared_synth(layer_idx, track) ||
                               track_reserves_own_lfo_oscs(layer_idx, track);
            if (runs_in_amy) continue;
            const voice_params_t *vp = seq_track_active_vp(layer_idx, track);
            if (vp->lfo_authored && vp->lfo.enabled)
                s_software_lfo_hz[layer_idx][track] = lfo_rate_to_software_hz(vp->lfo.rate, s_bpm);
        }
    }
}

void melodic_retune_own_osc_lfos(void)
{
#if TRACKS_RESERVE_OWN_LFO_OSCS
    for (uint8_t layer_idx = 0; layer_idx < s_num_layers; layer_idx++) {
        const seq_layer_t *layer = &s_layers[layer_idx];
        for (uint8_t track = 0; track < layer->num_tracks; track++) {
            const voice_params_t *vp = seq_track_active_vp(layer_idx, track);
            bool runs_on_own_oscs = track_reserves_own_lfo_oscs(layer_idx, track) &&
                                    vp->lfo_authored && vp->lfo.enabled;
            seq_voice_layout_t layout;
            if (!runs_on_own_oscs || !seq_track_voice_layout(layer_idx, track, &layout)) continue;
            uint8_t wobble_osc = (uint8_t)(layout.lfo_carrier_osc + 1u);
            voice_lfo_source_set_rate(layer->synth_id[track], layout.lfo_carrier_osc, wobble_osc,
                                      &vp->lfo, s_bpm);
        }
    }
#endif
}

void sequencer_core_preview_melodic_lfo1(uint8_t layer_idx, uint8_t track, const seq_lfo_t *lfo)
{
    if (!lfo || !seq_track_exists(layer_idx, track)) return;
    seq_lfo_t previewed = lfo_with_depth_clamped(lfo);

    preview_write_begin_for_track(layer_idx, track);
    s_preview.lfo       = previewed;
    s_preview.lfo_valid = true;
    preview_write_end();

    melodic_apply_lfo1(layer_idx, track, &previewed);
}

void sequencer_core_preview_melodic_lfo2(uint8_t layer_idx, uint8_t track, const seq_lfo_t *lfo)
{
    if (!lfo || !seq_track_exists(layer_idx, track)) return;
    seq_lfo_t previewed = lfo_with_depth_clamped(lfo);

    preview_write_begin_for_track(layer_idx, track);
    s_preview.lfo2       = previewed;
    s_preview.lfo2_valid = true;
    preview_write_end();

    melodic_apply_lfo2(layer_idx, track, &previewed);
}
