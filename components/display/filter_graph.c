#include "filter_graph.h"
#include "display_draw.h"
#include "seq_clamp.h"
#include "seq_model.h"
#include <math.h>
#include <stdio.h>

#define FG_TOPBAR_H    16
#define FG_PLOT_W      DISPLAY_WIDTH
#define FG_PLOT_H      (DISPLAY_HEIGHT - FG_TOPBAR_H)
#define FG_PLOT_TOP    FG_TOPBAR_H
#define FG_PLOT_BOTTOM (FG_PLOT_TOP + FG_PLOT_H - 1)

#define FG_FIELD_H        11
#define FG_FIELD_PAD_X     2
#define FG_FIELD_BASELINE  8
#define FG_FIELD_RIGHT_X  (DISPLAY_WIDTH - FG_FIELD_PAD_X)

#define FG_CHECKBOX_W     7
#define FG_CHECKBOX_GAP   4

#define FG_PASSBAND_HEIGHT 0.75f
#define FG_CURVE_SAMPLES   24

#define ENGINE_SAMPLE_RATE_HZ 48000.0f
#define PHASER_STAGES         6
#define PHASER_MAX_FEEDBACK   0.85f

#define DIVIDE_BY_ZERO_GUARD  1e-12f

typedef struct {
    float re, im;
} complex_t;

typedef struct {
    uint8_t x, y;
} curve_sample_t;

static const char * const s_type_names[SEQ_FILTER_COUNT] = {
    [SEQ_FILTER_NONE]  = "NONE",  [SEQ_FILTER_LPF]   = "LPF",
    [SEQ_FILTER_BPF]   = "BPF",   [SEQ_FILTER_HPF]   = "HPF",
    [SEQ_FILTER_LPF24] = "LPF24", [SEQ_FILTER_NOTCH] = "NOTCH",
    [SEQ_FILTER_PHASER] = "PHASR",
};

static float biquad_denominator(float freq_ratio, float q)
{
    float real = 1.0f - freq_ratio * freq_ratio;
    float imag = freq_ratio / q;
    return sqrtf(real * real + imag * imag + DIVIDE_BY_ZERO_GUARD);
}

static float lowpass_gain(float freq_ratio, float q)
{
    return 1.0f / biquad_denominator(freq_ratio, q);
}

static float highpass_gain(float freq_ratio, float q)
{
    return freq_ratio * freq_ratio / biquad_denominator(freq_ratio, q);
}

static float bandpass_gain(float freq_ratio, float q)
{
    return freq_ratio / q / biquad_denominator(freq_ratio, q);
}

static float notch_gain(float freq_ratio, float q)
{
    return fabsf(1.0f - freq_ratio * freq_ratio) / biquad_denominator(freq_ratio, q);
}

static inline complex_t complex_mul(complex_t a, complex_t b)
{
    return (complex_t){ a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re };
}

static inline complex_t complex_div(complex_t a, complex_t b)
{
    float norm = b.re * b.re + b.im * b.im + DIVIDE_BY_ZERO_GUARD;
    return (complex_t){ (a.re * b.re + a.im * b.im) / norm,
                        (a.im * b.re - a.re * b.im) / norm };
}

