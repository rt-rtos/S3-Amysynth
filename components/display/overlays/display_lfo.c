#include "display_lfo.h"
#include "display_draw.h"
#include "display_text.h"
#include "note_div.h"
#include "voice_config.h"
#include <stdio.h>

#define LFO_TITLE_Y          10
#define LFO_HEADER_LINE_Y    13
#define LFO_CHIP_Y           1
#define LFO_CHIP_H           11
#define LFO_CHIP_PAD         2
#define LFO_CHIP_GAP         2

#define LFO_DIV_X            60
#define LFO_ROW0_Y           23
#define LFO_ROW_DY           8
#define LFO_ROW_ASCENT       7
#define LFO_ROW_BOX_H        9
#define LFO_ROWS_TOP_Y       (LFO_ROW0_Y - LFO_ROW_ASCENT)

#define LFO_CHECKBOX_X       2
#define LFO_CHECKBOX_SIZE    6
#define LFO_TARGET_NAME_X    11
#define LFO_TGT_CUE_X        55

#define LFO_RCOL_X           64
#define LFO_WAVE_ICON_X      92
#define LFO_SCROLL_X         117
#define LFO_EDIT_MARK_X      123
#define LFO_VISIBLE_PARAMS   5
#define LFO_PARAM_ROWS       (LFO_FLD_ENABLE - LFO_FLD_WAVE)
#define LFO_PARAM_TEXT_SIZE  14

#define ROWS_END_Y(slots) (LFO_ROWS_TOP_Y + ((slots) - 1) * LFO_ROW_DY + LFO_ROW_BOX_H)
_Static_assert(LFO_ROWS_TOP_Y > LFO_HEADER_LINE_Y, "rows start below the header");
_Static_assert(ROWS_END_Y(LFO_VISIBLE_TARGETS) <= DISPLAY_HINT_STRIP_Y, "targets end above the hint strip");
_Static_assert(ROWS_END_Y(LFO_VISIBLE_PARAMS) <= DISPLAY_HINT_STRIP_Y, "parameters end above the hint strip");
_Static_assert(LFO_VISIBLE_TARGETS <= LFO_TARGET_COUNT, "the target list fills its window");
_Static_assert(LFO_VISIBLE_PARAMS <= LFO_PARAM_ROWS, "the parameter list fills its window");

#define WAVE_ICON_W          16
#define WAVE_ICON_HALF_H     4
static const int8_t s_wave_icon_y[LFO_WAVE_COUNT][WAVE_ICON_W] = {
    [LFO_WAVE_SINE]     = { 0,-2,-3,-4,-4,-4,-3,-2, 0, 2, 3, 4, 4, 4, 3, 2},
    [LFO_WAVE_TRIANGLE] = { 4, 3, 2, 1, 0,-1,-2,-3,-4,-3,-2,-1, 0, 1, 2, 3},
    [LFO_WAVE_SAW_UP]   = { 4, 4, 3, 3, 2, 2, 1, 0, 0,-1,-2,-2,-3,-3,-4,-4},
    [LFO_WAVE_SAW_DOWN] = {-4,-4,-3,-3,-2,-2,-1, 0, 0, 1, 2, 2, 3, 3, 4, 4},
    [LFO_WAVE_SQUARE]   = {-4,-4,-4,-4,-4,-4,-4,-4, 4, 4, 4, 4, 4, 4, 4, 4},
    [LFO_WAVE_RANDOM]   = { 2, 2, 2, 2,-3,-3,-3,-3, 1, 1, 1, 1,-2,-2,-2,-2},
};

static const char *target_name(int target)
{
    switch (target) {
        case LFO_TARGET_FILTER:     return "Filter";
        case LFO_TARGET_AMP:        return "Amp";
        case LFO_TARGET_PITCH:      return "Pitch";
        case LFO_TARGET_PAN:        return "Pan";
        case LFO_TARGET_SCAN:       return "Scan";
        case LFO_TARGET_DIST_DRIVE: return "Drive";
        case LFO_TARGET_DIST_MIX:   return "Mix";
        default:                    return "?";
    }
}

