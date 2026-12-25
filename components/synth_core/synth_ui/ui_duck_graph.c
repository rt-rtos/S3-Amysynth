#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "bus_dyn.h"
#include "graph_popup.h"
#include "display_env.h"
#include "display_draw.h"
#include "seq_core_config.h"
#include "seq_clamp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MS_PER_MINUTE         60000u
#define FINEST_TICKS_PER_BEAT 4u
#define KICK_MARK             'K'
#define TIME_STEP_RATIO       1.08f
#define ATTACK_MIN_STEP_X10MS 1.0f
#define HOLD_MIN_STEP_MS      10.0f
#define RELEASE_MIN_STEP_MS   10.0f

typedef struct {
    int32_t depth_db;
    int32_t attack_x10ms;
    int32_t hold_ms;
    int32_t release_ms;
} duck_shape_t;

static gpopup_t     s_duck_popup;
static bool         s_duck_inited = false;
static duck_shape_t s_duck_shape_at_open;

static duck_shape_t read_stored_shape(void)
{
    return (duck_shape_t){
        .depth_db     = bus_dyn_get_duck(BUS_DYN_DUCK_DEPTH_DB),
        .attack_x10ms = bus_dyn_get_env(BUS_DYN_ENV_DUCK, BUS_DYN_ENV_ATTACK_X10MS),
        .hold_ms      = bus_dyn_get_env(BUS_DYN_ENV_DUCK, BUS_DYN_ENV_HOLD_MS),
        .release_ms   = bus_dyn_get_env(BUS_DYN_ENV_DUCK, BUS_DYN_ENV_RELEASE_MS),
    };
}

static duck_shape_t read_shape_in_force(void)
{
    duck_shape_t shape = read_stored_shape();
    shape.release_ms = bus_dyn_env_release_in_force_ms(BUS_DYN_ENV_DUCK);
    return shape;
}

static void store_shape(const duck_shape_t *shape)
{
    bus_dyn_set_duck(BUS_DYN_DUCK_DEPTH_DB, shape->depth_db);
    bus_dyn_set_env(BUS_DYN_ENV_DUCK, BUS_DYN_ENV_ATTACK_X10MS, shape->attack_x10ms);
    bus_dyn_set_env(BUS_DYN_ENV_DUCK, BUS_DYN_ENV_HOLD_MS, shape->hold_ms);
    bus_dyn_set_env(BUS_DYN_ENV_DUCK, BUS_DYN_ENV_RELEASE_MS, shape->release_ms);
}

static bool release_is_synced(void)
{
    return bus_dyn_get_env(BUS_DYN_ENV_DUCK, BUS_DYN_ENV_REL_SYNC) != 0;
}

static uint16_t bpm_in_range(void)
{
    return SEQ_CLAMP_U16(seq_get_bpm(), SEQ_MIN_BPM, SEQ_MAX_BPM);
}

static uint32_t shape_length_ms(const duck_shape_t *shape)
{
    int32_t attack_ms_rounded_up = (shape->attack_x10ms + 9) / 10;
    return (uint32_t)(attack_ms_rounded_up + shape->hold_ms + shape->release_ms);
}

static uint32_t axis_beats(const duck_shape_t *shape, uint16_t bpm)
{
    uint32_t beats_rounded_up = (shape_length_ms(shape) * bpm + MS_PER_MINUTE - 1u) / MS_PER_MINUTE;
    return beats_rounded_up ? beats_rounded_up : 1u;
}

static float axis_length_ms(const duck_shape_t *shape, uint16_t bpm)
{
    return (float)axis_beats(shape, bpm) * (float)MS_PER_MINUTE / (float)bpm;
}

static void seed_points(gpopup_t *popup, const duck_shape_t *shape, uint16_t bpm)
{
    float axis_ms = axis_length_ms(shape, bpm);
    float attack_ms = (float)shape->attack_x10ms * 0.1f;
    float hold_ms = (float)shape->hold_ms;
    float release_ms = (float)shape->release_ms;
    float depth = (float)shape->depth_db / (float)BUS_DYN_DUCK_DEPTH_MAX_DB;
    gpopup_point_t points[GPOPUP_ENVELOPE_POINTS] = {
        [GPOPUP_POINT_ORIGIN]  = { 0.0f, 0.0f },
        [GPOPUP_POINT_ATTACK]  = { attack_ms / axis_ms, depth },
        [GPOPUP_POINT_HOLD]    = { (attack_ms + hold_ms) / axis_ms, depth },
        [GPOPUP_POINT_RELEASE] = { (attack_ms + hold_ms + release_ms) / axis_ms, 0.0f },
    };
    graph_popup_set_points(popup, points, GPOPUP_ENVELOPE_POINTS);
}

