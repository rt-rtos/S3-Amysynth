#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "bus_dyn.h"
#include "graph_popup.h"
#include "display_env.h"
#include "seq_core_config.h"   /* SEQ_MIN_BPM, SEQ_MAX_BPM */
#include "seq_clamp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ════════════════════════════════════════════════════════════════════════
 *  DUCK SHAPE GRAPH (Dynamics page -> "Shape >")
 * ════════════════════════════════════════════════════════════════════════
 * The duck's depth, attack, hold and release on the envelope editor's
 * widget in AHR style: points [origin, attack end, hold end, release end]
 * over a time axis of whole beats at the current tempo, depth in dB up the
 * Y axis. bus_dyn's fields are the model: a step writes one field through
 * bus_dyn_set_duck or bus_dyn_set_env, and the points are derived again from
 * the fields and the tempo before every input and on every draw, so the
 * graph and the Dynamics rows always show the same values. The segments are
 * straight: a schematic of the times, not the envelope's curve. In Sync the
 * release is the synced length and R does not move. Gate mode draws the same
 * shape: a rise is the gain let through from the -Depth floor, where in Duck
 * it is the gain taken away. */

/* The plot's top: duck_depth_db's maximum (bus_dyn.h). */
#define DUCK_DEPTH_TOP_DB 30

/* Per-detent taper of a segment's duration; the minimum stride per segment
 * is the Dynamics row's step, and values land on that stride. */
#define DUCK_XSTEP_RATIO  1.08f

/* Index = point role: 0 the depth (the attack end's level), 1..3 the
 * segment that ends at that point. Values are the fields' units: dB,
 * attack in 0.1 ms, hold and release in ms. */
static const bus_dyn_env_field_t s_duck_env_field[4] = {
    BUS_DYN_ENV_FIELD_COUNT, BUS_DYN_ENV_ATTACK, BUS_DYN_ENV_HOLD, BUS_DYN_ENV_RELEASE,
};
static const float s_duck_stride[4] = { 1.0f, 1.0f, 10.0f, 10.0f };
static const float s_duck_unit_ms[4] = { 0.0f, 0.1f, 1.0f, 1.0f };

static gpopup_t s_duck_popup;
static bool     s_duck_inited = false;
static int32_t  s_duck_open_val[4];   /* the fields at open, for cancel */

/* The X step the widget asked for during one encoder event: the segment
 * (1..3, 0 = none) and its new value. */
static uint8_t  s_duck_step_idx = 0;
static int32_t  s_duck_step_val = 0;

/* The fields as stored: release_ms is the Free value. */
static void duck_read_raw(int32_t v[4])
{
    v[0] = bus_dyn_get_duck(BUS_DYN_DUCK_DEPTH);
    for (uint8_t i = 1; i < 4; i++) v[i] = bus_dyn_get_env(BUS_DYN_ENV_DUCK, s_duck_env_field[i]);
}

/* The fields as drawn: the release in force. */
static void duck_read(int32_t v[4])
{
    duck_read_raw(v);
    v[3] = bus_dyn_env_release_ms(BUS_DYN_ENV_DUCK);
}

static void duck_write(uint8_t i, int32_t val)
{
    if (i == 0) bus_dyn_set_duck(BUS_DYN_DUCK_DEPTH, val);
    else if (i < 4) bus_dyn_set_env(BUS_DYN_ENV_DUCK, s_duck_env_field[i], val);
}

static bool duck_rel_synced(void)
{
    return bus_dyn_get_env(BUS_DYN_ENV_DUCK, BUS_DYN_ENV_REL_SYNC) != 0;
}

/* Segment i (1..3) in ms. */
static float duck_seg_ms(const int32_t v[4], uint8_t i)
{
    return (float)v[i] * s_duck_unit_ms[i];
}

static uint16_t duck_bpm(void)
{
    return SEQ_CLAMP_U16(seq_get_bpm(), SEQ_MIN_BPM, SEQ_MAX_BPM);
}

static uint32_t duck_total_ms(const int32_t v[4])
{
    return (uint32_t)((v[1] + 9) / 10 + v[2] + v[3]);
}

/* Whole beats on the X axis: one, or the fewest that hold the shape. */
static uint32_t duck_axis_beats(uint32_t total_ms, uint16_t bpm)
{
    uint32_t n = (total_ms * bpm + 59999u) / 60000u;
    return n ? n : 1u;
}

static float duck_span_ms(const int32_t v[4], uint16_t bpm)
{
    return (float)duck_axis_beats(duck_total_ms(v), bpm) * 60000.0f / (float)bpm;
}

/* Points, ticks and beat marks of p from the field values v at bpm. Edit
 * state (cursor, adjust axis) is kept; set_points moves the cursor off the
 * origin. */
