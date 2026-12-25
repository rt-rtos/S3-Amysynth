#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "arp_core.h"
#include "drop_core.h"
#include "custompatches/drone_core.h"
#include "custompatches/drone_common.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#include "synth_ui/eg_shape.h"
#include "graph_popup.h"
#include "display_env.h"
#include "filter_graph.h"
#include "display_lfo.h"
#include "display_dist.h"
#include "display_draw.h"
#include "lfo_targets.h"
#include "seq_defaults.h"
#include "amy_helpers.h"
#include "filter_scope.h"
#include "amy.h"
#include "seq_core_config.h"
#include "synth_slots.h"
#include "seq_clamp.h"
#include "voice_config.h"
#include "ctl_param.h"
#include "esp_log.h"
#include <math.h>
#include <string.h>

static const char *TAG = "synth_ui";

static voice_target_kind_t editor_voice_of_ui_mode(void)
{
    switch (ui_state.ui_mode) {
        case UI_MODE_DRONE: return VT_DRONE;
        case UI_MODE_ARP:   return VT_ARP;
        case UI_MODE_DROP:  return VT_DROP;
        default:            return VT_SELECTED_TRACK;
    }
}

static voice_target_kind_t editor_voice_on_screen(void)
{
    return synth_ui_wireless_page_is_open() ? VT_LIVE : editor_voice_of_ui_mode();
}

static uint16_t editor_voice_patch(voice_target_kind_t voice, uint8_t layer, uint8_t track)
{
    switch (voice) {
        case VT_ARP:   return arp_get_patch();
        case VT_DROP:  return drop_get_patch(drop_get_focus());
        case VT_DRONE: return drone_get_patch();
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  return live_play_get_patch();
#endif
        default:       return sequencer_core_get_melodic_track_patch(layer, track);
    }
}

static bool editor_track_uses_layer_voice(uint8_t layer, uint8_t track)
{
    return sequencer_core_get_melodic_vp_source(layer, track) == SEQ_VP_SRC_LAYER;
}

#define EDITOR_BADGE_SIZE 4

static void editor_format_source_badge(uint8_t layer, uint8_t track, seq_vp_group_t group,
                                       char out[EDITOR_BADGE_SIZE])
{
    const bool edited = sequencer_core_melodic_group_authored(layer, track, group);
    const bool from_layer = editor_track_uses_layer_voice(layer, track);
    out[0] = edited ? '>' : 'P';
    out[1] = from_layer ? 'L' : 'T';
    out[2] = '\0';
}

static void preview_filter_on_single_voice(voice_target_kind_t voice, const seq_filter_t *f)
{
    switch (voice) {
        case VT_ARP:   arp_preview_filter(f);                    break;
        case VT_DROP:  drop_preview_filter(drop_get_focus(), f); break;
        case VT_DRONE: drone_preview_filter(f);                  break;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  live_play_preview_filter(f);              break;
#endif
        default: break;
    }
}

static gpopup_t s_adsr_popup;
static bool     s_adsr_popup_inited = false;

enum {
    ADSR_POINT_ORIGIN      = GPOPUP_POINT_ORIGIN,
    ADSR_POINT_ATTACK_END  = GPOPUP_POINT_ATTACK,
    ADSR_POINT_DECAY_END   = GPOPUP_POINT_SUSTAIN,
    ADSR_POINT_RELEASE_END = GPOPUP_POINT_RELEASE,
    ADSR_POINT_COUNT       = GPOPUP_ENVELOPE_POINTS,
};

static voice_target_kind_t s_adsr_voice = VT_SELECTED_TRACK;
uint8_t ui_adsr_layer = 0;
uint8_t ui_adsr_track = 0;

static uint8_t s_adsr_eg_index = SEQ_EG0;
static uint8_t s_adsr_eg_type = ENVELOPE_NORMAL;
static bool    s_adsr_store_env_on_leave = false;
static bool    s_adsr_env_previewed = false;

#define ADSR_RANGE_SHORT_MS 2000u
#define ADSR_RANGE_LONG_MS  15000u
static bool s_adsr_long_range = false;

#define ADSR_TYPE_FLASH_MS 1200u
static TickType_t s_adsr_type_flash_until = 0;

#define ADSR_LIVE_APPLY_INTERVAL_MS 200u
typedef struct {
    bool       pending;
    TickType_t last_apply;
} live_apply_t;
typedef enum { APPLY_THROTTLED, APPLY_NOW } apply_when_t;

typedef enum { EDITS_POINTS, EDITS_AMP, EDITS_SWING, EDITS_DEPTH } encoder_edits_t;

typedef struct {
    encoder_edits_t edits;
    seq_eg_target_t depth_target;
} adsr_encoder_t;

static adsr_encoder_t s_adsr_encoder = { .edits = EDITS_POINTS };

static float        s_adsr_amp_edit = 1.0f;
static float        s_adsr_amp_at_open = 1.0f;
static live_apply_t s_adsr_amp_live;
static bool         s_adsr_amp_applied = false;

static uint8_t      s_adsr_swing_edit = 0;
static uint8_t      s_adsr_swing_at_open = 0;
static live_apply_t s_adsr_swing_live;

static float s_adsr_depths[2][SEQ_EG_TARGET_COUNT];
static bool  s_adsr_depths_dirty = false;
static bool  s_adsr_depths_previewed = false;
_Static_assert(sizeof(s_adsr_depths) == sizeof(((seq_filter_t *)0)->eg_depth),
               "s_adsr_depths is copied to and from seq_filter_t.eg_depth");

static const char *const s_depth_target_name[SEQ_EG_TARGET_COUNT] =
    { "PIT", "CUT", "DRV", "MIX", "SCN" };
static const char *const s_depth_target_hint[SEQ_EG_TARGET_COUNT] =
    { "Pit", "Cut", "Drv", "Mix", "Scn" };

#define EG_TYPE_COUNT (ENVELOPE_TRUE_EXPONENTIAL + 1u)

static const char *adsr_eg_type_code(uint8_t eg_type)
{
    switch (eg_type % EG_TYPE_COUNT) {
        case ENVELOPE_LINEAR:           return "LIN";
        case ENVELOPE_DX7:              return "DX7";
        case ENVELOPE_TRUE_EXPONENTIAL: return "EXP";
        default:                        return "NRM";
    }
}

static const char *adsr_eg_type_name(uint8_t eg_type)
{
    switch (eg_type % EG_TYPE_COUNT) {
        case ENVELOPE_LINEAR:           return "LINEAR";
        case ENVELOPE_DX7:              return "DX7";
        case ENVELOPE_TRUE_EXPONENTIAL: return "TRUE EXP";
        default:                        return "NORMAL";
    }
}

static bool adsr_type_flash_active(void)
{
    return (int32_t)(s_adsr_type_flash_until - xTaskGetTickCount()) > 0;
}

static float adsr_segment_level(float v0, float v1, float t)
{
    return eg_shape_eval(s_adsr_eg_type, v0, v1, t);
}

#define ADSR_LONG_LOG_CURVE 9.0f

static float adsr_long_log_span(void)
{
    static float s_span = 0.0f;
    if (s_span == 0.0f) s_span = logf(1.0f + ADSR_LONG_LOG_CURVE);
    return s_span;
}

static uint32_t adsr_x_to_ms(float x)
{
    x = SEQ_CLAMP_F32(x, 0.0f, 1.0f);
    if (!s_adsr_long_range) {
        return (uint32_t)(x * (float)ADSR_RANGE_SHORT_MS + 0.5f);
    }
    float fraction = (expf(x * adsr_long_log_span()) - 1.0f) / ADSR_LONG_LOG_CURVE;
    return (uint32_t)(fraction * (float)ADSR_RANGE_LONG_MS + 0.5f);
}

static float adsr_ms_to_x(uint32_t ms)
{
    if (!s_adsr_long_range) {
        float x = (float)ms / (float)ADSR_RANGE_SHORT_MS;
        return x > 1.0f ? 1.0f : x;
    }
    float fraction = (float)ms / (float)ADSR_RANGE_LONG_MS;
    fraction = SEQ_CLAMP_F32(fraction, 0.0f, 1.0f);
    return logf(1.0f + ADSR_LONG_LOG_CURVE * fraction) / adsr_long_log_span();
}

static float adsr_range_ms(void)
{
    return s_adsr_long_range ? (float)ADSR_RANGE_LONG_MS : (float)ADSR_RANGE_SHORT_MS;
}

static uint32_t segment_ms(uint32_t start_ms, uint32_t end_ms)
{
    return (end_ms > start_ms) ? (end_ms - start_ms) : 0;
}

static void adsr_fit_min_gap_to_range(void)
{
    graph_popup_set_min_x_gap(&s_adsr_popup, adsr_ms_to_x(VOICE_ENV_ATTACK_MIN_MS));
}

static const struct {
    float ratio;
    float min_ms;
} s_adsr_time_detent[ADSR_POINT_COUNT] = {
    [ADSR_POINT_ORIGIN]      = { 1.08f, 1.0f },
    [ADSR_POINT_ATTACK_END]  = { 1.04f, 1.0f },
    [ADSR_POINT_DECAY_END]   = { 1.08f, 1.0f },
    [ADSR_POINT_RELEASE_END] = { 1.10f, 2.0f },
};

static float adsr_step_point_x(uint8_t point, float x, long detents)
{
    uint32_t start_ms = 0;
    if (point > 0 && point <= s_adsr_popup.num_points) {
        start_ms = adsr_x_to_ms(s_adsr_popup.points[point - 1].x);
    }
    float duration_ms = (float)segment_ms(start_ms, adsr_x_to_ms(x));

    const float ratio  = s_adsr_time_detent[point % ADSR_POINT_COUNT].ratio;
    const float min_ms = s_adsr_time_detent[point % ADSR_POINT_COUNT].min_ms;
    for (; detents > 0; --detents) {
        duration_ms = fmaxf(duration_ms * ratio, duration_ms + min_ms);
    }
    for (; detents < 0; ++detents) {
        duration_ms = fminf(duration_ms / ratio, duration_ms - min_ms);
    }
    duration_ms = fmaxf(duration_ms, 0.0f);

    float end_ms = fminf((float)start_ms + duration_ms, adsr_range_ms());
    return adsr_ms_to_x((uint32_t)(end_ms + 0.5f));
}

static void adsr_set_points_without_cursor_snap(const gpopup_point_t *points, uint8_t count)
{
    const uint8_t cursor = s_adsr_popup.cursor;
    graph_popup_set_points(&s_adsr_popup, points, count);
    s_adsr_popup.cursor = cursor;
}

#if CONFIG_SEQ_ADSR_EXPLICIT_DECAY
#define ADSR_DECAY_IS_DERIVED false
static void adsr_derive_decay(void) {}
#else
#define ADSR_DECAY_IS_DERIVED true
#define DECAY_BASE_MS                120.0f
#define DECAY_MS_PER_ATTACK_MS       0.5f
#define DECAY_EXTRA_MS_TO_SILENCE    400.0f
#define DECAY_MIN_MS                 20.0f
#define DECAY_MAX_MS                 2000.0f

static uint32_t adsr_derived_decay_ms(uint32_t attack_ms, float sustain)
{
    sustain = SEQ_CLAMP_F32(sustain, 0.0f, 1.0f);
    float decay_ms = DECAY_BASE_MS
                   + (float)attack_ms * DECAY_MS_PER_ATTACK_MS
                   + (1.0f - sustain) * DECAY_EXTRA_MS_TO_SILENCE;
    return (uint32_t)(SEQ_CLAMP_F32(decay_ms, DECAY_MIN_MS, DECAY_MAX_MS) + 0.5f);
}

static void adsr_derive_decay(void)
{
    gpopup_point_t pts[GPOPUP_MAX_POINTS];
    uint8_t n = graph_popup_get_points(&s_adsr_popup, pts, GPOPUP_MAX_POINTS);
    if (n < ADSR_POINT_COUNT) return;

    uint32_t attack_ms = adsr_x_to_ms(pts[ADSR_POINT_ATTACK_END].x);
    uint32_t decay_ms  = adsr_derived_decay_ms(attack_ms, pts[ADSR_POINT_DECAY_END].y);
    pts[ADSR_POINT_DECAY_END].x = adsr_ms_to_x(attack_ms + decay_ms);
    adsr_set_points_without_cursor_snap(pts, n);
}
#endif

static void adsr_popup_ensure_init(void)
{
    if (s_adsr_popup_inited) return;
    graph_popup_init(&s_adsr_popup, 0, ENV_TOPBAR_H, DISPLAY_WIDTH, DISPLAY_HEIGHT - ENV_TOPBAR_H);
    graph_popup_set_style(&s_adsr_popup, GPOPUP_STYLE_ADSR);
    adsr_fit_min_gap_to_range();
    graph_popup_set_shape(&s_adsr_popup, adsr_segment_level);
    graph_popup_set_step_x(&s_adsr_popup, adsr_step_point_x);
    graph_popup_set_sustain_x_locked(&s_adsr_popup, ADSR_DECAY_IS_DERIVED);
    s_adsr_popup_inited = true;
}

