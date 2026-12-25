#include "graph_popup.h"
#include "display_draw.h"
#include "seq_clamp.h"
#include <string.h>
#include <stdio.h>

#define PLAIN_PAD_X     4
#define PLAIN_PAD_TOP   4
#define PLAIN_PAD_BOT   4
#define PLAIN_TITLE_H   8

#define TICK_LEN        2

#define ENVELOPE_PAD_X    TICK_LEN
#define ENVELOPE_PAD_TOP  2
#define ENVELOPE_PAD_BOT  (DISPLAY_HEIGHT - DISPLAY_HINT_STRIP_Y)

#define DEFAULT_MIN_X_GAP 0.004f
#define MAX_MIN_X_GAP     0.05f

#define ADJUST_STEP_PER_DETENT 0.02f

#define LETTER_W          5
#define LETTER_ASCENT     6
#define LETTER_SPACING_X  8
#define LETTER_SPACING_Y  8
#define LETTER_PAD        1
#define AHR_LETTER_PAD    2
#define Y_AXIS_W          1

#define MARK_LABEL_H      7

#define NOTHING_DRAWN_YET (-100)

typedef struct {
    uint8_t x, y, w, h;
} plot_rect_t;

typedef struct {
    int x, y;
} pixel_t;

static inline float clamp01(float v) { return SEQ_CLAMP_F32(v, 0.0f, 1.0f); }

static inline bool is_envelope(const gpopup_t *p)
{
    return p->style == GPOPUP_STYLE_ADSR || p->style == GPOPUP_STYLE_AHR;
}

static uint8_t first_selectable_point(const gpopup_t *p)
{
    return is_envelope(p) ? GPOPUP_POINT_ATTACK : GPOPUP_POINT_ORIGIN;
}

static bool point_y_editable(const gpopup_t *p, uint8_t idx)
{
    if (p->style == GPOPUP_STYLE_AHR)  return idx == GPOPUP_POINT_ATTACK;
    if (p->style == GPOPUP_STYLE_ADSR) return idx == GPOPUP_POINT_SUSTAIN;
    return true;
}

static bool point_x_editable(const gpopup_t *p, uint8_t idx)
{
    if (!is_envelope(p)) return true;
    if (idx == GPOPUP_POINT_ORIGIN) return false;
    if (p->style == GPOPUP_STYLE_ADSR && idx == GPOPUP_POINT_SUSTAIN) {
        return !p->sustain_x_locked;
    }
    return true;
}

static bool envelope_point_has_two_axes(const gpopup_t *p, uint8_t idx)
{
    return is_envelope(p) && point_x_editable(p, idx) && point_y_editable(p, idx);
}

static bool encoder_adjusts_y(const gpopup_t *p, uint8_t idx)
{
    bool x_editable = point_x_editable(p, idx);
    bool y_editable = point_y_editable(p, idx);
    if (x_editable != y_editable) return y_editable;
    return p->adjust_axis_y;
}

static void pin_envelope_levels(gpopup_t *p)
{
    gpopup_point_t *pt = p->points;

    pt[GPOPUP_POINT_ORIGIN] = (gpopup_point_t){ 0.0f, 0.0f };
    if (p->style == GPOPUP_STYLE_AHR) {
        pt[GPOPUP_POINT_ATTACK].y = clamp01(pt[GPOPUP_POINT_ATTACK].y);
        pt[GPOPUP_POINT_HOLD].y   = pt[GPOPUP_POINT_ATTACK].y;
    } else {
        pt[GPOPUP_POINT_ATTACK].y  = 1.0f;
        pt[GPOPUP_POINT_SUSTAIN].y = clamp01(pt[GPOPUP_POINT_SUSTAIN].y);
    }
    pt[GPOPUP_POINT_RELEASE].y = 0.0f;
}