static void duck_seed(gpopup_t *p, const int32_t v[4], uint16_t bpm)
{
    uint32_t beats = duck_axis_beats(duck_total_ms(v), bpm);
    float span = (float)beats * 60000.0f / (float)bpm;
    float y = (float)v[0] / (float)DUCK_DEPTH_TOP_DB;
    float a = duck_seg_ms(v, 1), h = duck_seg_ms(v, 2), r = duck_seg_ms(v, 3);
    gpopup_point_t pts[4] = {
        { 0.0f, 0.0f },
        { a / span, y },
        { (a + h) / span, y },
        { (a + h + r) / span, 0.0f },
    };
    graph_popup_set_points(p, pts, 4);

    /* Ticks every 16th, coarser where they would not fit the widget's
     * array; a mark with a K (the next kick of a four-on-the-floor) on each
     * beat after 0. beats <= 13 at the tempo and field limits. */
    uint32_t sub = 4;
    while (sub > 1 && beats * sub > GPOPUP_MAX_POINTS) sub /= 2;
    float xs[GPOPUP_MAX_POINTS];
    uint8_t n = 0;
    for (uint32_t k = 1; k <= beats * sub && n < GPOPUP_MAX_POINTS; k++)
        xs[n++] = (float)k / (float)(beats * sub);
    graph_popup_set_ticks(p, xs, n);
    n = 0;
    for (uint32_t b = 1; b <= beats && n < GPOPUP_MAX_POINTS; b++)
        xs[n++] = (float)b / (float)beats;
    graph_popup_set_marks(p, xs, n, 'K');
}

/* The widget's X step hook: the segment ending at point idx scaled by
 * DUCK_XSTEP_RATIO per detent, by at least its stride, rounded to the
 * stride. The value is held for synth_ui_duck_handle_encoder to write (the
 * setter clamps it); the returned X places the point until the re-seed. A
 * synced release does not step. */
static float duck_xstep(uint8_t idx, float x, long delta)
{
    if (idx < 1 || idx > 3 || (idx == 3 && duck_rel_synced())) return x;
    int32_t v[4];
    duck_read(v);
    float stride = s_duck_stride[idx];
    float seg = (float)v[idx];
    for (long n = delta; n > 0; --n) {
        float g = seg * DUCK_XSTEP_RATIO;
        seg = roundf(((g > seg + stride) ? g : seg + stride) / stride) * stride;
    }
    for (long n = delta; n < 0; ++n) {
        float g = seg / DUCK_XSTEP_RATIO;
        seg = roundf(((g < seg - stride) ? g : seg - stride) / stride) * stride;
    }
    if (seg < 0.0f) seg = 0.0f;
    s_duck_step_idx = idx;
    s_duck_step_val = (int32_t)seg;
    return x + (seg - (float)v[idx]) * s_duck_unit_ms[idx] / duck_span_ms(v, duck_bpm());
}

static void duck_ensure_init(void)
{
    if (s_duck_inited) return;
    /* Full-screen plot under the yellow context bar, as the ADSR editor. */
    graph_popup_init(&s_duck_popup, 0, ENV_TOPBAR_H, 128, (uint8_t)(64 - ENV_TOPBAR_H));
    graph_popup_set_style(&s_duck_popup, GPOPUP_STYLE_AHR);
    /* Attack and hold may be 0 ms: no spacing rule beyond the fields'. */
    graph_popup_set_min_x_gap(&s_duck_popup, 0.0f);
    graph_popup_set_xstep(&s_duck_popup, duck_xstep);
    s_duck_inited = true;
}

bool synth_ui_duck_is_active(void)
{
    return graph_popup_is_active(&s_duck_popup);
}

void synth_ui_duck_open(void)
{
    duck_ensure_init();
    int32_t v[4];
    duck_read_raw(s_duck_open_val);
    duck_read(v);
    graph_popup_open(&s_duck_popup, GPOPUP_MODE_EDIT, NULL);
    duck_seed(&s_duck_popup, v, duck_bpm());   /* cursor on A */
    s_force_redraw = true;
}

bool synth_ui_duck_handle_encoder(long delta)
{
    if (!graph_popup_is_active(&s_duck_popup)) return false;
    int32_t v[4];
    uint16_t bpm = duck_bpm();
    duck_read(v);
    duck_seed(&s_duck_popup, v, bpm);   /* a row edit or a load may have moved them */

    float y0 = s_duck_popup.points[1].y;
    s_duck_step_idx = 0;
    graph_popup_handle_encoder(&s_duck_popup, delta);
    if (s_duck_step_idx) {
        duck_write(s_duck_step_idx, s_duck_step_val);
    } else if (s_duck_popup.points[1].y != y0) {
        /* The widget moved the level, so the axis is Y: whole dB per detent. */
        bus_dyn_set_duck(BUS_DYN_DUCK_DEPTH, v[0] + (int32_t)delta);
    }
    duck_read(v);
    duck_seed(&s_duck_popup, v, bpm);
    return true;
}