static void draw_wave_icon(u8g2_t *u8g2, uint8_t x0, uint8_t centre_y, lfo_wave_t wave)
{
    if ((uint8_t)wave >= LFO_WAVE_COUNT) return;
    for (uint8_t i = 0; i < WAVE_ICON_W; i++) {
        u8g2_DrawPixel(u8g2, x0 + i, (uint8_t)(centre_y + s_wave_icon_y[wave][i]));
    }
    bool has_reset_edge = (wave == LFO_WAVE_SAW_UP || wave == LFO_WAVE_SAW_DOWN);
    if (has_reset_edge) {
        u8g2_DrawVLine(u8g2, x0 + WAVE_ICON_W - 1, centre_y - WAVE_ICON_HALF_H, 2 * WAVE_ICON_HALF_H + 1);
    }
}

static uint8_t draw_title(u8g2_t *u8g2, const lfo_view_t *v)
{
    char title[20];
    const char *lfo_name = (v->page == LFO_PAGE_LFO2) ? "LFO2" : "LFO";
    if (v->voice_label && v->voice_label[0]) {
        snprintf(title, sizeof(title), "%s %s", lfo_name, v->voice_label);
    } else {
        snprintf(title, sizeof(title), "%s L%u T%u%s", lfo_name,
                 v->layer_idx + 1u, v->track_idx + 1u, v->settings_source_badge);
    }
    u8g2_DrawStr(u8g2, 1, LFO_TITLE_Y, title);
    return (uint8_t)u8g2_GetStrWidth(u8g2, title);
}