static uint8_t divide_axis(float positions[GPOPUP_MAX_POINTS], uint32_t divisions)
{
    uint8_t count = 0;
    while (count < divisions && count < GPOPUP_MAX_POINTS) {
        positions[count] = (float)(count + 1u) / (float)divisions;
        count++;
    }
    return count;
}

static void seed_beat_grid(gpopup_t *popup, uint32_t beats)
{
    uint32_t ticks_per_beat = FINEST_TICKS_PER_BEAT;
    while (ticks_per_beat > 1 && beats * ticks_per_beat > GPOPUP_MAX_POINTS) ticks_per_beat /= 2;

    float positions[GPOPUP_MAX_POINTS];
    uint8_t tick_count = divide_axis(positions, beats * ticks_per_beat);
    graph_popup_set_ticks(popup, positions, tick_count);
    uint8_t beat_count = divide_axis(positions, beats);
    graph_popup_set_marks(popup, positions, beat_count, KICK_MARK);
}

static void seed_graph(gpopup_t *popup, const duck_shape_t *shape, uint16_t bpm)
{
    seed_points(popup, shape, bpm);
    seed_beat_grid(popup, axis_beats(shape, bpm));
}

static float step_tapered(float value, float min_step, long detents)
{
    for (; detents > 0; --detents) {
        float next = fmaxf(value * TIME_STEP_RATIO, value + min_step);
        value = roundf(next / min_step) * min_step;
    }
    for (; detents < 0; ++detents) {
        float next = fminf(value / TIME_STEP_RATIO, value - min_step);
        value = roundf(next / min_step) * min_step;
    }
    return fmaxf(value, 0.0f);
}

static void step_length(bus_dyn_env_field_t length_field, float min_step, long detents)
{
    float length = (float)bus_dyn_get_env(BUS_DYN_ENV_DUCK, length_field);
    bus_dyn_set_env(BUS_DYN_ENV_DUCK, length_field, (int32_t)step_tapered(length, min_step, detents));
}

static void step_depth(long detents)
{
    bus_dyn_set_duck(BUS_DYN_DUCK_DEPTH_DB, bus_dyn_get_duck(BUS_DYN_DUCK_DEPTH_DB) + (int32_t)detents);
}

static void edit_selected_point(long detents)
{
    switch (s_duck_popup.cursor) {
        case GPOPUP_POINT_ATTACK:
            if (s_duck_popup.adjust_axis_y) step_depth(detents);
            else                            step_length(BUS_DYN_ENV_ATTACK_X10MS, ATTACK_MIN_STEP_X10MS, detents);
            break;
        case GPOPUP_POINT_HOLD:
            step_length(BUS_DYN_ENV_HOLD_MS, HOLD_MIN_STEP_MS, detents);
            break;
        case GPOPUP_POINT_RELEASE:
            if (!release_is_synced()) step_length(BUS_DYN_ENV_RELEASE_MS, RELEASE_MIN_STEP_MS, detents);
            break;
        default:
            break;
    }
}

static void ensure_popup_init(void)
{
    if (s_duck_inited) return;
    graph_popup_init(&s_duck_popup, 0, ENV_TOPBAR_H, DISPLAY_WIDTH, DISPLAY_HEIGHT - ENV_TOPBAR_H);
    graph_popup_set_style(&s_duck_popup, GPOPUP_STYLE_AHR);
    graph_popup_set_min_x_gap(&s_duck_popup, 0.0f);
    s_duck_inited = true;
}

bool synth_ui_duck_is_active(void)
{
    return graph_popup_is_active(&s_duck_popup);
}

void synth_ui_duck_open(void)
{
    ensure_popup_init();
    s_duck_shape_at_open = read_stored_shape();
    duck_shape_t shape = read_shape_in_force();
    graph_popup_open(&s_duck_popup, GPOPUP_MODE_EDIT, NULL);
    s_duck_popup.cursor = GPOPUP_POINT_ATTACK;
    seed_graph(&s_duck_popup, &shape, bpm_in_range());
    ui_force_redraw = true;
}

bool synth_ui_duck_handle_encoder(long delta)
{
    if (!graph_popup_is_active(&s_duck_popup)) return false;
    if (s_duck_popup.editing_value) edit_selected_point(delta);
    else                            graph_popup_handle_encoder(&s_duck_popup, delta);

    duck_shape_t shape = read_shape_in_force();
    seed_graph(&s_duck_popup, &shape, bpm_in_range());
    return true;
}

bool synth_ui_duck_handle_button(bool is_long)
{
    if (!graph_popup_is_active(&s_duck_popup)) return false;
    gpopup_result_t result = is_long ? graph_popup_handle_button_long(&s_duck_popup)
                                     : graph_popup_handle_button(&s_duck_popup);
    if (result == GPOPUP_RESULT_CANCELLED) store_shape(&s_duck_shape_at_open);
    if (result != GPOPUP_RESULT_NONE) {
        graph_popup_close(&s_duck_popup);
        ui_force_redraw = true;
    }
    return true;
}