bool synth_ui_duck_handle_button(bool is_long)
{
    if (!graph_popup_is_active(&s_duck_popup)) return false;
    gpopup_result_t r = is_long ? graph_popup_handle_button_long(&s_duck_popup)
                                : graph_popup_handle_button(&s_duck_popup);
    if (r == GPOPUP_RESULT_CANCELLED) {
        for (uint8_t i = 0; i < 4; i++) duck_write(i, s_duck_open_val[i]);
    }
    if (r != GPOPUP_RESULT_NONE) {
        graph_popup_close(&s_duck_popup);
        s_force_redraw = true;
    }
    return true;
}

bool synth_ui_duck_close_commit(void)
{
    if (!graph_popup_is_active(&s_duck_popup)) return false;
    graph_popup_close(&s_duck_popup);
    s_force_redraw = true;
    return true;
}

/* ── View ───────────────────────────────────────────────────────────────── */

uint32_t duck_view_signature(void)
{
    int32_t v[4];
    duck_read(v);
    uint16_t bpm = duck_bpm();
    uint8_t state[4] = {
        (uint8_t)bus_dyn_get_duck(BUS_DYN_DUCK_ON),
        (uint8_t)bus_dyn_duck_needs_split(),
        (uint8_t)bus_dyn_get_duck(BUS_DYN_DUCK_SRC),
        (uint8_t)bus_dyn_get_duck(BUS_DYN_DUCK_MODE),
    };
    uint32_t h = FNV1A_OFFSET;
    h = fnv1a_bytes(h, v, sizeof(v));
    h = fnv1a_bytes(h, &bpm, sizeof(bpm));
    h = fnv1a_bytes(h, state, sizeof(state));
    h = fnv1a_bytes(h, &s_duck_popup.cursor, sizeof(s_duck_popup.cursor));
    h = fnv1a_bytes(h, &s_duck_popup.editing_value, sizeof(s_duck_popup.editing_value));
    h = fnv1a_bytes(h, &s_duck_popup.adjust_axis_y, sizeof(s_duck_popup.adjust_axis_y));
    return h;
}

/* The top bar: the stage (DUCK or GATE) and source track, the selected point's values (">" marks the
 * one the encoder moves on the two-axis attack point), and in the small row
 * under the label the shape's length in beats, or OFF / SPLIT while the duck
 * does nothing. */
static void duck_build_view(env_view_t *ev, gpopup_t *plot)
{
    int32_t v[4];
    duck_read(v);
    uint16_t bpm = duck_bpm();
    *plot = s_duck_popup;
    duck_seed(plot, v, bpm);

    memset(ev, 0, sizeof(*ev));
    snprintf(ev->label, sizeof(ev->label), "%s Trk%u",
             bus_dyn_get_duck(BUS_DYN_DUCK_MODE) ? "GATE" : "DUCK",
             (unsigned)(uint8_t)(bus_dyn_get_duck(BUS_DYN_DUCK_SRC) + 1));

    if (!bus_dyn_get_duck(BUS_DYN_DUCK_ON)) {
        snprintf(ev->active, sizeof(ev->active), "OFF");
    } else if (bus_dyn_duck_needs_split()) {
        snprintf(ev->active, sizeof(ev->active), "SPLIT");
    } else {
        uint32_t hund = (duck_total_ms(v) * bpm + 300u) / 600u;   /* beats x 100 */
        if (hund > 9999u) hund = 9999u;
        snprintf(ev->active, sizeof(ev->active), "%u.%02ub",
                 (unsigned)(uint8_t)(hund / 100u), (unsigned)(uint8_t)(hund % 100u));
    }

    uint8_t c = plot->cursor;
    bool adj = plot->editing_value;
    uint8_t depth = SEQ_CLAMP_U8(v[0], 0, DUCK_DEPTH_TOP_DB);
    if (c == 1) {
        uint16_t att = SEQ_CLAMP_U16(v[1], 0, 999);
        snprintf(ev->mid, sizeof(ev->mid), "A%s%u.%ums %s%s%udB",
                 (adj && !plot->adjust_axis_y) ? ">" : "",
                 (unsigned)(att / 10u), (unsigned)(att % 10u),
                 (adj && plot->adjust_axis_y) ? ">" : "",
                 depth ? "-" : "", (unsigned)depth);
    } else if (c == 2) {
        snprintf(ev->mid, sizeof(ev->mid), "H%ums", (unsigned)SEQ_CLAMP_U16(v[2], 0, 9999));
    } else if (c == 3) {
        snprintf(ev->mid, sizeof(ev->mid), "R%ums", (unsigned)SEQ_CLAMP_U16(v[3], 0, 9999));
    }
}

void synth_ui_duck_view_draw(u8g2_t *u8g2)
{
    env_view_t ev;
    gpopup_t plot;
    duck_build_view(&ev, &plot);
    u8g2_ClearBuffer(u8g2);
    env_view_draw(u8g2, &ev, &plot);
}