static float phaser_gain(float hz, float center_hz, float q)
{
    const float t = tanf((float)M_PI * center_hz / ENGINE_SAMPLE_RATE_HZ);
    const float allpass_coef = (t - 1.0f) / (t + 1.0f);
    float feedback = PHASER_MAX_FEEDBACK * (q - FGRAPH_RES_MIN) / (FGRAPH_RES_MAX - FGRAPH_RES_MIN);
    feedback = SEQ_CLAMP_F32(feedback, 0.0f, PHASER_MAX_FEEDBACK);

    const float omega = 2.0f * (float)M_PI * hz / ENGINE_SAMPLE_RATE_HZ;
    const complex_t one_sample_delay = { cosf(omega), -sinf(omega) };

    const complex_t stage = complex_div(
        (complex_t){ allpass_coef + one_sample_delay.re, one_sample_delay.im },
        (complex_t){ 1.0f + allpass_coef * one_sample_delay.re,
                     allpass_coef * one_sample_delay.im });

    complex_t chain = stage;
    for (int i = 1; i < PHASER_STAGES; i++) chain = complex_mul(chain, stage);

    const complex_t loop = complex_mul(chain, one_sample_delay);
    const complex_t wet = complex_div(
        chain, (complex_t){ 1.0f - feedback * loop.re, -feedback * loop.im });

    const complex_t half_dry_half_wet = { 0.5f * (1.0f + wet.re), 0.5f * wet.im };
    return sqrtf(half_dry_half_wet.re * half_dry_half_wet.re
                 + half_dry_half_wet.im * half_dry_half_wet.im);
}

static float filter_gain(uint8_t type, float hz, float cutoff_hz, float q)
{
    if (cutoff_hz < 1.0f) cutoff_hz = 1.0f;
    float freq_ratio = hz / cutoff_hz;
    if (freq_ratio < 1e-4f) freq_ratio = 1e-4f;

    switch (type) {
        case SEQ_FILTER_LPF:    return lowpass_gain(freq_ratio, q);
        case SEQ_FILTER_LPF24: {
            float one_biquad = lowpass_gain(freq_ratio, q);
            return one_biquad * one_biquad;
        }
        case SEQ_FILTER_HPF:    return highpass_gain(freq_ratio, q);
        case SEQ_FILTER_BPF:    return bandpass_gain(freq_ratio, q);
        case SEQ_FILTER_NOTCH:  return notch_gain(freq_ratio, q);
        case SEQ_FILTER_PHASER: return phaser_gain(hz, cutoff_hz, q);
        default:                return 1.0f;
    }
}

static float norm_to_hz(float norm)
{
    return FGRAPH_CUTOFF_HZ_MIN *
           powf(FGRAPH_CUTOFF_HZ_MAX / FGRAPH_CUTOFF_HZ_MIN, norm);
}

static float norm_to_q(float norm)
{
    return FGRAPH_RES_MIN + norm * (FGRAPH_RES_MAX - FGRAPH_RES_MIN);
}