static void adsr_update_ticks(void)
{
    static const uint32_t short_range_ms[] = { 0, 500, 1000, 1500, 2000 };
    static const uint32_t long_range_ms[]  = { 0, 100, 500, 1000, 5000, 15000 };
    const uint32_t *ticks_ms = s_adsr_long_range ? long_range_ms : short_range_ms;
    const uint8_t   count    = s_adsr_long_range ? sizeof(long_range_ms) / sizeof(long_range_ms[0])
                                                 : sizeof(short_range_ms) / sizeof(short_range_ms[0]);
    float ticks_x[GPOPUP_MAX_POINTS];
    for (uint8_t i = 0; i < count; ++i) ticks_x[i] = adsr_ms_to_x(ticks_ms[i]);
    graph_popup_set_ticks(&s_adsr_popup, ticks_x, count);
}

static void adsr_set_range_and_ticks(bool long_range)
{
    s_adsr_long_range = long_range;
    adsr_update_ticks();
}

bool synth_ui_adsr_is_active(void)
{
    return graph_popup_is_active(&s_adsr_popup);
}

static bool adsr_is_on_melodic_or_drum_row(void)
{
    return s_adsr_voice == VT_SELECTED_TRACK;
}

static bool adsr_read_envelope(seq_env_t *env, uint8_t eg_index)
{
    const bool eg1 = eg_index == SEQ_EG1;
    switch (s_adsr_voice) {
        case VT_DRONE:
            (eg1 ? drone_get_eg1 : drone_get_eg0)(env);
            return true;
        case VT_ARP:
            (eg1 ? arp_get_eg1 : arp_get_eg0)(env);
            return true;
        case VT_DROP:
            (eg1 ? drop_get_eg1 : drop_get_eg0)(drop_get_focus(), env);
            return true;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:
            (eg1 ? live_play_get_eg1 : live_play_get_eg0)(env);
            return true;
#endif
        default:
            return (eg1 ? sequencer_core_get_melodic_eg1
                        : sequencer_core_get_melodic_eg0)(ui_adsr_layer, ui_adsr_track, env);
    }
}

static void adsr_store_envelope(const seq_env_t *env, uint8_t eg_index)
{
    const bool eg1 = eg_index == SEQ_EG1;
    switch (s_adsr_voice) {
        case VT_DRONE:
            (eg1 ? drone_set_eg1 : drone_set_eg0)(env);
            break;
        case VT_ARP:
            (eg1 ? arp_set_eg1 : arp_set_eg0)(env);
            break;
        case VT_DROP:
            (eg1 ? drop_set_eg1 : drop_set_eg0)(drop_get_focus(), env);
            break;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:
            (eg1 ? live_play_set_eg1 : live_play_set_eg0)(env);
            break;
#endif
        default:
            (eg1 ? sequencer_core_set_melodic_eg1
                 : sequencer_core_set_melodic_eg0)(ui_adsr_layer, ui_adsr_track, env);
            break;
    }
}

static void adsr_preview_envelope(const seq_env_t *env)
{
    const bool eg1 = s_adsr_eg_index == SEQ_EG1;
    switch (s_adsr_voice) {
        case VT_DRONE:
            (eg1 ? drone_preview_eg1 : drone_preview_eg0)(env);
            break;
        case VT_ARP:
            (eg1 ? arp_preview_eg1 : arp_preview_eg0)(env);
            break;
        case VT_DROP:
            (eg1 ? drop_preview_eg1 : drop_preview_eg0)(drop_get_focus(), env);
            break;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:
            (eg1 ? live_play_preview_eg1 : live_play_preview_eg0)(env);
            break;
#endif
        default: {
            uint8_t sharing_tracks[SEQ_MAX_TRACKS];
            uint8_t n = sequencer_core_tracks_sharing_vp(ui_adsr_layer, ui_adsr_track, sharing_tracks);
            for (uint8_t i = 0; i < n; ++i) {
                (eg1 ? sequencer_core_preview_melodic_eg1
                     : sequencer_core_preview_melodic_eg0)(ui_adsr_layer, sharing_tracks[i], env);
            }
            break;
        }
    }
}

static bool adsr_read_filter(seq_filter_t *f)
{
    if (adsr_is_on_melodic_or_drum_row()) {
        return sequencer_core_get_melodic_filter(ui_adsr_layer, ui_adsr_track, f);
    }
    return vt_get_filter(s_adsr_voice, f);
}

static void adsr_store_filter(const seq_filter_t *f)
{
    if (adsr_is_on_melodic_or_drum_row()) {
        sequencer_core_set_melodic_filter(ui_adsr_layer, ui_adsr_track, f);
    } else {
        vt_set_filter(s_adsr_voice, f);
    }
}

typedef enum { DEPTHS_STORED, DEPTHS_EDITED } depths_source_t;

static void adsr_preview_depths(depths_source_t depths)
{
    seq_filter_t f;
    if (!adsr_is_on_melodic_or_drum_row()) {
        if (!vt_get_filter(s_adsr_voice, &f)) return;
        if (depths == DEPTHS_EDITED) memcpy(f.eg_depth, s_adsr_depths, sizeof(f.eg_depth));
        preview_filter_on_single_voice(s_adsr_voice, &f);
        return;
    }
    uint8_t sharing_tracks[SEQ_MAX_TRACKS];
    uint8_t n = sequencer_core_tracks_sharing_vp(ui_adsr_layer, ui_adsr_track, sharing_tracks);
    for (uint8_t i = 0; i < n; ++i) {
        if (!sequencer_core_get_melodic_filter(ui_adsr_layer, sharing_tracks[i], &f)) continue;
        if (depths == DEPTHS_EDITED) memcpy(f.eg_depth, s_adsr_depths, sizeof(f.eg_depth));
        sequencer_core_preview_melodic_filter(ui_adsr_layer, sharing_tracks[i], &f);
    }
}

static void adsr_seed_points(const seq_env_t *env)
{
    const uint32_t attack_end_ms  = env->attack_ms;
    const uint32_t decay_end_ms   = attack_end_ms + env->decay_ms;
    const uint32_t release_end_ms = decay_end_ms + env->release_ms;
    const float    sustain        = (float)env->sustain_pct / 100.0f;

    const gpopup_point_t pts[ADSR_POINT_COUNT] = {
        [ADSR_POINT_ORIGIN]      = { 0.0f, 0.0f },
        [ADSR_POINT_ATTACK_END]  = { adsr_ms_to_x(attack_end_ms), 1.0f },
        [ADSR_POINT_DECAY_END]   = { adsr_ms_to_x(decay_end_ms), sustain },
        [ADSR_POINT_RELEASE_END] = { adsr_ms_to_x(release_end_ms), 0.0f },
    };
    graph_popup_set_points(&s_adsr_popup, pts, ADSR_POINT_COUNT);
    adsr_derive_decay();
}

static void adsr_load_envelope(uint8_t eg_index)
{
    s_adsr_eg_index = eg_index;

    seq_env_t env;
    if (!adsr_read_envelope(&env, eg_index)) {
        env = (eg_index == SEQ_EG1) ? seq_default_melodic_eg1() : seq_default_melodic_eg0();
    }
    s_adsr_eg_type = env.eg_type;
    const uint32_t total_ms = env.attack_ms + env.decay_ms + env.release_ms;
    adsr_set_range_and_ticks(total_ms >= ADSR_RANGE_SHORT_MS);
    adsr_seed_points(&env);
    s_adsr_store_env_on_leave = false;
}

static bool adsr_amp_is_editable(void)
{
    return s_adsr_voice == VT_DRONE || s_adsr_voice == VT_LIVE;
}

static void adsr_load_amp(void)
{
    s_adsr_amp_edit         = adsr_is_on_melodic_or_drum_row() ? 1.0f : vt_get_level(s_adsr_voice);
    s_adsr_amp_at_open      = s_adsr_amp_edit;
    s_adsr_amp_applied      = false;
    s_adsr_amp_live.pending = false;
}

static void adsr_load_swing(void)
{
    s_adsr_swing_edit         = sequencer_core_get_layer_swing_pct(ui_adsr_layer);
    s_adsr_swing_at_open      = s_adsr_swing_edit;
    s_adsr_swing_live.pending = false;
}

static void adsr_load_depths(void)
{
    seq_filter_t f;
    if (adsr_read_filter(&f)) {
        memcpy(s_adsr_depths, f.eg_depth, sizeof(s_adsr_depths));
    } else {
        memset(s_adsr_depths, 0, sizeof(s_adsr_depths));
    }
    s_adsr_depths_dirty = false;
}

static const uint8_t s_voice_log_code[] = {
    [VT_SELECTED_TRACK] = 0,
    [VT_DRONE]          = 1,
    [VT_ARP]            = 2,
    [VT_LIVE]           = 4,
    [VT_DROP]           = 5,
};

void synth_ui_adsr_open(void)
{
    adsr_popup_ensure_init();

    s_adsr_voice  = editor_voice_on_screen();
    ui_adsr_layer = ui_state.active_layer_idx;
    ui_adsr_track = ui_state.selected_track;

    adsr_load_envelope(SEQ_EG0);
    adsr_load_amp();
    adsr_load_swing();
    adsr_load_depths();
    s_adsr_encoder = (adsr_encoder_t){ .edits = EDITS_POINTS };
    s_adsr_type_flash_until = 0;
    s_adsr_env_previewed    = false;
    s_adsr_depths_previewed = false;

    graph_popup_open(&s_adsr_popup, GPOPUP_MODE_EDIT, NULL);
    graph_popup_set_style(&s_adsr_popup, GPOPUP_STYLE_ADSR);
    ui_force_redraw = true;
    ESP_LOGI(TAG, "graph editor open: target=%d L%u T%u range=%s amp=%.2f",
             (int)s_voice_log_code[s_adsr_voice], ui_adsr_layer + 1u, ui_adsr_track + 1u,
             s_adsr_long_range ? "LONG" : "SHORT", (double)s_adsr_amp_edit);
}