bool synth_ui_duck_close_commit(void)
{
    if (!graph_popup_is_active(&s_duck_popup)) return false;
    graph_popup_close(&s_duck_popup);
    ui_force_redraw = true;
    return true;
}

uint32_t duck_view_signature(void)
{
    duck_shape_t shape = read_shape_in_force();
    uint16_t bpm = bpm_in_range();
    uint8_t status[] = {
        (uint8_t)bus_dyn_get_duck(BUS_DYN_DUCK_ON),
        (uint8_t)bus_dyn_duck_lacks_drums_bus(),
        (uint8_t)bus_dyn_get_duck(BUS_DYN_DUCK_SRC),
        (uint8_t)bus_dyn_get_duck(BUS_DYN_DUCK_MODE),
    };
    uint32_t hash = FNV1A_OFFSET;
    hash = FNV1A_VALUE(hash, shape);
    hash = FNV1A_VALUE(hash, bpm);
    hash = FNV1A_VALUE(hash, status);
    hash = FNV1A_VALUE(hash, s_duck_popup.cursor);
    hash = FNV1A_VALUE(hash, s_duck_popup.editing_value);
    hash = FNV1A_VALUE(hash, s_duck_popup.adjust_axis_y);
    return hash;
}

static void format_length_in_beats(char *out, size_t out_size, const duck_shape_t *shape, uint16_t bpm)
{
    const uint32_t ms_per_minute_hundredth = MS_PER_MINUTE / 100u;
    uint32_t beats_x100 = (shape_length_ms(shape) * bpm + ms_per_minute_hundredth / 2u) / ms_per_minute_hundredth;
    if (beats_x100 > 9999u) beats_x100 = 9999u;
    snprintf(out, out_size, "%u.%02ub",
             (unsigned)(uint8_t)(beats_x100 / 100u), (unsigned)(uint8_t)(beats_x100 % 100u));
}

static void format_status(char *out, size_t out_size, const duck_shape_t *shape, uint16_t bpm)
{
    if (!bus_dyn_get_duck(BUS_DYN_DUCK_ON))  snprintf(out, out_size, "OFF");
    else if (bus_dyn_duck_lacks_drums_bus()) snprintf(out, out_size, "SPLIT");
    else                                     format_length_in_beats(out, out_size, shape, bpm);
}

static void format_selected_point(char *out, size_t out_size, const gpopup_t *plot, const duck_shape_t *shape)
{
    const char *time_marker  = (plot->editing_value && !plot->adjust_axis_y) ? ">" : "";
    const char *depth_marker = (plot->editing_value && plot->adjust_axis_y) ? ">" : "";
    switch (plot->cursor) {
        case GPOPUP_POINT_ATTACK: {
            unsigned attack_x10ms = SEQ_CLAMP_U16(shape->attack_x10ms, 0, 999);
            unsigned depth_db = SEQ_CLAMP_U8(shape->depth_db, 0, BUS_DYN_DUCK_DEPTH_MAX_DB);
            snprintf(out, out_size, "A%s%u.%ums %s%s%udB", time_marker, attack_x10ms / 10u, attack_x10ms % 10u,
                     depth_marker, depth_db ? "-" : "", depth_db);
            break;
        }
        case GPOPUP_POINT_HOLD:
            snprintf(out, out_size, "H%ums", (unsigned)SEQ_CLAMP_U16(shape->hold_ms, 0, 9999));
            break;
        case GPOPUP_POINT_RELEASE:
            snprintf(out, out_size, "R%ums", (unsigned)SEQ_CLAMP_U16(shape->release_ms, 0, 9999));
            break;
        default:
            break;
    }
}

static void build_duck_view(env_view_t *view, gpopup_t *plot)
{
    duck_shape_t shape = read_shape_in_force();
    uint16_t bpm = bpm_in_range();
    *plot = s_duck_popup;
    seed_graph(plot, &shape, bpm);

    memset(view, 0, sizeof *view);
    snprintf(view->label, sizeof view->label, "%s Trk%u",
             bus_dyn_get_duck(BUS_DYN_DUCK_MODE) == BUS_DYN_DUCK_MODE_GATE ? "GATE" : "DUCK",
             (unsigned)(uint8_t)(bus_dyn_get_duck(BUS_DYN_DUCK_SRC) + 1));
    format_status(view->sub_label, sizeof view->sub_label, &shape, bpm);
    format_selected_point(view->point_readout, sizeof view->point_readout, plot, &shape);
}

void synth_ui_duck_view_draw(u8g2_t *u8g2)
{
    env_view_t view;
    gpopup_t plot;
    build_duck_view(&view, &plot);
    u8g2_ClearBuffer(u8g2);
    env_view_draw(u8g2, &view, &plot);
}
