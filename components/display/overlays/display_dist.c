#include "display_dist.h"
#include "display_draw.h"
#include "seq_clamp.h"
#include <math.h>
#include <stdio.h>

#define DIST_DIVIDER_X      60
#define DIST_ROW_TEXT_X     64
#define DIST_ROW_RIGHT_X   127
#define DIST_EDIT_CARET_X  123

#define DIST_PLOT_LEFT       4
#define DIST_PLOT_HALF_W    25
#define DIST_PLOT_CENTER_Y  35
#define DIST_PLOT_HALF_H    19
#define DIST_PLOT_TOP       (DIST_PLOT_CENTER_Y - DIST_PLOT_HALF_H)
#define DIST_PLOT_BOTTOM    (DIST_PLOT_CENTER_Y + DIST_PLOT_HALF_H)

static float hard_limit(float v) { return SEQ_CLAMP_F32(v, -1.0f, 1.0f); }

static float dist_pass_clip(float x, float drive)
{
    float v = hard_limit(x * drive);
    return v * (1.0f - v * v * (1.0f / 3.0f));
}

static float dist_pass_fold(float x, float drive)
{
    float phase = x * drive + 1.0f;
    phase -= 4.0f * floorf(phase * 0.25f);
    return 1.0f - fabsf(phase - 2.0f);
}

static float dist_pass_crush(float x, float drive, uint8_t bits)
{
    float v = hard_limit(x * drive);
    if (bits >= DIST_BITS_MIN && bits < DIST_BITS_MAX) {
        float steps_per_unit = (float)(1u << (bits - 1u));
        v = floorf(v * steps_per_unit + 0.5f) / steps_per_unit;
    }
    return v;
}

static float engine_dist_block_fully_wet(const seq_dist_t *d, float x)
{
    const float drive = (float)d->drive;
    if (d->stages & SEQ_DIST_STAGE_CLIP)  x = dist_pass_clip(x, drive);
    if (d->stages & SEQ_DIST_STAGE_FOLD)  x = dist_pass_fold(x, drive);
    if (d->stages & SEQ_DIST_STAGE_CRUSH) x = dist_pass_crush(x, drive, d->bits);
    return x;
}

static void draw_dotted_unity_diagonal(u8g2_t *u8g2)
{
    for (int i = 0; i <= 2 * DIST_PLOT_HALF_W; i += 3) {
        u8g2_DrawPixel(u8g2, DIST_PLOT_LEFT + i,
                       DIST_PLOT_BOTTOM - (i * DIST_PLOT_HALF_H) / DIST_PLOT_HALF_W);
    }
}

static int transfer_curve_row(const seq_dist_t *d, int column)
{
    float x = (float)(column - DIST_PLOT_HALF_W) / (float)DIST_PLOT_HALF_W;
    float y = engine_dist_block_fully_wet(d, x);
    int row = DIST_PLOT_CENTER_Y - (int)lrintf(y * (float)DIST_PLOT_HALF_H);
    return SEQ_CLAMP_INT(row, DIST_PLOT_TOP, DIST_PLOT_BOTTOM);
}

static void draw_transfer_curve(u8g2_t *u8g2, const seq_dist_t *d)
{
    int prev_row = transfer_curve_row(d, 0);
    u8g2_DrawPixel(u8g2, DIST_PLOT_LEFT, prev_row);
    for (int column = 1; column <= 2 * DIST_PLOT_HALF_W; column++) {
        int row = transfer_curve_row(d, column);
        int x = DIST_PLOT_LEFT + column;
        u8g2_DrawLine(u8g2, x - 1, prev_row, x, row);
        prev_row = row;
    }
}

static void draw_header(u8g2_t *u8g2, const dist_view_t *v)
{
    char header[20];
    if (v->voice_label && v->voice_label[0]) {
        snprintf(header, sizeof(header), "DIST %s", v->voice_label);
    } else {
        snprintf(header, sizeof(header), "DIST L%u T%u%s",
                 v->layer_idx + 1u, v->track_idx + 1u, v->settings_source_badge);
    }
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    u8g2_DrawStr(u8g2, 1, 10, header);
    u8g2_DrawHLine(u8g2, 0, 13, DISPLAY_WIDTH);
}

static void format_field(char *out, size_t out_size, const seq_dist_t *d, uint8_t field)
{
    out[0] = '\0';
    switch (field) {
        case DIST_FLD_TYPE:
            snprintf(out, out_size, "Type: %s", seq_dist_stage_label(d->stages));
            break;
        case DIST_FLD_DRIVE:
            snprintf(out, out_size, "Drive: %u", (unsigned)d->drive);
            break;
        case DIST_FLD_BITS:
            if (d->bits >= DIST_BITS_MAX) snprintf(out, out_size, "Bits: --");
            else snprintf(out, out_size, "Bits: %u", (unsigned)d->bits);
            break;
        case DIST_FLD_RATE:
            if (d->rate <= DIST_RATE_MIN) snprintf(out, out_size, "Rate: --");
            else snprintf(out, out_size, "Rate: %u", (unsigned)d->rate);
            break;
        case DIST_FLD_MIX:
            snprintf(out, out_size, "Mix: %u%%", (unsigned)d->mix);
            break;
    }
}

static bool field_has_no_effect(const seq_dist_t *d, uint8_t field)
{
    const bool crush_only = field == DIST_FLD_BITS || field == DIST_FLD_RATE;
    return crush_only && !(d->stages & SEQ_DIST_STAGE_CRUSH);
}

static void draw_field_row(u8g2_t *u8g2, const dist_view_t *v, uint8_t field, uint8_t baseline)
{
    const bool selected = v->cursor == field;
    char text[16];
    format_field(text, sizeof(text), &v->dist, field);

    if (selected) {
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
        u8g2_DrawBox(u8g2, DIST_DIVIDER_X + 1, baseline - 7, DIST_ROW_RIGHT_X - DIST_DIVIDER_X, 9);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    }
    u8g2_DrawStr(u8g2, DIST_ROW_TEXT_X, baseline, text);
    if (selected && v->editing) {
        u8g2_DrawBox(u8g2, DIST_EDIT_CARET_X, baseline - 6, 3, 6);
    }
    if (field_has_no_effect(&v->dist, field)) {
        const uint8_t strike_y = baseline - 3;
        u8g2_SetDrawColor(u8g2, selected ? DRAW_COLOR_CLEAR : DRAW_COLOR_SET);
        u8g2_DrawHLine(u8g2, DIST_ROW_TEXT_X, strike_y, u8g2_GetStrWidth(u8g2, text));
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    }
    if (selected) u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

void dist_view_draw(u8g2_t *u8g2, const dist_view_t *v)
{
    static const uint8_t row_baseline[DIST_FLD_COUNT] = { 22, 31, 39, 47, 55 };

    draw_header(u8g2, v);
    u8g2_DrawVLine(u8g2, DIST_DIVIDER_X, DISPLAY_HEADER_LINE_Y, 42);
    draw_dotted_unity_diagonal(u8g2);
    draw_transfer_curve(u8g2, &v->dist);

    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    for (uint8_t field = 0; field < DIST_FLD_COUNT; field++) {
        draw_field_row(u8g2, v, field, row_baseline[field]);
    }
}