static uint8_t draw_chip_ending_at(u8g2_t *u8g2, uint8_t end_x, const char *text, bool filled)
{
    uint8_t w = (uint8_t)(u8g2_GetStrWidth(u8g2, text) + 2 * LFO_CHIP_PAD);
    uint8_t x = (uint8_t)(end_x - w);
    if (filled) {
        u8g2_DrawBox(u8g2, x, LFO_CHIP_Y, w, LFO_CHIP_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    } else {
        u8g2_DrawFrame(u8g2, x, LFO_CHIP_Y, w, LFO_CHIP_H);
    }
    u8g2_DrawStr(u8g2, (uint8_t)(x + LFO_CHIP_PAD), LFO_TITLE_Y, text);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    return x;
}

static uint8_t draw_header_chips(u8g2_t *u8g2, const lfo_view_t *v)
{
    uint8_t enable_x = draw_chip_ending_at(u8g2, DISPLAY_WIDTH - 1, v->lfo.enabled ? "ON" : "--",
                                           v->cursor == LFO_FLD_ENABLE);
    uint8_t next_chip_end_x = (uint8_t)(enable_x - LFO_CHIP_GAP);

    if (v->page == LFO_PAGE_LFO1 && v->lfo2_authored) {
        bool lfo2_runs = v->lfo2_enabled && v->other_lfo_targets != 0u && v->lfo2_supported;
        return draw_chip_ending_at(u8g2, next_chip_end_x, "2", lfo2_runs);
    }
    if (v->page == LFO_PAGE_LFO2 && v->patch_lfo_replaced) {
        uint8_t patch_lfo_x = draw_chip_ending_at(u8g2, next_chip_end_x, "P", false);
        u8g2_DrawHLine(u8g2, (uint8_t)(patch_lfo_x + 1), LFO_CHIP_Y + LFO_CHIP_H / 2,
                       (uint8_t)(next_chip_end_x - patch_lfo_x - 2));
        return patch_lfo_x;
    }
    return enable_x;
}

static void draw_filter_swing_if_it_fits(u8g2_t *u8g2, const lfo_view_t *v,
                                         uint8_t title_w, uint8_t chips_x)
{
    bool has_swing = v->filter_swing_lo_hz > 0.0f && LFO_HAS_TARGET(&v->lfo, LFO_TARGET_FILTER);
    if (!has_swing) return;

    char lo[HZ_LABEL_SIZE], hi[HZ_LABEL_SIZE], swing[14];
    display_hz_label(lo, v->filter_swing_lo_hz);
    display_hz_label(hi, v->filter_swing_hi_hz);
    snprintf(swing, sizeof(swing), "%s-%s", lo, hi);
    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
    int x = chips_x - 3 - (int)u8g2_GetStrWidth(u8g2, swing);
    if (x > title_w + 3) u8g2_DrawStr(u8g2, (uint8_t)x, 8, swing);
}

static void draw_header(u8g2_t *u8g2, const lfo_view_t *v)
{
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    uint8_t title_w = draw_title(u8g2, v);
    uint8_t chips_x = draw_header_chips(u8g2, v);
    draw_filter_swing_if_it_fits(u8g2, v, title_w, chips_x);
    u8g2_DrawHLine(u8g2, 0, LFO_HEADER_LINE_Y, DISPLAY_WIDTH);
}

static uint8_t row_baseline(uint8_t slot)
{
    return (uint8_t)(LFO_ROW0_Y + slot * LFO_ROW_DY);
}

static void invert_row(u8g2_t *u8g2, uint8_t x, uint8_t w, uint8_t baseline)
{
    u8g2_DrawBox(u8g2, x, baseline - LFO_ROW_ASCENT, w, LFO_ROW_BOX_H);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
}

static void draw_target_mark(u8g2_t *u8g2, const lfo_view_t *v, uint8_t target, uint8_t baseline)
{
    uint8_t top = (uint8_t)(baseline - LFO_CHECKBOX_SIZE);
    if (LFO_HAS_TARGET(&v->lfo, target)) {
        u8g2_DrawBox(u8g2, LFO_CHECKBOX_X, top, LFO_CHECKBOX_SIZE, LFO_CHECKBOX_SIZE);
    } else if (v->other_lfo_targets & LFO_TARGET_BIT(target)) {
        const char *other_lfo_number = (v->page == LFO_PAGE_LFO2) ? "1" : "2";
        u8g2_DrawStr(u8g2, LFO_CHECKBOX_X, baseline, other_lfo_number);
    } else {
        u8g2_DrawFrame(u8g2, LFO_CHECKBOX_X, top, LFO_CHECKBOX_SIZE, LFO_CHECKBOX_SIZE);
    }
}

static void draw_more_targets_cue(u8g2_t *u8g2, int16_t flat_y, int16_t tip_y)
{
    u8g2_DrawTriangle(u8g2, LFO_TGT_CUE_X, flat_y, LFO_TGT_CUE_X + 3, flat_y, LFO_TGT_CUE_X + 1, tip_y);
}

static void draw_target_list(u8g2_t *u8g2, const lfo_view_t *v)
{
    const uint8_t last_first = LFO_TARGET_COUNT - LFO_VISIBLE_TARGETS;
    uint8_t first = (v->first_visible_target <= last_first) ? v->first_visible_target : last_first;

    for (uint8_t slot = 0; slot < LFO_VISIBLE_TARGETS; slot++) {
        uint8_t target   = (uint8_t)(first + slot);
        uint8_t baseline = row_baseline(slot);
        bool    selected = (v->cursor == LFO_FLD_FIRST_TARGET + target);
        if (selected) invert_row(u8g2, 0, LFO_DIV_X, baseline);
        draw_target_mark(u8g2, v, target, baseline);
        u8g2_DrawStr(u8g2, LFO_TARGET_NAME_X, baseline, target_name(target));

        bool more_above = (slot == 0 && first > 0);
        bool more_below = (slot == LFO_VISIBLE_TARGETS - 1 && first < last_first);
        if (more_above) draw_more_targets_cue(u8g2, baseline - 2, baseline - 7);
        if (more_below) draw_more_targets_cue(u8g2, baseline - 7, baseline - 2);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    }
}

static void format_wobble_depth(char *out, size_t size, const seq_lfo_t *lfo)
{
    uint8_t db = voice_wob_depth_to_db(lfo->wobble_depth);
    if (db == 0) {
        snprintf(out, size, "Wob OFF");
    } else if (lfo->wobble_reach == WOBBLE_REACH_RATE) {
        float octaves = (float)lfo->wobble_depth / 100.0f * VOICE_WOB_DEPTH_RATE_OCT;
        snprintf(out, size, "Wob %.2foc", (double)octaves);
    } else {
        snprintf(out, size, "Wob %udB", (unsigned)db);
    }
}

static const char *wobble_reach_name(uint8_t reach)
{
    switch (reach) {
        case WOBBLE_REACH_DEPTH: return "Dep";
        case WOBBLE_REACH_RATE:  return "Rate";
        default:                 return "Dep+Rt";
    }
}

static void format_param(char *out, size_t size, uint8_t field, const seq_lfo_t *lfo)
{
    switch (field) {
        case LFO_FLD_WAVE:
            snprintf(out, size, "Wave");
            break;
        case LFO_FLD_RATE:
            snprintf(out, size, "Rate %s", note_div_label(lfo->rate));
            break;
        case LFO_FLD_DEPTH:
            snprintf(out, size, "Depth %u%%", (unsigned)lfo->depth);
            break;
        case LFO_FLD_FLT_OCT:
            snprintf(out, size, "Flt %.2foc", (double)voice_lfo_filter_octaves(lfo));
            break;
        case LFO_FLD_WOB_RATE:
            snprintf(out, size, "WRt %s", note_div_label((note_div_t)lfo->wobble_rate));
            break;
        case LFO_FLD_WOB_DEPTH:
            format_wobble_depth(out, size, lfo);
            break;
        case LFO_FLD_WOB_REACH:
            snprintf(out, size, "WTo %s", wobble_reach_name(lfo->wobble_reach));
            break;
        default:
            out[0] = '\0';
            break;
    }
}

static bool is_wobble_field(uint8_t field)
{
    return field == LFO_FLD_WOB_RATE || field == LFO_FLD_WOB_DEPTH || field == LFO_FLD_WOB_REACH;
}

static void draw_param_row(u8g2_t *u8g2, const lfo_view_t *v, uint8_t field, uint8_t baseline)
{
    bool selected = (v->cursor == field);
    char text[LFO_PARAM_TEXT_SIZE];
    format_param(text, sizeof(text), field, &v->lfo);

    if (selected) invert_row(u8g2, LFO_DIV_X + 1, DISPLAY_WIDTH - (LFO_DIV_X + 1), baseline);
    u8g2_DrawStr(u8g2, LFO_RCOL_X, baseline, text);
    if (selected && v->editing) u8g2_DrawBox(u8g2, LFO_EDIT_MARK_X, baseline - 6, 3, 6);
    if (is_wobble_field(field) && !v->wobble_applies) {
        u8g2_DrawHLine(u8g2, LFO_RCOL_X, (uint8_t)(baseline - 3), u8g2_GetStrWidth(u8g2, text));
    }
    if (field == LFO_FLD_WAVE) draw_wave_icon(u8g2, LFO_WAVE_ICON_X, baseline - 3, v->lfo.wave);
}

static uint8_t first_visible_param(uint8_t cursor)
{
    if (cursor < LFO_FLD_WAVE + LFO_VISIBLE_PARAMS || cursor >= LFO_FLD_WAVE + LFO_PARAM_ROWS) return 0;
    return (uint8_t)(cursor - LFO_FLD_WAVE - LFO_VISIBLE_PARAMS + 1);
}

static void draw_param_list(u8g2_t *u8g2, const lfo_view_t *v)
{
    const uint8_t first = first_visible_param(v->cursor);
    for (uint8_t slot = 0; slot < LFO_VISIBLE_PARAMS; slot++) {
        uint8_t baseline = row_baseline(slot);
        draw_param_row(u8g2, v, (uint8_t)(LFO_FLD_WAVE + first + slot), baseline);

        bool more_above = (slot == 0 && first > 0);
        bool more_below = (slot == LFO_VISIBLE_PARAMS - 1 && first < LFO_PARAM_ROWS - LFO_VISIBLE_PARAMS);
        if (more_above) u8g2_DrawStr(u8g2, LFO_SCROLL_X, baseline, "^");
        if (more_below) u8g2_DrawStr(u8g2, LFO_SCROLL_X, baseline, "v");
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    }
}

void lfo_view_draw(u8g2_t *u8g2, const lfo_view_t *v)
{
    draw_header(u8g2, v);
    u8g2_DrawVLine(u8g2, LFO_DIV_X, LFO_ROWS_TOP_Y, DISPLAY_HINT_STRIP_Y - LFO_ROWS_TOP_Y);

    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    draw_target_list(u8g2, v);
    draw_param_list(u8g2, v);
}