static void enforce_min_x_gap(gpopup_t *p)
{
    gpopup_point_t *pt = p->points;

    for (uint8_t i = 1; i < p->num_points; ++i) {
        float lowest = pt[i - 1].x + p->min_x_gap;
        if (pt[i].x < lowest) pt[i].x = lowest;
        if (pt[i].x > 1.0f) pt[i].x = 1.0f;
    }
    for (int i = (int)p->num_points - 2; i >= 1; --i) {
        float highest = pt[i + 1].x - p->min_x_gap;
        if (pt[i].x > highest) pt[i].x = highest;
        if (pt[i].x < 0.0f) pt[i].x = 0.0f;
    }
}

static void constrain_envelope_points(gpopup_t *p)
{
    if (!is_envelope(p) || p->num_points < GPOPUP_ENVELOPE_POINTS) return;
    pin_envelope_levels(p);
    enforce_min_x_gap(p);
}

void graph_popup_init(gpopup_t *p, uint8_t x, uint8_t y, uint8_t w, uint8_t h)
{
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->x = x;
    p->y = y;
    p->w = w;
    p->h = h;
    p->mode = GPOPUP_MODE_VIEW;
    p->active = false;
    p->min_x_gap = DEFAULT_MIN_X_GAP;
}

void graph_popup_set_min_x_gap(gpopup_t *p, float gap)
{
    if (!p) return;
    p->min_x_gap = SEQ_CLAMP_F32(gap, 0.0f, MAX_MIN_X_GAP);
}

static void move_cursor_onto_selectable_point(gpopup_t *p)
{
    const uint8_t n = p->num_points;
    const uint8_t first = first_selectable_point(p);
    if (p->cursor >= n) p->cursor = (n > 0) ? (uint8_t)(n - 1) : 0;
    if (p->cursor < first && first < n) p->cursor = first;
}

static void park_cursor_on_origin(gpopup_t *p)
{
    p->cursor = GPOPUP_POINT_ORIGIN;
}

void graph_popup_set_points(gpopup_t *p, const gpopup_point_t *pts, uint8_t n)
{
    if (!p) return;
    if (n > GPOPUP_MAX_POINTS) n = GPOPUP_MAX_POINTS;
    if (pts) {
        for (uint8_t i = 0; i < n; ++i) {
            p->points[i].x = clamp01(pts[i].x);
            p->points[i].y = clamp01(pts[i].y);
        }
    }
    p->num_points = n;
    move_cursor_onto_selectable_point(p);
    constrain_envelope_points(p);
}

void graph_popup_open(gpopup_t *p, gpopup_mode_t mode, const char *title)
{
    if (!p) return;
    p->mode = mode;
    p->title = title;
    park_cursor_on_origin(p);
    p->editing_value = false;
    p->adjust_axis_y = true;
    p->active = true;
}

void graph_popup_set_style(gpopup_t *p, gpopup_style_t style)
{
    if (!p) return;
    p->style = style;
}

static uint8_t copy_x_positions(float dst[GPOPUP_MAX_POINTS], const float *xs, uint8_t n)
{
    if (!xs) return 0;
    if (n > GPOPUP_MAX_POINTS) n = GPOPUP_MAX_POINTS;
    for (uint8_t i = 0; i < n; ++i) dst[i] = clamp01(xs[i]);
    return n;
}

void graph_popup_set_ticks(gpopup_t *p, const float *xs, uint8_t n)
{
    if (!p) return;
    p->num_ticks = copy_x_positions(p->tick_xs, xs, n);
}

void graph_popup_set_marks(gpopup_t *p, const float *xs, uint8_t n, char label)
{
    if (!p) return;
    p->num_marks = copy_x_positions(p->mark_xs, xs, n);
    p->mark_label = label;
}

void graph_popup_set_sustain_x_locked(gpopup_t *p, bool lock)
{
    if (!p) return;
    p->sustain_x_locked = lock;
}

void graph_popup_set_shape(gpopup_t *p, gpopup_shape_fn fn)
{
    if (!p) return;
    p->segment_shape = fn;
}

void graph_popup_set_step_x(gpopup_t *p, gpopup_step_x_fn fn)
{
    if (!p) return;
    p->step_x = fn;
}

void graph_popup_close(gpopup_t *p)
{
    if (!p) return;
    p->active = false;
    p->editing_value = false;
}

bool graph_popup_is_active(const gpopup_t *p)
{
    return p && p->active;
}