static void highlight_field(u8g2_t *u8g2, uint8_t x, uint8_t top, uint8_t w, bool editing)
{
    const uint8_t box_x = (uint8_t)(x - FG_FIELD_PAD_X);
    const uint8_t box_w = (uint8_t)(w + 2 * FG_FIELD_PAD_X);
    if (editing) {
        u8g2_DrawBox(u8g2, box_x, top, box_w, FG_FIELD_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    } else {
        u8g2_DrawRFrame(u8g2, box_x, top, box_w, FG_FIELD_H, 1);
    }
}

static void draw_text_field(u8g2_t *u8g2, uint8_t x, uint8_t top, const char *text,
                            bool selected, bool editing)
{
    if (selected) {
        highlight_field(u8g2, x, top, (uint8_t)u8g2_GetStrWidth(u8g2, text), editing);
    }
    u8g2_DrawStr(u8g2, x, (uint8_t)(top + FG_FIELD_BASELINE), text);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_enable_checkbox(u8g2_t *u8g2, uint8_t x, bool checked,
                                 bool selected, bool editing)
{
    const uint8_t top = 2;

    if (selected) highlight_field(u8g2, x, 0, FG_CHECKBOX_W, editing);
    u8g2_DrawFrame(u8g2, x, top, FG_CHECKBOX_W, FG_CHECKBOX_W);
    if (checked) u8g2_DrawBox(u8g2, (uint8_t)(x + 2), top + 2, 3, 3);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static uint8_t right_aligned_x(u8g2_t *u8g2, const char *text)
{
    return (uint8_t)(FG_FIELD_RIGHT_X - (uint8_t)u8g2_GetStrWidth(u8g2, text));
}

static void draw_cutoff_or_q_readout(u8g2_t *u8g2, const filter_graph_t *fg)
{
    char text[12];
    const float cutoff_hz = norm_to_hz(fg->cutoff_norm);

    if (fg->cursor == FGRAPH_FLD_RESONANCE) {
        snprintf(text, sizeof(text), "Q:%.1f", (double)norm_to_q(fg->resonance_norm));
    } else if (cutoff_hz >= 1000.0f) {
        snprintf(text, sizeof(text), "%.1fk", (double)(cutoff_hz / 1000.0f));
    } else {
        snprintf(text, sizeof(text), "%uHz", (unsigned)cutoff_hz);
    }

    const bool selected = fg->cursor == FGRAPH_FLD_CUTOFF || fg->cursor == FGRAPH_FLD_RESONANCE;
    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    draw_text_field(u8g2, right_aligned_x(u8g2, text), 0, text, selected, fg->editing);
}

static void draw_type_and_enable(u8g2_t *u8g2, const filter_graph_t *fg)
{
    const char *type_name = (fg->filter_type < SEQ_FILTER_COUNT)
                            ? s_type_names[fg->filter_type] : "?";

    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    const uint8_t name_w = (uint8_t)u8g2_GetStrWidth(u8g2, type_name);
    uint8_t group_w = name_w;
    if (fg->show_toggles) group_w += FG_CHECKBOX_GAP + FG_CHECKBOX_W;
    const uint8_t name_x = (uint8_t)((DISPLAY_WIDTH - group_w) / 2);

    draw_text_field(u8g2, name_x, 0, type_name,
                    fg->show_toggles && fg->cursor == FGRAPH_FLD_TYPE, fg->editing);
    if (fg->show_toggles) {
        draw_enable_checkbox(u8g2, (uint8_t)(name_x + name_w + FG_CHECKBOX_GAP), fg->enabled,
                             fg->cursor == FGRAPH_FLD_ENABLE, fg->editing);
    }
}

static void draw_topbar(u8g2_t *u8g2, const filter_graph_t *fg)
{
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    u8g2_DrawStr(u8g2, 2, FG_FIELD_BASELINE, fg->label);
    draw_cutoff_or_q_readout(u8g2, fg);
    draw_type_and_enable(u8g2, fg);
    u8g2_DrawHLine(u8g2, 0, FG_TOPBAR_H - 1, DISPLAY_WIDTH);
}

static void draw_field_over_plot(u8g2_t *u8g2, uint8_t top, const char *text,
                                 bool selected, bool editing)
{
    const uint8_t x = right_aligned_x(u8g2, text);

    u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    u8g2_DrawBox(u8g2, (uint8_t)(x - FG_FIELD_PAD_X), top,
                 (uint8_t)(DISPLAY_WIDTH - x + FG_FIELD_PAD_X), FG_FIELD_H);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    draw_text_field(u8g2, x, top, text, selected, editing);
}

static void draw_ks_fields(u8g2_t *u8g2, const filter_graph_t *fg)
{
    char text[12];
    const float feedback = fg->ks_feedback_norm;
    const double feedback_percent = (double)(feedback * 100.0f);

    if (feedback >= 1.0f) {
        snprintf(text, sizeof(text), "FB:100%%");
    } else if (feedback >= 0.99f) {
        snprintf(text, sizeof(text), "FB:%.2f%%", feedback_percent);
    } else {
        snprintf(text, sizeof(text), "FB:%.1f%%", feedback_percent);
    }
    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    draw_field_over_plot(u8g2, FG_PLOT_TOP, text,
                         fg->cursor == FGRAPH_FLD_KS_FEEDBACK, fg->editing);

    snprintf(text, sizeof(text), "DT:%.2f", (double)fg->ks_duty);
    draw_field_over_plot(u8g2, FG_PLOT_TOP + FG_FIELD_H, text,
                         fg->cursor == FGRAPH_FLD_KS_DUTY, fg->editing);
}

static void draw_off_line(u8g2_t *u8g2)
{
    const uint8_t middle_y = FG_PLOT_TOP + FG_PLOT_H / 2;
    u8g2_DrawHLine(u8g2, 0, middle_y, FG_PLOT_W);
    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    uint8_t text_w = (uint8_t)u8g2_GetStrWidth(u8g2, "OFF");
    u8g2_DrawStr(u8g2, (uint8_t)((FG_PLOT_W - text_w) / 2), middle_y - 2, "OFF");
}

static float sample_position(int sample)
{
    return (float)sample / (float)(FG_CURVE_SAMPLES - 1);
}

static const float *cached_sample_frequencies(void)
{
    static float s_hz[FG_CURVE_SAMPLES];
    static bool  s_filled = false;
    if (!s_filled) {
        for (int i = 0; i < FG_CURVE_SAMPLES; i++) s_hz[i] = norm_to_hz(sample_position(i));
        s_filled = true;
    }
    return s_hz;
}

static void sample_response(const filter_graph_t *fg, curve_sample_t samples[FG_CURVE_SAMPLES])
{
    const float *sample_hz = cached_sample_frequencies();
    const float cutoff_hz = norm_to_hz(fg->cutoff_norm);
    const float q = norm_to_q(fg->resonance_norm);
    const int full_height = FG_PLOT_H - 2;

    for (int i = 0; i < FG_CURVE_SAMPLES; i++) {
        float height = filter_gain(fg->filter_type, sample_hz[i], cutoff_hz, q) * FG_PASSBAND_HEIGHT;
        height = SEQ_CLAMP_F32(height, 0.0f, 1.0f);
        const uint8_t height_px = (uint8_t)(height * (float)full_height + 0.5f);
        samples[i].x = (uint8_t)(sample_position(i) * (float)(FG_PLOT_W - 1));
        samples[i].y = (uint8_t)(FG_PLOT_TOP + full_height - height_px);
    }
}

static int interpolate_y(curve_sample_t from, curve_sample_t to, int x)
{
    const int span = to.x - from.x;
    if (span < 1) return from.y;
    return from.y + (to.y - from.y) * (x - from.x) / span;
}

static void draw_response_curve(u8g2_t *u8g2, const filter_graph_t *fg)
{
    curve_sample_t samples[FG_CURVE_SAMPLES];
    sample_response(fg, samples);

    int segment = 0;
    for (uint8_t x = 0; x < FG_PLOT_W; x++) {
        while (segment < FG_CURVE_SAMPLES - 2 && samples[segment + 1].x <= x) segment++;
        int y = interpolate_y(samples[segment], samples[segment + 1], x);
        y = SEQ_CLAMP_INT(y, FG_PLOT_TOP, FG_PLOT_BOTTOM);
        u8g2_DrawVLine(u8g2, x, (uint8_t)y, (uint8_t)(FG_PLOT_BOTTOM - y + 1));
    }
}

static void draw_inverted_cutoff_line(u8g2_t *u8g2, float cutoff_norm)
{
    uint8_t x = (uint8_t)(cutoff_norm * (float)(FG_PLOT_W - 1));
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_XOR);
    u8g2_DrawVLine(u8g2, x, FG_PLOT_TOP, FG_PLOT_H - 1);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

void filter_graph_draw(u8g2_t *u8g2, const filter_graph_t *fg)
{
    if (!u8g2 || !fg) return;

    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    draw_topbar(u8g2, fg);

    if (fg->enabled) {
        draw_response_curve(u8g2, fg);
        draw_inverted_cutoff_line(u8g2, fg->cutoff_norm);
    } else {
        draw_off_line(u8g2);
    }
    if (fg->show_ks_fields) draw_ks_fields(u8g2, fg);
}