static bool adsr_points_to_env(seq_env_t *env)
{
    gpopup_point_t pts[GPOPUP_MAX_POINTS];
    uint8_t n = graph_popup_get_points(&s_adsr_popup, pts, GPOPUP_MAX_POINTS);
    if (n < ADSR_POINT_COUNT) return false;

    const uint32_t attack_end_ms  = adsr_x_to_ms(pts[ADSR_POINT_ATTACK_END].x);
    const uint32_t decay_end_ms   = adsr_x_to_ms(pts[ADSR_POINT_DECAY_END].x);
    const uint32_t release_end_ms = adsr_x_to_ms(pts[ADSR_POINT_RELEASE_END].x);

    env->attack_ms   = SEQ_CLAMP_U32(attack_end_ms, VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    env->decay_ms    = segment_ms(attack_end_ms, decay_end_ms);
    env->release_ms  = segment_ms(decay_end_ms, release_end_ms);
    env->sustain_pct = (uint8_t)(pts[ADSR_POINT_DECAY_END].y * 100.0f + 0.5f);
    env->eg_type     = s_adsr_eg_type;
    return true;
}

static bool adsr_edited_envelope(seq_env_t *env)
{
    return adsr_read_envelope(env, s_adsr_eg_index) && adsr_points_to_env(env);
}

static void adsr_store_edited_envelope(void)
{
    seq_env_t env;
    if (adsr_edited_envelope(&env)) adsr_store_envelope(&env, s_adsr_eg_index);
}

static void adsr_preview_edited_envelope(void)
{
    seq_env_t env;
    if (!adsr_edited_envelope(&env)) return;
    adsr_preview_envelope(&env);
    s_adsr_env_previewed = true;
}

static void adsr_store_edited_depths(void)
{
    seq_filter_t f;
    if (adsr_read_filter(&f)) {
        memcpy(f.eg_depth, s_adsr_depths, sizeof(f.eg_depth));
        adsr_store_filter(&f);
    }
    s_adsr_depths_dirty = false;
}

static void adsr_preview_edited_depths(void)
{
    adsr_preview_depths(DEPTHS_EDITED);
    s_adsr_depths_previewed = true;
}

static void cancel_live_apply_if_closed(live_apply_t *live)
{
    if (live->pending && !graph_popup_is_active(&s_adsr_popup)) live->pending = false;
}

static bool live_apply_interval_passed(const live_apply_t *live)
{
    const int32_t elapsed = (int32_t)(xTaskGetTickCount() - live->last_apply);
    return elapsed >= (int32_t)pdMS_TO_TICKS(ADSR_LIVE_APPLY_INTERVAL_MS);
}

static bool take_due_live_apply(live_apply_t *live, apply_when_t when)
{
    cancel_live_apply_if_closed(live);
    if (!live->pending) return false;
    if (when == APPLY_THROTTLED && !live_apply_interval_passed(live)) return false;
    live->last_apply = xTaskGetTickCount();
    live->pending    = false;
    return true;
}

static void adsr_store_amp(float amp)
{
    if (!adsr_is_on_melodic_or_drum_row()) vt_set_level(s_adsr_voice, amp);
}

static void adsr_apply_amp_throttled(void)
{
    if (!take_due_live_apply(&s_adsr_amp_live, APPLY_THROTTLED)) return;
    s_adsr_amp_applied = true;
    adsr_store_amp(s_adsr_amp_edit);
}

static void adsr_apply_swing(apply_when_t when)
{
    if (!take_due_live_apply(&s_adsr_swing_live, when)) return;
    sequencer_core_set_layer_swing_pct(ui_adsr_layer, s_adsr_swing_edit);
}

static bool adsr_swing_is_editable(void)
{
    return adsr_is_on_melodic_or_drum_row() && s_adsr_eg_index == SEQ_EG0 &&
           editor_track_uses_layer_voice(ui_adsr_layer, ui_adsr_track);
}

static bool adsr_scan_depth_is_editable(void)
{
    return sequencer_core_is_wavetable_patch(
        editor_voice_patch(s_adsr_voice, ui_adsr_layer, ui_adsr_track));
}

static adsr_encoder_t encoder_edit_after_depth(seq_eg_target_t target)
{
    int next = target + 1;
    if (next == SEQ_EG_TARGET_SCAN && !adsr_scan_depth_is_editable()) next++;
    if (next >= SEQ_EG_TARGET_COUNT) return (adsr_encoder_t){ .edits = EDITS_POINTS };
    return (adsr_encoder_t){ EDITS_DEPTH, (seq_eg_target_t)next };
}

static bool adsr_leave_unavailable_scan_depth(void)
{
    if (s_adsr_encoder.depth_target != SEQ_EG_TARGET_SCAN || adsr_scan_depth_is_editable()) {
        return false;
    }
    s_adsr_encoder.depth_target = SEQ_EG_TARGET_PITCH;
    ui_force_redraw = true;
    return true;
}

static void adsr_revert_amp(void)
{
    s_adsr_amp_live.pending = false;
    if (!s_adsr_amp_applied) return;
    adsr_store_amp(s_adsr_amp_at_open);
    s_adsr_amp_applied = false;
}

static void adsr_revert_swing(void)
{
    s_adsr_swing_live.pending = false;
    if (s_adsr_swing_edit == s_adsr_swing_at_open) return;
    s_adsr_swing_edit = s_adsr_swing_at_open;
    sequencer_core_set_layer_swing_pct(ui_adsr_layer, s_adsr_swing_at_open);
}

static void adsr_preview_stored_envelope(void)
{
    seq_env_t env;
    if (adsr_read_envelope(&env, s_adsr_eg_index)) adsr_preview_envelope(&env);
}

static void adsr_revert_row_previews(void)
{
    const bool envelope_is_from_patch =
        !sequencer_core_melodic_eg_authored(ui_adsr_layer, ui_adsr_track, s_adsr_eg_index);
    const bool depths_are_from_patch =
        !sequencer_core_melodic_filter_authored(ui_adsr_layer, ui_adsr_track);

    if ((s_adsr_env_previewed && envelope_is_from_patch) ||
        (s_adsr_depths_previewed && depths_are_from_patch)) {
        sequencer_core_reload_layer_synth(ui_adsr_layer);
        return;
    }
    if (s_adsr_env_previewed) adsr_preview_stored_envelope();
    if (s_adsr_depths_previewed) adsr_preview_depths(DEPTHS_STORED);
}

static void adsr_revert_previews(void)
{
    if (!s_adsr_env_previewed && !s_adsr_depths_previewed) return;

    if (adsr_is_on_melodic_or_drum_row()) {
        adsr_revert_row_previews();
    } else {
        if (s_adsr_depths_previewed) adsr_preview_depths(DEPTHS_STORED);
        if (s_adsr_env_previewed) adsr_preview_stored_envelope();
    }
    s_adsr_env_previewed    = false;
    s_adsr_depths_previewed = false;
    sequencer_core_end_melodic_preview();
}

static void adsr_revert_live_edits(void)
{
    adsr_revert_amp();
    adsr_revert_swing();
    adsr_revert_previews();
}

static void adsr_commit_edits(void)
{
    if (s_adsr_store_env_on_leave) adsr_store_edited_envelope();
    adsr_store_amp(s_adsr_amp_edit);
    if (adsr_is_on_melodic_or_drum_row()) adsr_apply_swing(APPLY_NOW);
    if (s_adsr_depths_dirty) adsr_store_edited_depths();
    s_adsr_encoder = (adsr_encoder_t){ .edits = EDITS_POINTS };
    sequencer_core_end_melodic_preview();
}

static void adsr_rescale_to_range(bool long_range)
{
    if (s_adsr_long_range == long_range) return;

    gpopup_point_t pts[GPOPUP_MAX_POINTS];
    uint8_t n = graph_popup_get_points(&s_adsr_popup, pts, GPOPUP_MAX_POINTS);
    uint32_t ms[GPOPUP_MAX_POINTS];
    for (uint8_t i = 0; i < n; ++i) ms[i] = adsr_x_to_ms(pts[i].x);

    adsr_set_range_and_ticks(long_range);
    adsr_fit_min_gap_to_range();

    for (uint8_t i = 0; i < n; ++i) pts[i].x = adsr_ms_to_x(ms[i]);
    adsr_set_points_without_cursor_snap(pts, n);

    ESP_LOGI(TAG, "graph range -> %s", long_range ? "LONG(15s)" : "SHORT(2s)");
}

#define ADSR_RETURN_TO_SHORT_MS 1700u
_Static_assert(ADSR_RETURN_TO_SHORT_MS < ADSR_RANGE_SHORT_MS, "the two ranges need hysteresis");

static void adsr_fit_range(void)
{
    if (!graph_popup_is_active(&s_adsr_popup)) return;
    gpopup_point_t pts[GPOPUP_MAX_POINTS];
    uint8_t n = graph_popup_get_points(&s_adsr_popup, pts, GPOPUP_MAX_POINTS);
    if (n < ADSR_POINT_COUNT) return;

    const uint32_t total_ms = adsr_x_to_ms(pts[ADSR_POINT_RELEASE_END].x);
    if (total_ms >= ADSR_RANGE_SHORT_MS) {
        adsr_rescale_to_range(true);
    } else if (total_ms <= ADSR_RETURN_TO_SHORT_MS) {
        adsr_rescale_to_range(false);
    }
}

static adsr_encoder_t adsr_next_encoder_edit(void)
{
    const adsr_encoder_t now = s_adsr_encoder;
    if (now.edits == EDITS_DEPTH) return encoder_edit_after_depth(now.depth_target);
    if (now.edits == EDITS_POINTS && s_adsr_eg_index == SEQ_EG0 && adsr_amp_is_editable()) {
        return (adsr_encoder_t){ .edits = EDITS_AMP };
    }
    if (now.edits != EDITS_SWING && adsr_swing_is_editable()) {
        return (adsr_encoder_t){ .edits = EDITS_SWING };
    }
    return (adsr_encoder_t){ EDITS_DEPTH, SEQ_EG_TARGET_PITCH };
}

static const char *encoder_edit_name(adsr_encoder_t encoder)
{
    switch (encoder.edits) {
        case EDITS_AMP:   return "AMP";
        case EDITS_SWING: return "SWG";
        case EDITS_DEPTH: return s_depth_target_name[encoder.depth_target];
        default:           return "OFF";
    }
}

static const char *encoder_edit_hint(adsr_encoder_t encoder)
{
    switch (encoder.edits) {
        case EDITS_AMP:   return "Amp";
        case EDITS_SWING: return "Swg";
        case EDITS_DEPTH: return s_depth_target_hint[encoder.depth_target];
        default:           return "Off";
    }
}

void synth_ui_adsr_cycle_encoder_edit(void)
{
    if (!graph_popup_is_active(&s_adsr_popup)) return;

    const adsr_encoder_t next = adsr_next_encoder_edit();
    if (s_adsr_encoder.edits == EDITS_SWING) adsr_apply_swing(APPLY_NOW);
    s_adsr_encoder = next;
    ui_force_redraw = true;
    ESP_LOGI(TAG, "graph topbar mode -> %s", encoder_edit_name(next));
}

const char *synth_ui_adsr_hint_button2(void)
{
    return encoder_edit_hint(adsr_next_encoder_edit());
}

static void adsr_toggle_eg_index(void)
{
    if (!graph_popup_is_active(&s_adsr_popup)) return;

    if (s_adsr_store_env_on_leave) adsr_store_edited_envelope();
    if (s_adsr_encoder.edits == EDITS_SWING) adsr_apply_swing(APPLY_NOW);
    s_adsr_encoder = (adsr_encoder_t){ .edits = EDITS_POINTS };
    adsr_load_envelope((s_adsr_eg_index == SEQ_EG0) ? SEQ_EG1 : SEQ_EG0);
    ui_force_redraw = true;
    ESP_LOGI(TAG, "graph eg index -> EG%u", s_adsr_eg_index);
}

static const struct {
    float rising;
    float falling;
} s_time_share_covering_99pct[EG_TYPE_COUNT] = {
    [ENVELOPE_NORMAL]           = { .rising = 0.94f, .falling = 0.94f },
    [ENVELOPE_LINEAR]           = { .rising = 0.99f, .falling = 0.99f },
    [ENVELOPE_DX7]              = { .rising = 0.94f, .falling = 0.54f },
    [ENVELOPE_TRUE_EXPONENTIAL] = { .rising = 0.54f, .falling = 0.54f },
};

static void adsr_keep_time_covering_99pct(uint8_t old_type, uint8_t new_type)
{
    gpopup_point_t pts[GPOPUP_MAX_POINTS];
    uint8_t n = graph_popup_get_points(&s_adsr_popup, pts, GPOPUP_MAX_POINTS);
    if (n < ADSR_POINT_COUNT) return;

    old_type %= EG_TYPE_COUNT;
    new_type %= EG_TYPE_COUNT;
    const float rising_stretch  = s_time_share_covering_99pct[old_type].rising
                                / s_time_share_covering_99pct[new_type].rising;
    const float falling_stretch = s_time_share_covering_99pct[old_type].falling
                                / s_time_share_covering_99pct[new_type].falling;

    const uint32_t old_attack_end_ms  = adsr_x_to_ms(pts[ADSR_POINT_ATTACK_END].x);
    const uint32_t old_decay_end_ms   = adsr_x_to_ms(pts[ADSR_POINT_DECAY_END].x);
    const uint32_t old_release_end_ms = adsr_x_to_ms(pts[ADSR_POINT_RELEASE_END].x);
    const uint32_t old_decay_ms       = segment_ms(old_attack_end_ms, old_decay_end_ms);
    const uint32_t old_release_ms     = segment_ms(old_decay_end_ms, old_release_end_ms);

    const float attack_ms  = fmaxf((float)old_attack_end_ms * rising_stretch,
                                   (float)VOICE_ENV_ATTACK_MIN_MS);
    const float decay_ms   = (float)old_decay_ms * falling_stretch;
    const float release_ms = (float)old_release_ms * falling_stretch;

    const float total_ms = attack_ms + decay_ms + release_ms;
    if (total_ms >= (float)ADSR_RANGE_SHORT_MS) adsr_rescale_to_range(true);

    const float attack_end_ms  = fminf(attack_ms, adsr_range_ms());
    const float decay_end_ms   = fminf(attack_end_ms + decay_ms, adsr_range_ms());
    const float release_end_ms = fminf(decay_end_ms + release_ms, adsr_range_ms());
    pts[ADSR_POINT_ATTACK_END].x  = adsr_ms_to_x((uint32_t)(attack_end_ms + 0.5f));
    pts[ADSR_POINT_DECAY_END].x   = adsr_ms_to_x((uint32_t)(decay_end_ms + 0.5f));
    pts[ADSR_POINT_RELEASE_END].x = adsr_ms_to_x((uint32_t)(release_end_ms + 0.5f));
    adsr_set_points_without_cursor_snap(pts, n);

    adsr_derive_decay();
    adsr_fit_range();
}

void synth_ui_adsr_cycle_eg_type(void)
{
    if (!graph_popup_is_active(&s_adsr_popup)) return;

    const uint8_t old_type = s_adsr_eg_type;
    s_adsr_eg_type = (uint8_t)((s_adsr_eg_type + 1u) % EG_TYPE_COUNT);
    adsr_keep_time_covering_99pct(old_type, s_adsr_eg_type);
    s_adsr_store_env_on_leave = true;
    adsr_preview_edited_envelope();
    s_adsr_type_flash_until = xTaskGetTickCount() + pdMS_TO_TICKS(ADSR_TYPE_FLASH_MS);
    ui_force_redraw = true;
    ESP_LOGI(TAG, "graph EG%u type -> %s(%u) (preview)", s_adsr_eg_index,
             adsr_eg_type_code(s_adsr_eg_type), (unsigned)s_adsr_eg_type);
}

static void adsr_depths_edited(void)
{
    s_adsr_depths_dirty = true;
    adsr_preview_edited_depths();
    ui_force_redraw = true;
}

void synth_ui_adsr_flip_depth_polarity(void)
{
    if (!graph_popup_is_active(&s_adsr_popup)) return;
    if (s_adsr_encoder.edits != EDITS_DEPTH) return;
    if (adsr_leave_unavailable_scan_depth()) return;

    const seq_eg_target_t target = s_adsr_encoder.depth_target;
    float *depth = &s_adsr_depths[s_adsr_eg_index][target];
    if (*depth == 0.0f) return;
    *depth = -*depth;
    adsr_depths_edited();
    ESP_LOGI(TAG, "EG%u %s depth -> %+.2f", s_adsr_eg_index,
             s_depth_target_name[target], (double)*depth);
}

static int32_t pitch_depth_step_centioctaves(int32_t magnitude, bool away_from_zero)
{
    const int32_t range_entered = away_from_zero ? magnitude : magnitude - 1;
    if (range_entered < 20)  return 1;
    if (range_entered < 100) return 5;
    return 25;
}

static float adsr_step_pitch_depth(float octaves, int direction)
{
    const int32_t centioctaves    = (int32_t)lroundf(octaves * 100.0f);
    const int32_t magnitude       = (centioctaves < 0) ? -centioctaves : centioctaves;
    const bool    away_from_zero  = centioctaves == 0 || (centioctaves > 0) == (direction > 0);
    const int32_t step            = pitch_depth_step_centioctaves(magnitude, away_from_zero);
    const float   turned          = (float)(centioctaves + direction * step);
    const int32_t steps_from_zero = (int32_t)lroundf(turned / (float)step);
    return (float)(steps_from_zero * step) / 100.0f;
}

static float adsr_turn_pitch_depth(float octaves, long detents, float max_octaves)
{
    const int direction = (detents > 0) ? 1 : -1;
    for (; detents != 0; detents -= direction) {
        octaves = SEQ_CLAMP_F32(adsr_step_pitch_depth(octaves, direction),
                                -max_octaves, max_octaves);
    }
    return octaves;
}

static float adsr_turn_fixed_step_depth(float depth, long detents, seq_eg_target_t target)
{
    const bool  in_octaves = target != SEQ_EG_TARGET_MIX && target != SEQ_EG_TARGET_SCAN;
    const float step       = in_octaves ? 0.25f : 0.05f;
    return roundf((depth + (float)detents * step) / step) * step;
}

static void adsr_turn_depth(long detents)
{
    if (adsr_leave_unavailable_scan_depth()) return;

    const seq_eg_target_t target = s_adsr_encoder.depth_target;
    const float max_depth = seq_eg_depth_max(target);
    float depth = s_adsr_depths[s_adsr_eg_index][target];
    if (target == SEQ_EG_TARGET_PITCH) {
        depth = adsr_turn_pitch_depth(depth, detents, max_depth);
    } else {
        depth = adsr_turn_fixed_step_depth(depth, detents, target);
    }
    s_adsr_depths[s_adsr_eg_index][target] = SEQ_CLAMP_F32(depth, -max_depth, max_depth);
    adsr_depths_edited();
}

static void adsr_turn_swing(long detents)
{
    s_adsr_swing_edit = ui_swing_step(s_adsr_swing_edit, (int)detents);
    s_adsr_swing_live.pending = true;
    adsr_apply_swing(APPLY_THROTTLED);
    ui_force_redraw = true;
}

#define ADSR_AMP_STEP 0.05f

static void adsr_turn_amp(long detents)
{
    s_adsr_amp_edit = SEQ_CLAMP_F32(s_adsr_amp_edit + (float)detents * ADSR_AMP_STEP, 0.0f, 1.0f);
    s_adsr_amp_live.pending = true;
    adsr_apply_amp_throttled();
    ui_force_redraw = true;
}

static void adsr_turn_points(long detents)
{
    s_adsr_store_env_on_leave = true;
    const bool moves_point = s_adsr_popup.editing_value;
    graph_popup_handle_encoder(&s_adsr_popup, detents);
    adsr_derive_decay();
    adsr_fit_range();
    if (moves_point) adsr_preview_edited_envelope();
}

bool synth_ui_adsr_handle_encoder(long delta)
{
    if (!graph_popup_is_active(&s_adsr_popup)) return false;

    switch (s_adsr_encoder.edits) {
        case EDITS_POINTS: adsr_turn_points(delta); break;
        case EDITS_AMP:    adsr_turn_amp(delta);    break;
        case EDITS_SWING:  adsr_turn_swing(delta);  break;
        case EDITS_DEPTH:  adsr_turn_depth(delta);  break;
    }
    return true;
}

static void adsr_cancel(void)
{
    ESP_LOGI(TAG, "graph popup cancelled (restoring stored state)");
    adsr_revert_live_edits();
    graph_popup_close(&s_adsr_popup);
}

bool synth_ui_adsr_handle_button(bool is_long)
{
    if (!graph_popup_is_active(&s_adsr_popup)) return false;

    if (s_adsr_encoder.edits != EDITS_POINTS) {
        if (s_adsr_encoder.edits == EDITS_SWING) adsr_apply_swing(APPLY_NOW);
        s_adsr_encoder = (adsr_encoder_t){ .edits = EDITS_POINTS };
        ui_force_redraw = true;
        return true;
    }

    if (is_long) {
        adsr_cancel();
    } else {
        graph_popup_handle_button(&s_adsr_popup);
    }
    return true;
}

bool synth_ui_adsr_close_commit(void)
{
    if (!graph_popup_is_active(&s_adsr_popup)) return false;
    ESP_LOGI(TAG, "graph editor close (commit envelope)");
    adsr_commit_edits();
    graph_popup_close(&s_adsr_popup);
    ui_force_redraw = true;
    return true;
}

bool                  ui_filter_editor_open = false;
static filter_graph_t s_fgraph;
static seq_filter_t   s_filter_edit;
static bool           s_filter_edited = false;

static float filter_hz_to_norm(float hz)
{
    hz = SEQ_CLAMP_F32(hz, FGRAPH_CUTOFF_HZ_MIN, FGRAPH_CUTOFF_HZ_MAX);
    return log2f(hz / FGRAPH_CUTOFF_HZ_MIN) / FGRAPH_CUTOFF_OCTAVES;
}

static float filter_norm_to_hz(float norm)
{
    return FGRAPH_CUTOFF_HZ_MIN *
           powf(FGRAPH_CUTOFF_HZ_MAX / FGRAPH_CUTOFF_HZ_MIN,
                SEQ_CLAMP_F32(norm, 0.0f, 1.0f));
}

static float filter_q_to_norm(float q)
{
    float norm = (q - FGRAPH_RES_MIN) / (FGRAPH_RES_MAX - FGRAPH_RES_MIN);
    return SEQ_CLAMP_F32(norm, 0.0f, 1.0f);
}

static float filter_norm_to_q(float norm)
{
    return FGRAPH_RES_MIN + SEQ_CLAMP_F32(norm, 0.0f, 1.0f) *
           (FGRAPH_RES_MAX - FGRAPH_RES_MIN);
}

#define KS_DETENTS_PER_DECAY_DOUBLING 6
enum {
    KS_DETENT_UNAUTHORED = 0,
    KS_DETENT_MIN,
    KS_DETENT_MAX_LOSSY = 60,
    KS_DETENT_LOSSLESS,
};

static int ks_feedback_to_detent(float feedback)
{
    if (feedback >= 1.0f) return KS_DETENT_LOSSLESS;
    const float loss = 1.0f - feedback;
    return (int)lroundf(-(float)KS_DETENTS_PER_DECAY_DOUBLING * log2f(loss));
}

static float ks_detent_to_feedback(int detent)
{
    if (detent > KS_DETENT_MAX_LOSSY) return 1.0f;
    const float loss = exp2f(-(float)detent / (float)KS_DETENTS_PER_DECAY_DOUBLING);
    return 1.0f - loss;
}

static bool filter_voice_is_ks(void)
{
    return editor_voice_patch(editor_voice_on_screen(), ui_state.active_layer_idx,
                              ui_state.selected_track) == SEQ_PATCH_KS;
}

#if CONFIG_FILTER_SCOPE
#define SCOPE_UNBOUND 0xFF
static uint16_t s_scope_oscs[FILTER_SCOPE_MAX_OSCS];
static uint8_t  s_scope_osc_count = SCOPE_UNBOUND;
_Static_assert(FILTER_SCOPE_MAX_OSCS < SCOPE_UNBOUND, "SCOPE_UNBOUND must not be a real count");

#define FILTER_SCOPE_HOLD_MS     2000
#define FILTER_SCOPE_HOLD_FRAMES (FILTER_SCOPE_HOLD_MS / UI_FRAME_MS)
static float   s_scope_held_cutoff_norm;
static uint8_t s_scope_hold_frames_left = 0;
_Static_assert(FILTER_SCOPE_HOLD_FRAMES <= UINT8_MAX, "s_scope_hold_frames_left is 8-bit");

static void filter_scope_unbind(void)
{
    filter_scope_disarm();
    s_scope_osc_count = SCOPE_UNBOUND;
    s_scope_hold_frames_left = 0;
}

static uint8_t filter_voice_synth_slot(void)
{
    switch (editor_voice_on_screen()) {
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  return live_play_synth_slot();
#endif
        case VT_ARP:   return SEQ_ARP_SYNTH;
        case VT_DROP:  return (drop_get_focus() == DROP_VOICE_SUB) ? DROP_SUB_SYNTH : DROP_SYNTH;
        case VT_DRONE: return DRONE_SYNTH_MAIN;
        default:       return sequencer_core_get_track_synth(ui_state.active_layer_idx,
                                                             ui_state.selected_track);
    }
}

static bool filter_find_carrier_oscs(uint16_t oscs[FILTER_SCOPE_MAX_OSCS], uint8_t *count)
{
    const uint8_t slot = filter_voice_synth_slot();
    if (slot == SYNTH_SLOT_NONE) return false;

    uint16_t voices[MAX_VOICES_PER_INSTRUMENT];
    const int num_voices = instrument_get_num_voices(slot, voices);
    if (num_voices <= 0) return false;

    *count = 0;
    for (int i = 0; i < num_voices && *count < FILTER_SCOPE_MAX_OSCS; i++) {
        uint16_t carrier_osc;
        if (amy_voice_base_osc(voices[i], &carrier_osc)) oscs[(*count)++] = carrier_osc;
    }
    return true;
}

static void filter_scope_bind_voice(void)
{
    uint16_t oscs[FILTER_SCOPE_MAX_OSCS];
    uint8_t  count;
    if (!filter_find_carrier_oscs(oscs, &count)) {
        filter_scope_unbind();
        return;
    }
    const size_t oscs_size = count * sizeof(oscs[0]);
    const bool already_bound = count == s_scope_osc_count &&
                               memcmp(oscs, s_scope_oscs, oscs_size) == 0;
    if (already_bound) return;

    memcpy(s_scope_oscs, oscs, oscs_size);
    s_scope_osc_count = count;
    filter_scope_arm(oscs, count);
}

static float filter_snap_to_pixel_column(float norm)
{
    const float last_column = (float)(DISPLAY_WIDTH - 1);
    return (float)(int)(SEQ_CLAMP_F32(norm, 0.0f, 1.0f) * last_column + 0.5f) / last_column;
}

static void filter_log_scope_every_second(bool live, bool frozen)
{
    static uint8_t s_frames;
    if (++s_frames < 1000 / UI_FRAME_MS) return;
    s_frames = 0;
    ESP_LOGD(TAG, "scope: live=%d frozen=%d norm=%.3f",
             (int)live, (int)frozen, (double)s_fgraph.cutoff_norm);
}

static bool filter_drain_scope_window(float *cutoff_norm)
{
    float min_cutoff_logfreq, max_cutoff_logfreq;
    if (!filter_scope_take_cutoff_range(&min_cutoff_logfreq, &max_cutoff_logfreq)) return false;
    *cutoff_norm = filter_hz_to_norm(freq_of_logfreq(0.5f * (min_cutoff_logfreq + max_cutoff_logfreq)));
    return true;
}

static void filter_sync_live_cutoff(void)
{
    const bool frozen = s_fgraph.editing && (s_fgraph.cursor == FGRAPH_FLD_CUTOFF ||
                                             s_fgraph.cursor == FGRAPH_FLD_RESONANCE);
    float window_cutoff_norm;
    const bool window_has_cutoff = filter_drain_scope_window(&window_cutoff_norm);
    const bool live = window_has_cutoff && !frozen;

    float cutoff_norm = filter_hz_to_norm(s_filter_edit.cutoff_hz);
    if (frozen) {
        s_scope_hold_frames_left = 0;
    } else if (live) {
        cutoff_norm = window_cutoff_norm;
        s_scope_held_cutoff_norm = cutoff_norm;
        s_scope_hold_frames_left = FILTER_SCOPE_HOLD_FRAMES;
    } else if (s_scope_hold_frames_left > 0) {
        cutoff_norm = s_scope_held_cutoff_norm;
        s_scope_hold_frames_left--;
    }
    s_fgraph.cutoff_norm = filter_snap_to_pixel_column(cutoff_norm);
    filter_log_scope_every_second(live, frozen);
}
#endif

static void filter_sync_fgraph(void)
{
    s_fgraph.filter_type      = s_filter_edit.filter_type;
    s_fgraph.cutoff_norm      = filter_hz_to_norm(s_filter_edit.cutoff_hz);
    s_fgraph.show_ks_fields   = filter_voice_is_ks();
    s_fgraph.resonance_norm   = filter_q_to_norm(s_filter_edit.resonance);
    s_fgraph.ks_feedback_norm = SEQ_CLAMP_F32(s_filter_edit.ks_feedback, 0.0f, 1.0f);
    s_fgraph.ks_duty          = SEQ_CLAMP_F32(KS_PLUCK_DUTY_CENTER + s_filter_edit.ks_pluck_duty_offset,
                                              0.0f, 1.0f);
    s_fgraph.enabled          = s_filter_edit.enabled;
}

static void filter_seed_unauthored(voice_target_kind_t voice, seq_filter_t *f)
{
    if (voice != VT_DRONE) {
        sequencer_core_filter_seed_default(f);
    } else if (f->cutoff_hz <= 0.0f) {
        f->filter_type = SEQ_FILTER_LPF24;
        f->cutoff_hz   = DRONE_FILTER_DEFAULT_CUTOFF_HZ;
        f->resonance   = DRONE_FILTER_DEFAULT_Q;
        f->enabled     = false;
    }
    if (filter_voice_is_ks() && f->ks_feedback <= 0.0f) {
        f->ks_feedback = VOICE_KS_FEEDBACK_DEFAULT;
    }
}

static void filter_load_from_voice(void)
{
    const voice_target_kind_t voice = editor_voice_on_screen();
    seq_filter_t stored = {0};
    if (voice != VT_SELECTED_TRACK) {
        vt_get_filter(voice, &stored);
        snprintf(s_fgraph.label, sizeof(s_fgraph.label), "%s", vt_title(voice));
    } else {
        const uint8_t layer = ui_state.active_layer_idx;
        const uint8_t track = ui_state.selected_track;
        sequencer_core_get_melodic_filter(layer, track, &stored);
        char badge[EDITOR_BADGE_SIZE];
        editor_format_source_badge(layer, track, SEQ_VP_GROUP_FILTER, badge);
        snprintf(s_fgraph.label, sizeof(s_fgraph.label), "L%u T%u%s",
                 (unsigned)(layer + 1), (unsigned)(track + 1), badge);
    }
    filter_seed_unauthored(voice, &stored);
    s_filter_edit = stored;
    s_fgraph.show_toggles = true;
}

static void filter_preview_edited(void)
{
    const voice_target_kind_t voice = editor_voice_on_screen();
    if (voice != VT_SELECTED_TRACK) {
        preview_filter_on_single_voice(voice, &s_filter_edit);
        return;
    }
    const uint8_t layer = ui_state.active_layer_idx;
    uint8_t sharing_tracks[SEQ_MAX_TRACKS];
    uint8_t n = sequencer_core_tracks_sharing_vp(layer, ui_state.selected_track, sharing_tracks);
    for (uint8_t i = 0; i < n; ++i) {
        sequencer_core_preview_melodic_filter(layer, sharing_tracks[i], &s_filter_edit);
    }
}

static void filter_apply_stored_then_end_preview(uint8_t layer, uint8_t track)
{
    uint8_t sharing_tracks[SEQ_MAX_TRACKS];
    uint8_t n = sequencer_core_tracks_sharing_vp(layer, track, sharing_tracks);
    for (uint8_t i = 0; i < n; ++i) {
        seq_filter_t stored;
        if (sequencer_core_get_melodic_filter(layer, sharing_tracks[i], &stored)) {
            sequencer_core_preview_melodic_filter(layer, sharing_tracks[i], &stored);
        }
    }
    sequencer_core_end_melodic_preview();
}

static void filter_revert_preview(void)
{
    if (!s_filter_edited) return;

    const voice_target_kind_t voice = editor_voice_on_screen();
    if (voice != VT_SELECTED_TRACK) {
        seq_filter_t stored;
        if (vt_get_filter(voice, &stored)) preview_filter_on_single_voice(voice, &stored);
        return;
    }
    const uint8_t layer = ui_state.active_layer_idx;
    const uint8_t track = ui_state.selected_track;
    const bool filter_is_from_patch = !sequencer_core_melodic_filter_authored(layer, track);
    if (filter_is_from_patch) {
        sequencer_core_reload_layer_synth(layer);
        sequencer_core_end_melodic_preview();
    } else {
        filter_apply_stored_then_end_preview(layer, track);
    }
}

bool synth_ui_filter_is_active(void)
{
    return ui_filter_editor_open;
}

void synth_ui_filter_open(void)
{
    filter_load_from_voice();
    s_fgraph.cursor  = FGRAPH_FLD_CUTOFF;
    s_fgraph.editing = false;
    filter_sync_fgraph();
    s_filter_edited       = false;
    ui_filter_editor_open = true;
    ui_force_redraw       = true;
#if CONFIG_FILTER_SCOPE
    filter_scope_unbind();
    filter_scope_bind_voice();
#endif
    ESP_LOGI(TAG, "filter editor open: %s type%u %.0fHz Q%.2f",
             s_fgraph.label, s_filter_edit.filter_type,
             (double)s_filter_edit.cutoff_hz, (double)s_filter_edit.resonance);
}

static bool filter_field_is_shown(uint8_t field)
{
    const bool ks_only = field == FGRAPH_FLD_KS_FEEDBACK || field == FGRAPH_FLD_KS_DUTY;
    return !ks_only || s_fgraph.show_ks_fields;
}

static void filter_move_cursor(long delta)
{
    if (delta == 0) return;
    const int direction = (delta > 0) ? 1 : -1;
    uint8_t field = s_fgraph.cursor;
    do {
        field = (uint8_t)((field + FGRAPH_FLD_COUNT + direction) % FGRAPH_FLD_COUNT);
    } while (!filter_field_is_shown(field));
    s_fgraph.cursor = field;
}

static uint8_t filter_type_after(uint8_t type, int detents)
{
    int position = 0;
    for (int i = 0; i < CTL_FILTER_TYPE_ORDER_COUNT; i++) {
        if (CTL_FILTER_TYPE_ORDER[i] == type) {
            position = i;
            break;
        }
    }
    position = (position + detents) % CTL_FILTER_TYPE_ORDER_COUNT;
    if (position < 0) position += CTL_FILTER_TYPE_ORDER_COUNT;
    return CTL_FILTER_TYPE_ORDER[position];
}

#define CUTOFF_NORM_PER_SEMITONE  (1.0f / (12.0f * FGRAPH_CUTOFF_OCTAVES))
#define CUTOFF_NORM_PER_DETENT    CUTOFF_NORM_PER_SEMITONE
#define RESONANCE_NORM_PER_DETENT 0.02f
#define KS_DUTY_PER_DETENT        0.01f

static void filter_turn_selected_field(long delta)
{
    seq_filter_t *f = &s_filter_edit;
    switch (s_fgraph.cursor) {
        case FGRAPH_FLD_CUTOFF: {
            const float drawn_cutoff_norm = s_fgraph.cutoff_norm;
            f->cutoff_hz = filter_norm_to_hz(drawn_cutoff_norm +
                                             CUTOFF_NORM_PER_DETENT * (float)delta);
            break;
        }
        case FGRAPH_FLD_RESONANCE:
            f->resonance = filter_norm_to_q(filter_q_to_norm(f->resonance) +
                                            RESONANCE_NORM_PER_DETENT * (float)delta);
            break;
        case FGRAPH_FLD_KS_FEEDBACK: {
            const int detent = ks_feedback_to_detent(f->ks_feedback) + (int)delta;
            f->ks_feedback = ks_detent_to_feedback(SEQ_CLAMP_INT(detent, KS_DETENT_MIN,
                                                                 KS_DETENT_LOSSLESS));
            break;
        }
        case FGRAPH_FLD_KS_DUTY: {
            const float duty = KS_PLUCK_DUTY_CENTER + f->ks_pluck_duty_offset + KS_DUTY_PER_DETENT * (float)delta;
            f->ks_pluck_duty_offset = SEQ_CLAMP_F32(duty, 0.0f, 1.0f) - KS_PLUCK_DUTY_CENTER;
            break;
        }
        case FGRAPH_FLD_TYPE:
            f->filter_type = filter_type_after(f->filter_type, (int)delta);
            break;
        case FGRAPH_FLD_ENABLE:
            f->enabled = !f->enabled;
            ESP_LOGI(TAG, "filter enabled -> %d", (int)f->enabled);
            break;
        default: break;
    }
}

bool synth_ui_filter_handle_encoder(long delta)
{
    if (!ui_filter_editor_open) return false;

    if (s_fgraph.editing) {
        filter_turn_selected_field(delta);
        s_filter_edited = true;
        filter_sync_fgraph();
        filter_preview_edited();
    } else {
        filter_move_cursor(delta);
    }
    ui_force_redraw = true;
    return true;
}

bool synth_ui_filter_handle_button(bool is_long)
{
    if (!ui_filter_editor_open) return false;
    if (is_long) {
        filter_revert_preview();
        filter_load_from_voice();
        filter_sync_fgraph();
        ui_filter_editor_open = false;
        ui_force_redraw       = true;
#if CONFIG_FILTER_SCOPE
        filter_scope_unbind();
#endif
        ESP_LOGI(TAG, "filter editor cancelled");
        return true;
    }
    s_fgraph.editing = !s_fgraph.editing;
    ui_force_redraw = true;
    return true;
}

void synth_ui_filter_toggle_enabled(void)
{
    if (!ui_filter_editor_open) return;
    s_filter_edit.enabled = !s_filter_edit.enabled;
    s_fgraph.enabled      = s_filter_edit.enabled;
    s_filter_edited       = true;
    filter_preview_edited();
    ui_force_redraw = true;
    ESP_LOGI(TAG, "filter enabled -> %d", (int)s_filter_edit.enabled);
}

static void filter_commit_to_single_voice(voice_target_kind_t voice)
{
    const seq_filter_t *f = &s_filter_edit;
    vt_set_filter(voice, f);
    switch (voice) {
        case VT_ARP:
            ESP_LOGI(TAG, "filter commit arp: type%u %.0fHz Q%.2f",
                     f->filter_type, (double)f->cutoff_hz, (double)f->resonance);
            break;
        case VT_DROP:
            ESP_LOGI(TAG, "filter commit drop %u: type%u %.0fHz Q%.2f",
                     (unsigned)drop_get_focus(), f->filter_type,
                     (double)f->cutoff_hz, (double)f->resonance);
            break;
        default:
            ESP_LOGI(TAG, "filter commit %s: type%u %.0fHz Q%.2f en=%d",
                     (voice == VT_LIVE) ? "live" : "drone", f->filter_type,
                     (double)f->cutoff_hz, (double)f->resonance, (int)f->enabled);
            break;
    }
}

static void filter_take_over_from_patch(void)
{
    sequencer_core_set_melodic_filter(ui_state.active_layer_idx,
                                      ui_state.selected_track, &s_filter_edit);
}

bool synth_ui_filter_close_commit(void)
{
    if (!ui_filter_editor_open) return false;

#if CONFIG_FILTER_SCOPE
    filter_scope_unbind();
#endif
    const voice_target_kind_t voice = editor_voice_on_screen();
    if (voice != VT_SELECTED_TRACK) {
        filter_commit_to_single_voice(voice);
    } else if (s_filter_edited) {
        filter_take_over_from_patch();
    }
    sequencer_core_end_melodic_preview();
    ui_filter_editor_open = false;
    ui_force_redraw       = true;
    return true;
}

void synth_ui_editors_live_service(void)
{
    adsr_apply_amp_throttled();
    adsr_apply_swing(APPLY_THROTTLED);

#if CONFIG_FILTER_SCOPE
    if (ui_filter_editor_open) {
        filter_scope_bind_voice();
        filter_sync_live_cutoff();
    }
#endif
}

static uint8_t step_wrapping(uint8_t value, int direction, uint8_t count)
{
    return (uint8_t)((value + count + direction) % count);
}

bool              ui_lfo_editor_open = false;
static lfo_view_t s_lfo_view;
static lfo_page_t s_lfo_page = LFO_PAGE_LFO1;
static bool       s_lfo_edited = false;
static bool       s_lfo2_authored = false;
static bool       s_lfo_on_live_voice = false;
static float      s_lfo_filter_cutoff_hz = 0.0f;

static seq_lfo_t s_stored_hidden_lfo;
static seq_lfo_t s_hidden_lfo_at_page_open;
static bool      s_hidden_lfo_lost_target = false;

static lfo_page_t lfo_hidden_page(void)
{
    return (s_lfo_page == LFO_PAGE_LFO1) ? LFO_PAGE_LFO2 : LFO_PAGE_LFO1;
}

static voice_target_kind_t lfo_voice(void)
{
    return s_lfo_on_live_voice ? VT_LIVE : editor_voice_of_ui_mode();
}

static uint16_t lfo_voice_patch(void)
{
    return editor_voice_patch(lfo_voice(), s_lfo_view.layer_idx, s_lfo_view.track_idx);
}

static bool lfo_on_drum_layer(void)
{
    return lfo_voice() == VT_SELECTED_TRACK &&
           sequencer_core_get_layer_type(s_lfo_view.layer_idx) != SEQ_LAYER_MELODIC;
}

static bool lfo2_available(void)
{
#if CONFIG_SEQ_LFO_SHARED
    if (lfo_on_drum_layer()) return false;
    const uint16_t patch = lfo_voice_patch();
    return lfo_targets_of_patch(patch, NULL) || sequencer_core_has_voice_layout(patch, NULL);
#else
    return false;
#endif
}

#if CONFIG_SEQ_LFO_SHARED
static bool lfo1_runs_in_amy(void)
{
    switch (lfo_voice()) {
        case VT_ARP:   return arp_lfo1_on_shared_synth();
        case VT_DROP:  return drop_lfo1_on_shared_synth(drop_get_focus());
        case VT_DRONE: return drone_lfo1_on_shared_synth();
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  return live_play_lfo1_runs_in_amy();
#endif
        default:       return sequencer_core_track_lfo1_on_shared_synth(s_lfo_view.layer_idx,
                                                                        s_lfo_view.track_idx);
    }
}
#else
static bool lfo1_runs_in_amy(void)
{
    switch (lfo_voice()) {
        case VT_DROP: return false;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE: return live_play_lfo1_runs_in_amy();
#endif
        default:      return !lfo_on_drum_layer() &&
                             sequencer_core_has_native_lfo_carrier(lfo_voice_patch(), NULL);
    }
}
#endif

static bool lfo2_runs_in_amy(void)
{
    switch (lfo_voice()) {
        case VT_ARP:   return arp_lfo2_on_shared_synth();
        case VT_DROP:  return drop_lfo2_on_shared_synth(drop_get_focus());
        case VT_DRONE: return drone_lfo2_on_shared_synth();
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  return live_play_lfo2_on_shared_synth();
#endif
        default:       return sequencer_core_track_lfo2_on_shared_synth(s_lfo_view.layer_idx,
                                                                        s_lfo_view.track_idx);
    }
}

static void lfo_refresh_view_status(void)
{
    const bool on_lfo2_page = s_lfo_page == LFO_PAGE_LFO2;
    s_lfo_view.wobble_applies     = on_lfo2_page ? lfo2_runs_in_amy() : lfo1_runs_in_amy();
    s_lfo_view.page               = s_lfo_page;
    s_lfo_view.other_lfo_targets  = s_stored_hidden_lfo.targets;
    s_lfo_view.lfo2_authored      = s_lfo2_authored;
    s_lfo_view.lfo2_enabled       = on_lfo2_page ? s_lfo_view.lfo.enabled : s_stored_hidden_lfo.enabled;
    s_lfo_view.lfo2_supported     = lfo2_available();
    s_lfo_view.patch_lfo_replaced = s_lfo2_authored && lfo_targets_patch_has_own_lfo(lfo_voice_patch());
}

uint32_t lfo_view_refresh_and_hash(void)
{
    lfo_refresh_view_status();
    const lfo_view_t *v = &s_lfo_view;
    const seq_lfo_t *lfo = &v->lfo;
    const uint8_t fields[] = {
        lfo->enabled, (uint8_t)lfo->mode, (uint8_t)lfo->wave, (uint8_t)lfo->rate,
        lfo->depth, lfo->targets, lfo->wobble_rate, lfo->wobble_depth, lfo->wobble_reach,
        lfo->filter_quarter_octaves,
        v->cursor, v->editing, v->wobble_applies, v->first_visible_target, (uint8_t)v->page, v->other_lfo_targets,
        v->lfo2_authored, v->lfo2_enabled, v->lfo2_supported, v->patch_lfo_replaced,
    };
    return FNV1A_VALUE(FNV1A_OFFSET, fields);
}

bool synth_ui_lfo_is_active(void)
{
    return ui_lfo_editor_open;
}

const char *synth_ui_lfo_hint_button2(void)
{
    if (!lfo2_available()) return "-";
    return s_lfo2_authored ? "-LFO2" : "+LFO2";
}

static void lfo_update_filter_swing(void)
{
    const bool filter_is_off = s_lfo_filter_cutoff_hz <= 0.0f;
    if (filter_is_off || !LFO_HAS_TARGET(&s_lfo_view.lfo, LFO_TARGET_FILTER)) {
        s_lfo_view.filter_swing_lo_hz = 0.0f;
        s_lfo_view.filter_swing_hi_hz = 0.0f;
        return;
    }
    const float swing_ratio = exp2f(voice_lfo_filter_octaves(&s_lfo_view.lfo));
    s_lfo_view.filter_swing_lo_hz = s_lfo_filter_cutoff_hz / swing_ratio;
    s_lfo_view.filter_swing_hi_hz = s_lfo_filter_cutoff_hz * swing_ratio;
}

static seq_vp_group_t lfo_shown_group(void)
{
    return (s_lfo_page == LFO_PAGE_LFO2) ? SEQ_VP_GROUP_LFO2 : SEQ_VP_GROUP_LFO;
}

static void lfo_update_source_badge(void)
{
    s_lfo_view.settings_source_badge[0] = '\0';
    if (lfo_voice() == VT_SELECTED_TRACK) {
        editor_format_source_badge(s_lfo_view.layer_idx, s_lfo_view.track_idx,
                                   lfo_shown_group(), s_lfo_view.settings_source_badge);
    }
}

static void lfo_start_page(lfo_page_t page)
{
    s_lfo_page   = page;
    s_lfo_edited = false;
    s_hidden_lfo_at_page_open = s_stored_hidden_lfo;
    s_hidden_lfo_lost_target  = false;
    s_lfo_view.cursor               = LFO_FLD_FIRST_TARGET;
    s_lfo_view.first_visible_target = 0;
    s_lfo_view.editing              = false;
    lfo_update_source_badge();
    lfo_update_filter_swing();
}

static void lfo_show_hidden_page(void)
{
    const seq_lfo_t shown = s_lfo_view.lfo;
    s_lfo_view.lfo      = s_stored_hidden_lfo;
    s_stored_hidden_lfo = shown;
    lfo_start_page(lfo_hidden_page());
    ui_force_redraw = true;
    ESP_LOGI(TAG, "LFO editor page LFO%u", (unsigned)s_lfo_page + 1u);
}

static void lfo_load_from_voice(void)
{
    static const seq_lfo_t fallback = {
        .enabled     = false,
        .mode        = LFO_MODE_FREE,
        .wave        = LFO_WAVE_SINE,
        .rate        = NOTE_DIV_1_1,
        .depth       = 50,
        .wobble_rate = NOTE_DIV_1_8,
    };
    const uint8_t layer = s_lfo_view.layer_idx;
    const uint8_t track = s_lfo_view.track_idx;
    seq_lfo_t lfo1 = fallback;
    seq_lfo_t lfo2 = fallback;
    lfo1.targets = LFO_TARGET_BIT(LFO_TARGET_FILTER);

    switch (lfo_voice()) {
        case VT_ARP:
            arp_get_lfo(&lfo1);
            s_lfo2_authored = arp_get_lfo2(&lfo2);
            break;
        case VT_DROP:
            drop_get_lfo(drop_get_focus(), &lfo1);
            s_lfo2_authored = drop_get_lfo2(drop_get_focus(), &lfo2);
            break;
        case VT_DRONE:
            drone_get_lfo(&lfo1);
            s_lfo2_authored = drone_get_lfo2(&lfo2);
            break;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:
            live_play_get_lfo(&lfo1);
            s_lfo2_authored = live_play_get_lfo2(&lfo2);
            break;
#endif
        default:
            sequencer_core_get_melodic_lfo1(layer, track, &lfo1);
            sequencer_core_get_melodic_lfo2(layer, track, &lfo2);
            s_lfo2_authored = sequencer_core_melodic_group_authored(layer, track, SEQ_VP_GROUP_LFO2);
            break;
    }
    s_lfo_view.lfo      = lfo1;
    s_stored_hidden_lfo = lfo2;
}

static float lfo_stored_filter_cutoff_hz(void)
{
    seq_filter_t f = {0};
    if (lfo_voice() == VT_SELECTED_TRACK) {
        sequencer_core_get_melodic_filter(s_lfo_view.layer_idx, s_lfo_view.track_idx, &f);
    } else {
        vt_get_filter(lfo_voice(), &f);
    }
    return f.enabled ? f.cutoff_hz : 0.0f;
}

void synth_ui_lfo_open(void)
{
    s_lfo_on_live_voice    = synth_ui_wireless_page_is_open();
    s_lfo_view.layer_idx   = ui_state.active_layer_idx;
    s_lfo_view.track_idx   = ui_state.selected_track;
    s_lfo_view.voice_label = vt_title(lfo_voice());
    lfo_load_from_voice();
    s_lfo_filter_cutoff_hz = lfo_stored_filter_cutoff_hz();
    lfo_start_page(LFO_PAGE_LFO1);
    ui_lfo_editor_open = true;
    ui_force_redraw    = true;
    ESP_LOGI(TAG, "LFO editor open L%u T%u (LFO2 %s)",
             s_lfo_view.layer_idx + 1u, s_lfo_view.track_idx + 1u,
             s_lfo2_authored ? "open" : "collapsed");
}

static void lfo_preview_on_selected_track(void)
{
    if (lfo_voice() != VT_SELECTED_TRACK) return;
    const uint8_t layer = s_lfo_view.layer_idx;
    const uint8_t track = s_lfo_view.track_idx;
    if (s_lfo_page == LFO_PAGE_LFO2) {
        sequencer_core_preview_melodic_lfo2(layer, track, &s_lfo_view.lfo);
    } else {
        sequencer_core_preview_melodic_lfo1(layer, track, &s_lfo_view.lfo);
    }
}

static void lfo_edited(void)
{
    s_lfo_edited = true;
    lfo_update_filter_swing();
    lfo_preview_on_selected_track();
    ui_force_redraw = true;
}

static void lfo_revert_preview(void)
{
    /* First: the reapply sends the preview instead of the stored LFO while one is active. */
    sequencer_core_end_melodic_preview();
    if (lfo_voice() != VT_SELECTED_TRACK) return;
    if (s_lfo_page == LFO_PAGE_LFO2) {
        sequencer_core_reapply_melodic_lfo2(s_lfo_view.layer_idx, s_lfo_view.track_idx);
    } else {
        sequencer_core_reapply_melodic_lfo1(s_lfo_view.layer_idx, s_lfo_view.track_idx);
    }
}

static void lfo1_store(const seq_lfo_t *lfo)
{
    switch (lfo_voice()) {
        case VT_ARP:   arp_set_lfo(lfo);                    break;
        case VT_DROP:  drop_set_lfo(drop_get_focus(), lfo); break;
        case VT_DRONE: drone_set_lfo(lfo);                  break;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  live_play_set_lfo(lfo);              break;
#endif
        default:
            sequencer_core_set_melodic_lfo1(s_lfo_view.layer_idx, s_lfo_view.track_idx, lfo);
            break;
    }
}

static void lfo2_store(const seq_lfo_t *lfo)
{
    switch (lfo_voice()) {
        case VT_ARP:   arp_set_lfo2(lfo, s_lfo2_authored);                    break;
        case VT_DROP:  drop_set_lfo2(drop_get_focus(), lfo, s_lfo2_authored); break;
        case VT_DRONE: drone_set_lfo2(lfo, s_lfo2_authored);                  break;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  live_play_set_lfo2(lfo, s_lfo2_authored);              break;
#endif
        default:
            sequencer_core_set_melodic_lfo2(s_lfo_view.layer_idx, s_lfo_view.track_idx,
                                            lfo, s_lfo2_authored);
            break;
    }
}

static void lfo_store(lfo_page_t page, const seq_lfo_t *lfo)
{
    if (page == LFO_PAGE_LFO2) {
        lfo2_store(lfo);
    } else {
        lfo1_store(lfo);
    }
}

static void lfo_take_over_from_patch(void)
{
    lfo_store(s_lfo_page, &s_lfo_view.lfo);
}

static void lfo_commit_page(void)
{
    if (lfo_voice() != VT_SELECTED_TRACK) {
        lfo_store(s_lfo_page, &s_lfo_view.lfo);
    } else if (s_lfo_edited) {
        lfo_take_over_from_patch();
    } else {
        lfo_revert_preview();
    }
    sequencer_core_end_melodic_preview();
}

static bool lfo_field_is_target(uint8_t field)
{
    return field < LFO_FLD_FIRST_TARGET + LFO_TARGET_COUNT;
}

static void lfo_scroll_to_selected_target(void)
{
    if (!lfo_field_is_target(s_lfo_view.cursor)) return;
    const uint8_t target = s_lfo_view.cursor - LFO_FLD_FIRST_TARGET;
    if (target < s_lfo_view.first_visible_target) {
        s_lfo_view.first_visible_target = target;
    } else if (target >= s_lfo_view.first_visible_target + LFO_VISIBLE_TARGETS) {
        s_lfo_view.first_visible_target = (uint8_t)(target - LFO_VISIBLE_TARGETS + 1);
    }
}

#define LFO_FINE_DEPTH_BELOW_PCT 10

static uint8_t lfo_step_depth(uint8_t depth_pct, int direction)
{
    const int range_entered = (direction > 0) ? depth_pct : depth_pct - 1;
    const int step_pct      = (range_entered < LFO_FINE_DEPTH_BELOW_PCT) ? 1 : 5;
    return (uint8_t)SEQ_CLAMP_INT(depth_pct + direction * step_pct, 0, 100);
}

static uint8_t lfo_step_filter_quarter_octaves(const seq_lfo_t *lfo, int direction)
{
    unsigned quarter_octaves = lfo->filter_quarter_octaves;
    const bool follows_depth = quarter_octaves == LFO_FILTER_QUARTER_OCTAVES_FROM_DEPTH;
    if (follows_depth) {
        const unsigned at_full_depth = (unsigned)(4.0f * VOICE_LFO_DEPTH_FILTER_OCT);
        quarter_octaves = (lfo->depth * at_full_depth + 50u) / 100u;
    }
    return (uint8_t)SEQ_CLAMP_INT((int)quarter_octaves + direction,
                                  1, (int)VOICE_LFO_FILTER_QUARTER_OCTAVES_MAX);
}

static uint8_t lfo_step_wobble_depth(uint8_t wobble_depth, int direction)
{
    const int db = (int)voice_wob_depth_to_db(wobble_depth) + direction;
    return voice_wob_db_to_depth((uint8_t)SEQ_CLAMP_INT(db, 0, (int)VOICE_WOB_MAX_DIP_DB));
}

static void lfo_turn_selected_field(int direction)
{
    seq_lfo_t *lfo = &s_lfo_view.lfo;
    switch (s_lfo_view.cursor) {
        case LFO_FLD_WAVE:
            lfo->wave = (lfo_wave_t)step_wrapping((uint8_t)lfo->wave, direction, LFO_WAVE_COUNT);
            break;
        case LFO_FLD_RATE:
            lfo->rate = note_div_lfo_picker_step(lfo->rate, direction);
            break;
        case LFO_FLD_DEPTH:
            lfo->depth = lfo_step_depth(lfo->depth, direction);
            break;
        case LFO_FLD_FLT_OCT:
            lfo->filter_quarter_octaves = lfo_step_filter_quarter_octaves(lfo, direction);
            break;
        case LFO_FLD_WOB_RATE:
            lfo->wobble_rate = step_wrapping(lfo->wobble_rate, direction, NOTE_DIV_STD_COUNT);
            break;
        case LFO_FLD_WOB_DEPTH:
            lfo->wobble_depth = lfo_step_wobble_depth(lfo->wobble_depth, direction);
            break;
        default: break;
    }
}

bool synth_ui_lfo_handle_encoder(long delta)
{
    if (!ui_lfo_editor_open) return false;

    const int direction = (delta > 0) ? 1 : -1;
    if (s_lfo_view.editing) {
        lfo_turn_selected_field(direction);
        lfo_edited();
    } else if (delta != 0) {
        s_lfo_view.cursor = step_wrapping(s_lfo_view.cursor, direction, LFO_FLD_COUNT);
        lfo_scroll_to_selected_target();
    }
    ui_force_redraw = true;
    return true;
}

static void lfo_take_target_from_stored_hidden_lfo(uint8_t target)
{
    s_stored_hidden_lfo.targets &= (uint8_t)~LFO_TARGET_BIT(target);
    lfo_store(lfo_hidden_page(), &s_stored_hidden_lfo);
    s_hidden_lfo_lost_target = true;
}

static void lfo_toggle_target(uint8_t target)
{
    seq_lfo_t *lfo = &s_lfo_view.lfo;
    const bool both_lfos_would_drive_target = !LFO_HAS_TARGET(lfo, target) &&
                                              LFO_HAS_TARGET(&s_stored_hidden_lfo, target);
    if (both_lfos_would_drive_target) lfo_take_target_from_stored_hidden_lfo(target);
    lfo->targets ^= LFO_TARGET_BIT(target);
}

static bool lfo_press_changes_field(uint8_t field)
{
    return lfo_field_is_target(field) || field == LFO_FLD_ENABLE || field == LFO_FLD_WOB_REACH;
}

static void lfo_press_field(uint8_t field)
{
    seq_lfo_t *lfo = &s_lfo_view.lfo;
    if (field == LFO_FLD_ENABLE) {
        lfo->enabled = !lfo->enabled;
    } else if (field == LFO_FLD_WOB_REACH) {
        lfo->wobble_reach = step_wrapping(lfo->wobble_reach, 1, WOBBLE_REACH_COUNT);
    } else {
        lfo_toggle_target(field - LFO_FLD_FIRST_TARGET);
    }
    s_lfo_view.editing = false;
    lfo_edited();
}

static void lfo_cancel(void)
{
    lfo_revert_preview();
    if (s_hidden_lfo_lost_target) lfo_store(lfo_hidden_page(), &s_hidden_lfo_at_page_open);
    ui_lfo_editor_open = false;
    ui_force_redraw    = true;
    ESP_LOGI(TAG, "LFO editor cancelled");
}

bool synth_ui_lfo_handle_button(bool is_long)
{
    if (!ui_lfo_editor_open) return false;

    if (is_long) {
        lfo_cancel();
    } else if (lfo_press_changes_field(s_lfo_view.cursor)) {
        lfo_press_field(s_lfo_view.cursor);
    } else {
        s_lfo_view.editing = !s_lfo_view.editing;
        ui_force_redraw = true;
    }
    return true;
}

void synth_ui_lfo_toggle_enabled(void)
{
    if (ui_lfo_editor_open) lfo_press_field(LFO_FLD_ENABLE);
}

static void lfo2_revert_to_patch_from_its_page(void)
{
    /* Clear before storing: collapsing reloads the patch, which wires a previewed LFO2 again. */
    sequencer_core_end_melodic_preview();
    s_lfo2_authored = false;
    lfo2_store(&s_lfo_view.lfo);
    lfo_show_hidden_page();
    ESP_LOGI(TAG, "LFO2 collapsed");
}

static void lfo2_toggle_authored_from_lfo1_page(void)
{
    if (!s_lfo2_authored) s_stored_hidden_lfo.enabled = true;
    s_lfo2_authored = !s_lfo2_authored;
    lfo2_store(&s_stored_hidden_lfo);
    s_hidden_lfo_at_page_open = s_stored_hidden_lfo;
    s_hidden_lfo_lost_target  = false;
    ui_force_redraw           = true;
    ESP_LOGI(TAG, "LFO2 %s", s_lfo2_authored ? "opened" : "collapsed");
}

void synth_ui_lfo_toggle_lfo2(void)
{
    if (!ui_lfo_editor_open || !lfo2_available()) return;
    if (s_lfo_page == LFO_PAGE_LFO2) {
        lfo2_revert_to_patch_from_its_page();
    } else {
        lfo2_toggle_authored_from_lfo1_page();
    }
}

bool synth_ui_lfo_close_commit(void)
{
    if (!ui_lfo_editor_open) return false;
    lfo_commit_page();
    ui_lfo_editor_open = false;
    ui_force_redraw    = true;
    ESP_LOGI(TAG, "LFO%u editor committed (dirty=%d)", (unsigned)s_lfo_page + 1u,
             (int)s_lfo_edited);
    return true;
}

bool               ui_dist_editor_open;
static dist_view_t s_dist_view;
static bool        s_dist_edited = false;
static bool        s_dist_on_live_voice = false;

static voice_target_kind_t dist_voice(void)
{
    return s_dist_on_live_voice ? VT_LIVE : editor_voice_of_ui_mode();
}

uint32_t dist_view_signature(void)
{
    const seq_dist_t *d = &s_dist_view.dist;
    const uint8_t fields[] = {
        d->stages, d->drive, d->bits, d->rate, d->mix, s_dist_view.cursor, s_dist_view.editing,
    };
    return FNV1A_VALUE(FNV1A_OFFSET, fields);
}

bool synth_ui_dist_is_active(void)
{
    return ui_dist_editor_open;
}

static void dist_load_from_voice(void)
{
    const uint8_t layer = s_dist_view.layer_idx;
    const uint8_t track = s_dist_view.track_idx;
    seq_dist_t stored = seq_default_dist();
    switch (dist_voice()) {
        case VT_ARP:   arp_get_dist(&stored);                                  break;
        case VT_DROP:  drop_get_dist(drop_get_focus(), &stored);               break;
        case VT_DRONE: drone_get_dist(&stored);                                break;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  live_play_get_dist(&stored);                            break;
#endif
        default:       sequencer_core_get_melodic_dist(layer, track, &stored); break;
    }
    s_dist_view.dist = stored;
}

void synth_ui_dist_open(void)
{
    const uint8_t layer = ui_state.active_layer_idx;
    const uint8_t track = ui_state.selected_track;
    s_dist_on_live_voice                 = synth_ui_wireless_page_is_open();
    s_dist_view.layer_idx                = layer;
    s_dist_view.track_idx                = track;
    s_dist_view.cursor                   = DIST_FLD_TYPE;
    s_dist_view.editing                  = false;
    s_dist_view.voice_label              = vt_title(dist_voice());
    s_dist_view.settings_source_badge[0] = '\0';
    if (dist_voice() == VT_SELECTED_TRACK) {
        editor_format_source_badge(layer, track, SEQ_VP_GROUP_DIST, s_dist_view.settings_source_badge);
    }
    dist_load_from_voice();
    s_dist_edited       = false;
    ui_dist_editor_open = true;
    ui_force_redraw     = true;
    ESP_LOGI(TAG, "DIST editor open L%u T%u", layer + 1u, track + 1u);
}

static void dist_preview_edited(void)
{
    const seq_dist_t *d = &s_dist_view.dist;
    switch (dist_voice()) {
        case VT_ARP:   arp_preview_dist(d);                    break;
        case VT_DROP:  drop_preview_dist(drop_get_focus(), d); break;
        case VT_DRONE: drone_preview_dist(d);                  break;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  live_play_preview_dist(d);              break;
#endif
        default:
            sequencer_core_preview_melodic_dist(s_dist_view.layer_idx, s_dist_view.track_idx, d);
            break;
    }
}

static void dist_revert_preview(void)
{
    switch (dist_voice()) {
        case VT_ARP:   arp_reapply_dist();                  break;
        case VT_DROP:  drop_reapply_dist(drop_get_focus()); break;
        case VT_DRONE: drone_reapply_dist();                break;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  live_play_reapply_dist();            break;
#endif
        default:
            sequencer_core_reapply_melodic_dist(s_dist_view.layer_idx, s_dist_view.track_idx);
            break;
    }
}

static void dist_commit_to_single_voice(voice_target_kind_t voice)
{
    const seq_dist_t *d = &s_dist_view.dist;
    switch (voice) {
        case VT_ARP:   arp_set_dist(d);                    break;
        case VT_DROP:  drop_set_dist(drop_get_focus(), d); break;
        case VT_DRONE: drone_set_dist(d);                  break;
#if CONFIG_SYNTH_WIRELESS
        case VT_LIVE:  live_play_set_dist(d);              break;
#endif
        default: break;
    }
}

static void dist_take_over_from_patch(void)
{
    sequencer_core_set_melodic_dist(s_dist_view.layer_idx, s_dist_view.track_idx,
                                    &s_dist_view.dist);
}

static void dist_turn_selected_field(int direction)
{
    seq_dist_t *d = &s_dist_view.dist;
    switch (s_dist_view.cursor) {
        case DIST_FLD_TYPE:
            d->stages = seq_dist_stage_step(d->stages, direction);
            break;
        case DIST_FLD_DRIVE:
            d->drive = SEQ_CLAMP_U8(d->drive + direction, DIST_DRIVE_MIN, DIST_DRIVE_MAX);
            break;
        case DIST_FLD_BITS:
            d->bits = SEQ_CLAMP_U8(d->bits + direction, DIST_BITS_MIN, DIST_BITS_MAX);
            break;
        case DIST_FLD_RATE:
            d->rate = SEQ_CLAMP_U8(d->rate + direction, DIST_RATE_MIN, DIST_RATE_MAX);
            break;
        case DIST_FLD_MIX:
            d->mix = SEQ_CLAMP_U8(d->mix + direction * (int)DIST_MIX_STEP, 0, 100);
            break;
        default: break;
    }
}

bool synth_ui_dist_handle_encoder(long delta)
{
    if (!ui_dist_editor_open) return false;

    const int direction = (delta > 0) ? 1 : -1;
    if (s_dist_view.editing) {
        dist_turn_selected_field(direction);
        s_dist_edited = true;
        dist_preview_edited();
    } else if (delta != 0) {
        s_dist_view.cursor = step_wrapping(s_dist_view.cursor, direction, DIST_FLD_COUNT);
    }
    ui_force_redraw = true;
    return true;
}

bool synth_ui_dist_handle_button(bool is_long)
{
    if (!ui_dist_editor_open) return false;
    if (is_long) {
        dist_revert_preview();
        ui_dist_editor_open = false;
        ESP_LOGI(TAG, "DIST editor cancelled");
    } else {
        s_dist_view.editing = !s_dist_view.editing;
    }
    ui_force_redraw = true;
    return true;
}

bool synth_ui_dist_close_commit(void)
{
    if (!ui_dist_editor_open) return false;

    const voice_target_kind_t voice = dist_voice();
    if (voice != VT_SELECTED_TRACK) {
        dist_commit_to_single_voice(voice);
    } else if (s_dist_edited) {
        dist_take_over_from_patch();
    } else {
        dist_revert_preview();
    }
    ui_dist_editor_open = false;
    ui_force_redraw     = true;
    if (voice == VT_LIVE) {
        ESP_LOGI(TAG, "DIST editor committed (live voice)");
    } else {
        ESP_LOGI(TAG, "DIST editor committed (dirty=%d)", (int)s_dist_edited);
    }
    return true;
}

typedef enum { EDITOR_NONE, EDITOR_ADSR, EDITOR_FILTER, EDITOR_LFO, EDITOR_DIST } editor_id_t;

static editor_id_t melodic_editor_on_screen(void)
{
    if (editor_voice_on_screen() != VT_SELECTED_TRACK) return EDITOR_NONE;
    if (sequencer_core_get_layer_type(ui_state.active_layer_idx) != SEQ_LAYER_MELODIC) {
        return EDITOR_NONE;
    }
    if (graph_popup_is_active(&s_adsr_popup)) {
        return (s_adsr_voice == VT_SELECTED_TRACK) ? EDITOR_ADSR : EDITOR_NONE;
    }
    if (ui_filter_editor_open) return EDITOR_FILTER;
    if (ui_lfo_editor_open)    return EDITOR_LFO;
    if (ui_dist_editor_open)   return EDITOR_DIST;
    return EDITOR_NONE;
}

typedef struct {
    editor_id_t editor;
    bool        on_second_page;
    uint8_t     cursor;
    uint8_t     first_visible_target;
} editor_place_t;

static editor_place_t editor_commit_and_close(editor_id_t editor)
{
    editor_place_t place = { .editor = editor };
    switch (editor) {
        case EDITOR_ADSR:
            place.on_second_page = s_adsr_eg_index == SEQ_EG1;
            synth_ui_adsr_close_commit();
            break;
        case EDITOR_FILTER:
            place.cursor = s_fgraph.cursor;
            synth_ui_filter_close_commit();
            break;
        case EDITOR_LFO:
            place.on_second_page       = s_lfo_page == LFO_PAGE_LFO2;
            place.cursor               = s_lfo_view.cursor;
            place.first_visible_target = s_lfo_view.first_visible_target;
            synth_ui_lfo_close_commit();
            break;
        case EDITOR_DIST:
            place.cursor = s_dist_view.cursor;
            synth_ui_dist_close_commit();
            break;
        default: break;
    }
    return place;
}

static void editor_reopen_at(editor_place_t place)
{
    switch (place.editor) {
        case EDITOR_ADSR:
            synth_ui_adsr_open();
            if (place.on_second_page) adsr_toggle_eg_index();
            break;
        case EDITOR_FILTER:
            synth_ui_filter_open();
            s_fgraph.cursor = place.cursor;
            break;
        case EDITOR_LFO:
            synth_ui_lfo_open();
            if (place.on_second_page && s_lfo2_authored) lfo_show_hidden_page();
            s_lfo_view.cursor               = place.cursor;
            s_lfo_view.first_visible_target = place.first_visible_target;
            break;
        case EDITOR_DIST:
            synth_ui_dist_open();
            s_dist_view.cursor = place.cursor;
            break;
        default: break;
    }
    ui_force_redraw = true;
}

bool synth_ui_toggle_track_voice_source(void)
{
    const editor_id_t editor = melodic_editor_on_screen();
    if (editor == EDITOR_NONE) return false;

    const uint8_t layer = ui_state.active_layer_idx;
    const uint8_t track = ui_state.selected_track;
    const editor_place_t place = editor_commit_and_close(editor);
    sequencer_core_set_melodic_vp_source(layer, track,
                                         editor_track_uses_layer_voice(layer, track)
                                             ? SEQ_VP_SRC_TRACK : SEQ_VP_SRC_LAYER);
    editor_reopen_at(place);
    ESP_LOGI(TAG, "editor source -> %s",
             editor_track_uses_layer_voice(layer, track) ? "LAYER" : "TRACK");
    return true;
}

static seq_vp_group_t adsr_shown_group(void)
{
    return (s_adsr_eg_index == SEQ_EG1) ? SEQ_VP_GROUP_EG1 : SEQ_VP_GROUP_EG0;
}

static seq_vp_group_t editor_shown_group(editor_id_t editor)
{
    switch (editor) {
        case EDITOR_ADSR:   return adsr_shown_group();
        case EDITOR_FILTER: return SEQ_VP_GROUP_FILTER;
        case EDITOR_LFO:    return lfo_shown_group();
        default:            return SEQ_VP_GROUP_DIST;
    }
}

bool synth_ui_editor_revert_to_patch(void)
{
    const editor_id_t editor = melodic_editor_on_screen();
    if (editor == EDITOR_NONE) return false;

    const seq_vp_group_t group = editor_shown_group(editor);
    const editor_place_t place = editor_commit_and_close(editor);
    sequencer_core_release_melodic_group(ui_state.active_layer_idx,
                                         ui_state.selected_track, group);
    editor_reopen_at(place);
    ESP_LOGI(TAG, "editor tab released to patch (group %d)", (int)group);
    return true;
}

void synth_ui_voice_editor_next_tab(void)
{
    if (graph_popup_is_active(&s_adsr_popup)) {
        if (s_adsr_eg_index == SEQ_EG0) {
            adsr_toggle_eg_index();
        } else {
            synth_ui_adsr_close_commit();
            synth_ui_filter_open();
        }
    } else if (ui_filter_editor_open) {
        synth_ui_filter_close_commit();
        synth_ui_lfo_open();
    } else if (ui_lfo_editor_open) {
        if (s_lfo_page == LFO_PAGE_LFO1 && s_lfo2_authored) {
            lfo_commit_page();
            lfo_show_hidden_page();
        } else {
            synth_ui_lfo_close_commit();
            synth_ui_dist_open();
        }
    } else if (ui_dist_editor_open) {
        synth_ui_dist_close_commit();
        synth_ui_adsr_open();
    }
}

uint32_t filter_view_signature(void)
{
    return FNV1A_VALUE(FNV1A_OFFSET, s_fgraph);
}

uint32_t adsr_view_signature(void)
{
    uint32_t h = FNV1A_OFFSET;
    h = FNV1A_VALUE(h, s_adsr_popup.cursor);
    h = FNV1A_VALUE(h, s_adsr_popup.editing_value);
    h = FNV1A_VALUE(h, s_adsr_popup.adjust_axis_y);
    h = FNV1A_VALUE(h, s_adsr_long_range);
    h = FNV1A_VALUE(h, ui_adsr_layer);
    h = FNV1A_VALUE(h, ui_adsr_track);
    h = FNV1A_VALUE(h, s_adsr_encoder.edits);
    h = FNV1A_VALUE(h, s_adsr_encoder.depth_target);
    h = FNV1A_VALUE(h, s_adsr_amp_edit);
    h = FNV1A_VALUE(h, s_adsr_swing_edit);
    h = FNV1A_VALUE(h, s_adsr_depths);
    h = FNV1A_VALUE(h, s_adsr_eg_index);
    h = FNV1A_VALUE(h, s_adsr_eg_type);
    const bool type_flash = adsr_type_flash_active();
    h = FNV1A_VALUE(h, type_flash);
    h = fnv1a_bytes(h, s_adsr_popup.points,
                    s_adsr_popup.num_points * sizeof(gpopup_point_t));
    return h;
}

static void adsr_format_label(env_view_t *v)
{
    const char *eg_name = (s_adsr_eg_index == SEQ_EG1) ? "EG1" : "EG0";
    if (s_adsr_voice != VT_SELECTED_TRACK) {
        snprintf(v->label, sizeof(v->label), "%s %s", vt_title(s_adsr_voice), eg_name);
        return;
    }
    char badge[EDITOR_BADGE_SIZE];
    editor_format_source_badge(ui_adsr_layer, ui_adsr_track, adsr_shown_group(), badge);
    snprintf(v->label, sizeof(v->label), "L%u T%u %s%s",
             ui_adsr_layer + 1, ui_adsr_track + 1, eg_name, badge);
}

static void adsr_format_encoder_edit(env_view_t *v)
{
    if (s_adsr_encoder.edits == EDITS_DEPTH) {
        const seq_eg_target_t target = s_adsr_encoder.depth_target;
        snprintf(v->right_readout, sizeof(v->right_readout), "%s%+.2f", s_depth_target_name[target],
                 (double)s_adsr_depths[s_adsr_eg_index][target]);
    } else if (s_adsr_encoder.edits == EDITS_SWING) {
        char swing[6];
        ui_swing_format(swing, sizeof(swing), s_adsr_swing_edit);
        snprintf(v->right_readout, sizeof(v->right_readout), "SWG%s", swing);
    } else {
        snprintf(v->right_readout, sizeof(v->right_readout), "AMP%d%%", (int)(s_adsr_amp_edit * 100.0f + 0.5f));
    }
}

_Static_assert(ADSR_RANGE_LONG_MS <= UINT16_MAX, "adsr_format_time takes 16 bits");
static void adsr_format_time(char *out, size_t size, uint16_t ms)
{
    if (ms < 1000u) {
        snprintf(out, size, "%lums", (unsigned long)ms);
    } else {
        const unsigned long tenths_s = (ms + 50u) / 100u;
        snprintf(out, size, "%lu.%lus", tenths_s / 10u, tenths_s % 10u);
    }
}

#define POINT_READOUT_MAX_CHARS 11

static void adsr_format_selected_point(env_view_t *v)
{
    gpopup_point_t pts[GPOPUP_MAX_POINTS];
    uint8_t n = graph_popup_get_points(&s_adsr_popup, pts, GPOPUP_MAX_POINTS);
    if (n < ADSR_POINT_COUNT) return;

    const uint32_t attack_end_ms  = adsr_x_to_ms(pts[ADSR_POINT_ATTACK_END].x);
    const uint32_t decay_end_ms   = adsr_x_to_ms(pts[ADSR_POINT_DECAY_END].x);
    const uint32_t release_end_ms = adsr_x_to_ms(pts[ADSR_POINT_RELEASE_END].x);
    char time[sizeof("15.0s")];
    _Static_assert(sizeof(time) + sizeof("D S100") - 2 <= POINT_READOUT_MAX_CHARS,
                   "a longer readout runs off the screen beside a row's label");
    switch (s_adsr_popup.cursor) {
        case ADSR_POINT_ATTACK_END:
            adsr_format_time(time, sizeof(time), attack_end_ms);
            snprintf(v->point_readout, sizeof(v->point_readout), "A%s", time);
            break;
        case ADSR_POINT_DECAY_END:
            adsr_format_time(time, sizeof(time), segment_ms(attack_end_ms, decay_end_ms));
            snprintf(v->point_readout, sizeof(v->point_readout), "D%s S%u", time,
                     (unsigned)(pts[ADSR_POINT_DECAY_END].y * 100.0f + 0.5f));
            break;
        case ADSR_POINT_RELEASE_END:
            adsr_format_time(time, sizeof(time), segment_ms(decay_end_ms, release_end_ms));
            snprintf(v->point_readout, sizeof(v->point_readout), "R%s", time);
            break;
        default: break;
    }
}

static void adsr_list_targets_with_depth(env_view_t *v)
{
    _Static_assert(SEQ_EG_TARGET_COUNT < sizeof(v->sub_label),
                   "one letter per target and the terminator");
    uint8_t count = 0;
    for (uint8_t target = 0; target < SEQ_EG_TARGET_COUNT; target++) {
        if (s_adsr_depths[s_adsr_eg_index][target] == 0.0f) continue;
        v->sub_label[count++] = s_depth_target_name[target][0];
    }
    v->sub_label[count] = '\0';
}

static void adsr_build_view(env_view_t *v)
{
    memset(v, 0, sizeof(*v));
    adsr_format_label(v);
    if (adsr_type_flash_active()) {
        snprintf(v->right_readout, sizeof(v->right_readout), "%s", adsr_eg_type_name(s_adsr_eg_type));
        v->right_readout_inverted = true;
    } else if (s_adsr_encoder.edits != EDITS_POINTS) {
        adsr_format_encoder_edit(v);
    } else {
        adsr_format_selected_point(v);
    }
    adsr_list_targets_with_depth(v);
    v->curve_type_code = adsr_eg_type_code(s_adsr_eg_type);
}

void synth_ui_adsr_view_draw(u8g2_t *u8g2)
{
    env_view_t v;
    adsr_build_view(&v);
    u8g2_ClearBuffer(u8g2);
    env_view_draw(u8g2, &v, &s_adsr_popup);
}

void synth_ui_filter_view_draw(u8g2_t *u8g2)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    filter_graph_draw(u8g2, &s_fgraph);
}

void synth_ui_lfo_view_draw(u8g2_t *u8g2)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    lfo_view_draw(u8g2, &s_lfo_view);
}

void synth_ui_dist_view_draw(u8g2_t *u8g2)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    dist_view_draw(u8g2, &s_dist_view);
}