uint8_t graph_popup_get_points(const gpopup_t *p, gpopup_point_t *out, uint8_t max_out)
{
    if (!p) return 0;
    uint8_t n = p->num_points;
    if (out) {
        if (n > max_out) n = max_out;
        memcpy(out, p->points, n * sizeof(gpopup_point_t));
    }
    return n;
}

static plot_rect_t plot_rect_inside_box(const gpopup_t *p)
{
    uint8_t pad_x   = PLAIN_PAD_X;
    uint8_t pad_top = PLAIN_PAD_TOP + (p->title ? PLAIN_TITLE_H : 0);
    uint8_t pad_bot = PLAIN_PAD_BOT;
    if (is_envelope(p)) {
        pad_x   = ENVELOPE_PAD_X;
        pad_top = ENVELOPE_PAD_TOP;
        pad_bot = ENVELOPE_PAD_BOT;
    }
    return (plot_rect_t){
        .x = (uint8_t)(p->x + pad_x),
        .y = (uint8_t)(p->y + pad_top),
        .w = (uint8_t)(p->w - 2 * pad_x),
        .h = (uint8_t)(p->h - pad_top - pad_bot),
    };
}

static int plot_baseline(plot_rect_t plot) { return plot.y + plot.h - 1; }
static int plot_right(plot_rect_t plot)    { return plot.x + plot.w - 1; }

static int column_of(plot_rect_t plot, float x_norm)
{
    return (int)(plot.x + clamp01(x_norm) * (plot.w - 1));
}

static int row_of(plot_rect_t plot, float y_norm)
{
    return (int)(plot.y + (1.0f - clamp01(y_norm)) * (plot.h - 1));
}

static inline pixel_t pixel_of(plot_rect_t plot, const gpopup_point_t *pt)
{
    return (pixel_t){ column_of(plot, pt->x), row_of(plot, pt->y) };
}

static int segment_row_at(const gpopup_t *p, plot_rect_t plot, uint8_t end_idx,
                          pixel_t start, pixel_t end, int column)
{
    const int span = end.x - start.x;
    if (span <= 0) return end.y;
    if (p->segment_shape) {
        const float start_level = clamp01(p->points[end_idx - 1].y);
        const float end_level   = clamp01(p->points[end_idx].y);
        const float progress    = (float)(column - start.x) / (float)span;
        return row_of(plot, p->segment_shape(start_level, end_level, progress));
    }
    return start.y + ((end.y - start.y) * (column - start.x)) / span;
}

static int curve_row_at(const gpopup_t *p, plot_rect_t plot, int column)
{
    pixel_t start = pixel_of(plot, &p->points[0]);
    if (column <= start.x) return start.y;
    for (uint8_t i = 1; i < p->num_points; ++i) {
        const pixel_t end = pixel_of(plot, &p->points[i]);
        if (column <= end.x) return segment_row_at(p, plot, i, start, end, column);
        start = end;
    }
    return start.y;
}

static int curve_row_inside_plot(const gpopup_t *p, plot_rect_t plot, int column)
{
    return SEQ_CLAMP_INT(curve_row_at(p, plot, column), plot.y, plot_baseline(plot));
}

static int last_point_column(const gpopup_t *p, plot_rect_t plot)
{
    return column_of(plot, p->points[p->num_points - 1].x);
}

static void clear_box(u8g2_t *u8g2, const gpopup_t *p)
{
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    u8g2_DrawBox(u8g2, p->x, p->y, p->w, p->h);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_frame_and_title(u8g2_t *u8g2, const gpopup_t *p)
{
    u8g2_DrawRFrame(u8g2, p->x, p->y, p->w, p->h, 2);
    if (p->title) {
        u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
        u8g2_DrawStr(u8g2, (uint8_t)(p->x + 3), (uint8_t)(p->y + 7), p->title);
    }
}

static void draw_axes(u8g2_t *u8g2, plot_rect_t plot)
{
    u8g2_DrawHLine(u8g2, plot.x, (uint8_t)plot_baseline(plot), plot.w);
    u8g2_DrawVLine(u8g2, plot.x, plot.y, plot.h);
}

static void fill_under_curve(u8g2_t *u8g2, const gpopup_t *p, plot_rect_t plot)
{
    const int baseline = plot_baseline(plot);
    const int last_column = last_point_column(p, plot);

    for (int column = plot.x; column <= last_column; ++column) {
        int row = curve_row_inside_plot(p, plot, column);
        if (row < baseline) {
            u8g2_DrawVLine(u8g2, (uint8_t)column, (uint8_t)row, (uint8_t)(baseline - row));
        }
    }
}

static void draw_shaped_curve(u8g2_t *u8g2, const gpopup_t *p, plot_rect_t plot)
{
    const int last_column = last_point_column(p, plot);
    pixel_t prev = pixel_of(plot, &p->points[0]);

    for (int column = prev.x; column <= last_column; ++column) {
        pixel_t here = { column, curve_row_inside_plot(p, plot, column) };
        u8g2_DrawLine(u8g2, prev.x, prev.y, here.x, here.y);
        prev = here;
    }
}

static void draw_straight_segments(u8g2_t *u8g2, const gpopup_t *p, plot_rect_t plot)
{
    pixel_t prev = { 0, 0 };
    for (uint8_t i = 0; i < p->num_points; ++i) {
        const pixel_t here = pixel_of(plot, &p->points[i]);
        if (i > 0) u8g2_DrawLine(u8g2, prev.x, prev.y, here.x, here.y);
        prev = here;
    }
}

static void draw_inverted_dotted_column(u8g2_t *u8g2, plot_rect_t plot, int column)
{
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_XOR);
    for (int row = plot.y; row < plot_baseline(plot); row += 2) {
        u8g2_DrawPixel(u8g2, (uint8_t)column, (uint8_t)row);
    }
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_marks(u8g2_t *u8g2, const gpopup_t *p, plot_rect_t plot)
{
    const char label[2] = { p->mark_label, '\0' };
    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
    const int label_w = (int)u8g2_GetStrWidth(u8g2, label);
    int prev_label_end = NOTHING_DRAWN_YET;

    for (uint8_t i = 0; i < p->num_marks; ++i) {
        const int column = column_of(plot, p->mark_xs[i]);
        draw_inverted_dotted_column(u8g2, plot, column);
        if (!p->mark_label) continue;

        const int right_of_line = column + 2;
        const int left_of_line  = column - 1 - label_w;
        const bool fits_right   = right_of_line + label_w <= plot_right(plot);
        const int label_x       = fits_right ? right_of_line : left_of_line;
        if (label_x - 1 <= prev_label_end) continue;
        prev_label_end = label_x + label_w;

        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
        u8g2_DrawBox(u8g2, (uint8_t)(label_x - 1), plot.y, (uint8_t)(label_w + 1), MARK_LABEL_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
        u8g2_DrawStr(u8g2, (uint8_t)label_x, (uint8_t)(plot.y + MARK_LABEL_H - 1), label);
    }
}

static void draw_time_ticks(u8g2_t *u8g2, const gpopup_t *p, plot_rect_t plot)
{
    for (uint8_t i = 0; i < p->num_ticks; ++i) {
        u8g2_DrawVLine(u8g2, (uint8_t)column_of(plot, p->tick_xs[i]),
                       (uint8_t)(plot_baseline(plot) + 1), TICK_LEN);
    }
}

static void draw_quarter_level_ticks(u8g2_t *u8g2, plot_rect_t plot)
{
    if (plot.x < TICK_LEN) return;
    for (int quarter = 1; quarter < 4; ++quarter) {
        int row = plot.y + (quarter * (plot.h - 1)) / 4;
        u8g2_DrawHLine(u8g2, (uint8_t)(plot.x - TICK_LEN), (uint8_t)row, TICK_LEN);
    }
}

static char envelope_point_letter(const gpopup_t *p, uint8_t idx)
{
    static const char adsr_letters[GPOPUP_ENVELOPE_POINTS] = {
        [GPOPUP_POINT_ATTACK] = 'A', [GPOPUP_POINT_SUSTAIN] = 'S', [GPOPUP_POINT_RELEASE] = 'R',
    };
    static const char ahr_letters[GPOPUP_ENVELOPE_POINTS] = {
        [GPOPUP_POINT_ATTACK] = 'A', [GPOPUP_POINT_HOLD] = 'H', [GPOPUP_POINT_RELEASE] = 'R',
    };
    if (p->style == GPOPUP_STYLE_AHR) return ahr_letters[idx];

    const bool adjusting_decay_time = idx == GPOPUP_POINT_SUSTAIN && idx == p->cursor
                                      && p->editing_value && !encoder_adjusts_y(p, idx);
    return adjusting_decay_time ? 'D' : adsr_letters[idx];
}

static void fill_behind_letter(u8g2_t *u8g2, pixel_t letter, int pad)
{
    u8g2_DrawBox(u8g2, (uint8_t)(letter.x - pad),
                 (uint8_t)(letter.y - (LETTER_ASCENT - 1) - pad),
                 (uint8_t)(LETTER_W + 2 * pad), (uint8_t)(LETTER_ASCENT + 2 * pad));
}

static pixel_t place_letter(const gpopup_t *p, plot_rect_t plot,
                            pixel_t marker, pixel_t prev_letter)
{
    const int above_marker = marker.y - 4;
    const int below_marker = marker.y + 11;
    const bool room_above  = above_marker >= plot.y + LETTER_ASCENT;
    pixel_t letter = { marker.x - LETTER_W / 2, room_above ? above_marker : below_marker };

    int leftmost = plot.x;
    if (p->style == GPOPUP_STYLE_AHR) {
        leftmost += Y_AXIS_W + AHR_LETTER_PAD;
        const bool same_row = letter.y > prev_letter.y - LETTER_SPACING_Y
                              && letter.y < prev_letter.y + LETTER_SPACING_Y;
        if (same_row && letter.x < prev_letter.x + LETTER_SPACING_X) {
            letter.x = prev_letter.x + LETTER_SPACING_X;
        }
    }
    letter.x = SEQ_CLAMP_INT(letter.x, leftmost, plot.x + plot.w - LETTER_W);
    return letter;
}

static void draw_point_letter(u8g2_t *u8g2, const gpopup_t *p, uint8_t idx, pixel_t at)
{
    const char text[2] = { envelope_point_letter(p, idx), '\0' };

    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    if (p->style == GPOPUP_STYLE_AHR) {
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
        fill_behind_letter(u8g2, at, AHR_LETTER_PAD);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    }
    if (idx == p->cursor) {
        fill_behind_letter(u8g2, at, LETTER_PAD);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    }
    u8g2_DrawStr(u8g2, (uint8_t)at.x, (uint8_t)at.y, text);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_point_marker(u8g2_t *u8g2, const gpopup_t *p, uint8_t idx, pixel_t at)
{
    if (idx == p->cursor) {
        u8g2_DrawDisc(u8g2, at.x, at.y, 2, U8G2_DRAW_ALL);
        if (p->editing_value) {
            u8g2_DrawCircle(u8g2, at.x, at.y, 4, U8G2_DRAW_ALL);
        }
    } else if (idx >= first_selectable_point(p)) {
        u8g2_DrawFrame(u8g2, at.x - 1, at.y - 1, 3, 3);
    }
}

static void draw_points(u8g2_t *u8g2, const gpopup_t *p, plot_rect_t plot)
{
    pixel_t prev_letter = { NOTHING_DRAWN_YET, NOTHING_DRAWN_YET };

    for (uint8_t i = 0; i < p->num_points; ++i) {
        const pixel_t marker = pixel_of(plot, &p->points[i]);
        if (is_envelope(p) && i >= GPOPUP_POINT_ATTACK && i <= GPOPUP_POINT_RELEASE) {
            const pixel_t letter = place_letter(p, plot, marker, prev_letter);
            draw_point_letter(u8g2, p, i, letter);
            prev_letter = letter;
        }
        draw_point_marker(u8g2, p, i, marker);
    }
}

static uint8_t to_percent(float norm)
{
    return SEQ_CLAMP_U8((int)(clamp01(norm) * 100.0f + 0.5f), 0, 100);
}

static void draw_percent_readout(u8g2_t *u8g2, const gpopup_t *p)
{
    char text[16];
    const gpopup_point_t *pt = &p->points[p->cursor];
    snprintf(text, sizeof(text), "%c %d,%d",
             p->adjust_axis_y ? 'V' : 'H', to_percent(pt->x), to_percent(pt->y));
    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    uint8_t text_w = (uint8_t)u8g2_GetStrWidth(u8g2, text);
    u8g2_DrawStr(u8g2, (uint8_t)(p->x + p->w - text_w - 3), (uint8_t)(p->y + p->h - 3), text);
}

void graph_popup_draw(u8g2_t *u8g2, const gpopup_t *p)
{
    if (!u8g2 || !p || !p->active) return;

    const bool envelope = is_envelope(p);
    const plot_rect_t plot = plot_rect_inside_box(p);

    clear_box(u8g2, p);
    if (!envelope) draw_frame_and_title(u8g2, p);
    draw_axes(u8g2, plot);

    if (p->num_points == 0) return;

    if (envelope) fill_under_curve(u8g2, p, plot);
    if (p->segment_shape && p->num_points > 1) {
        draw_shaped_curve(u8g2, p, plot);
    } else {
        draw_straight_segments(u8g2, p, plot);
    }

    if (p->style == GPOPUP_STYLE_AHR && p->num_marks > 0) draw_marks(u8g2, p, plot);
    if (envelope) {
        draw_time_ticks(u8g2, p, plot);
        draw_quarter_level_ticks(u8g2, plot);
    }

    if (p->mode == GPOPUP_MODE_EDIT) {
        draw_points(u8g2, p, plot);
        if (!envelope && p->editing_value && p->cursor < p->num_points) {
            draw_percent_readout(u8g2, p);
        }
    }
}

static void move_cursor(gpopup_t *p, long detents)
{
    p->cursor = (uint8_t)SEQ_CLAMP_INT((long)p->cursor + detents,
                                       first_selectable_point(p), (long)p->num_points - 1);
}

static void adjust_selected_point(gpopup_t *p, long detents)
{
    gpopup_point_t *pt = &p->points[p->cursor];
    const float step = (float)detents * ADJUST_STEP_PER_DETENT;

    if (encoder_adjusts_y(p, p->cursor)) {
        if (point_y_editable(p, p->cursor)) pt->y = clamp01(pt->y + step);
    } else if (point_x_editable(p, p->cursor)) {
        pt->x = clamp01(p->step_x ? p->step_x(p->cursor, pt->x, detents) : pt->x + step);
    }
    constrain_envelope_points(p);
}

gpopup_result_t graph_popup_handle_encoder(gpopup_t *p, long delta)
{
    if (!p || !p->active || delta == 0) return GPOPUP_RESULT_NONE;
    if (p->mode != GPOPUP_MODE_EDIT || p->num_points == 0) return GPOPUP_RESULT_NONE;

    if (p->editing_value) {
        adjust_selected_point(p, delta);
    } else {
        move_cursor(p, delta);
    }
    return GPOPUP_RESULT_NONE;
}

static void cycle_select_y_x(gpopup_t *p)
{
    if (!p->editing_value) {
        p->editing_value = true;
        p->adjust_axis_y = true;
    } else if (p->adjust_axis_y) {
        p->adjust_axis_y = false;
    } else {
        p->editing_value = false;
        p->adjust_axis_y = true;
    }
}

gpopup_result_t graph_popup_handle_button(gpopup_t *p)
{
    if (!p || !p->active) return GPOPUP_RESULT_NONE;
    if (p->mode != GPOPUP_MODE_EDIT) return GPOPUP_RESULT_CONFIRMED;

    if (envelope_point_has_two_axes(p, p->cursor)) {
        cycle_select_y_x(p);
    } else {
        p->editing_value = !p->editing_value;
    }
    return GPOPUP_RESULT_NONE;
}

gpopup_result_t graph_popup_handle_button_long(gpopup_t *p)
{
    if (!p || !p->active) return GPOPUP_RESULT_NONE;
    return GPOPUP_RESULT_CANCELLED;
}
