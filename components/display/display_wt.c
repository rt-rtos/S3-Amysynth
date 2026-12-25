#include "display_wt.h"
#include "display_draw.h"

#define WT_ROW1_Y           7
#define WT_ROW2_Y           15
#define WT_TEXT_ASCENT      6
#define WT_BOX_H            7
#define WT_TAB_W            7
#define WT_BORDER_X         30
#define WT_COL1_X           33
#define WT_COL2_X           65
#define WT_COL3_X           97
#define WT_CELL_W           31
#define WT_HRM_W            29
#define WT_BADGE_OVERLAY_X  WT_COL3_X
#define WT_RULER_X0         34
#define WT_RULER_X1         126
#define WT_RULER_Y          12

#define WT_WAVE_TOP      17
#define WT_WAVE_BOT      56
#define WT_WAVE_MID      ((WT_WAVE_TOP + WT_WAVE_BOT) / 2)
#define WT_WAVE_AMP      ((WT_WAVE_BOT - WT_WAVE_TOP) / 2)
#define WT_WAVE_ROWS     (WT_WAVE_BOT - WT_WAVE_TOP + 1)

#define HARM_HALF_DB_PER_DB    2
#define HARM_HALF_DB_PER_ROW   3
#define HARM_FLOOR_DB          60
#define HARM_GRID_DB           20
#define DOTTED_LINE_STEP       4

_Static_assert(WT_WAVE_BOT < DISPLAY_HINT_STRIP_Y, "waveform ends above the hint strip");
_Static_assert(HARM_FLOOR_DB * HARM_HALF_DB_PER_DB == WT_WAVE_ROWS * HARM_HALF_DB_PER_ROW,
               "bars span the waveform area");
_Static_assert(WT_VIEW_POINTS == DISPLAY_WIDTH, "one waveform point per column");

typedef struct {
    uint8_t     x, baseline, w;
    const char *label;
} wt_cell_layout_t;

static const wt_cell_layout_t s_cells[WT_CUR_COUNT] = {
    [WT_CUR_SHAPE]     = { WT_COL1_X, WT_ROW1_Y, WT_CELL_W, "SHP" },
    [WT_CUR_WIDTH]     = { WT_COL2_X, WT_ROW1_Y, WT_CELL_W, "WID" },
    [WT_CUR_BRIGHT]    = { WT_COL1_X, WT_ROW2_Y, WT_CELL_W, "BRT" },
    [WT_CUR_SYNC]      = { WT_COL2_X, WT_ROW2_Y, WT_CELL_W, "SYN" },
    [WT_CUR_PEAK]      = { WT_COL3_X, WT_ROW2_Y, WT_CELL_W, "PK" },
    [WT_CUR_HARMONICS] = { 0,         WT_ROW2_Y, WT_HRM_W,  "" },
};
static const wt_cell_layout_t s_scan_cell = {
    WT_COL1_X, WT_ROW1_Y, WT_BADGE_OVERLAY_X - 1 - WT_COL1_X, "FRAME",
};

static const char *const s_tabs[WT_VIEW_TAB_SCAN + 1] = { "A", "M", "B", "S" };
static const uint8_t s_frame_of_keyframe[WT_VIEW_KEYFRAMES] = { 0, WT_VIEW_MID_FRAME, WT_VIEW_FRAMES - 1 };

static void draw_cell(u8g2_t *u8g2, const wt_cell_layout_t *cell, const char *value,
                      bool selected, bool editing)
{
    uint8_t value_w = (uint8_t)u8g2_GetStrWidth(u8g2, value);
    uint8_t value_x = (uint8_t)(cell->x + cell->w - 1 - value_w);
    uint8_t top     = (uint8_t)(cell->baseline - WT_TEXT_ASCENT);
    if (selected && editing) {
        u8g2_DrawBox(u8g2, cell->x, top, cell->w, WT_BOX_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    } else if (selected) {
        u8g2_DrawFrame(u8g2, cell->x, top, cell->w, WT_BOX_H);
    }
    u8g2_DrawStr(u8g2, (uint8_t)(cell->x + 2), cell->baseline, cell->label);
    u8g2_DrawStr(u8g2, value_x, cell->baseline, value);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_tabs(u8g2_t *u8g2, uint8_t selected_tab)
{
    for (uint8_t tab = 0; tab <= WT_VIEW_TAB_SCAN; tab++) {
        uint8_t tab_x   = (uint8_t)(tab * WT_TAB_W);
        uint8_t label_w = (uint8_t)u8g2_GetStrWidth(u8g2, s_tabs[tab]);
        uint8_t label_x = (uint8_t)(tab_x + (WT_TAB_W - label_w + 1) / 2);
        if (tab == selected_tab) {
            u8g2_DrawBox(u8g2, tab_x, WT_ROW1_Y - WT_TEXT_ASCENT, WT_TAB_W, WT_BOX_H);
            u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
        }
        u8g2_DrawStr(u8g2, label_x, WT_ROW1_Y, s_tabs[tab]);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    }
}

static uint8_t ruler_x(uint8_t frame)
{
    return (uint8_t)(WT_RULER_X0 + (frame * (WT_RULER_X1 - WT_RULER_X0)) / (WT_VIEW_FRAMES - 1));
}

static void draw_ruler(u8g2_t *u8g2, uint8_t frame)
{
    u8g2_DrawHLine(u8g2, WT_RULER_X0, WT_RULER_Y, WT_RULER_X1 - WT_RULER_X0 + 1);
    for (uint8_t keyframe = 0; keyframe < WT_VIEW_KEYFRAMES; keyframe++) {
        u8g2_DrawVLine(u8g2, ruler_x(s_frame_of_keyframe[keyframe]), WT_RULER_Y - 1, 3);
    }
    u8g2_DrawBox(u8g2, (uint8_t)(ruler_x(frame) - 1), WT_RULER_Y - 3, 3, 7);
}

static void draw_dotted_line(u8g2_t *u8g2, uint8_t y)
{
    for (uint8_t x = 0; x < DISPLAY_WIDTH; x += DOTTED_LINE_STEP) {
        u8g2_DrawPixel(u8g2, x, y);
    }
}

static void draw_harmonics(u8g2_t *u8g2, const uint8_t *half_db_down, uint8_t count)
{
    if (count == 0 || count > WT_VIEW_HARMONICS) count = WT_VIEW_HARMONICS;
    uint8_t slot_w = (uint8_t)(DISPLAY_WIDTH / count);
    uint8_t x0     = (uint8_t)((DISPLAY_WIDTH - slot_w * count) / 2);

    for (uint8_t db = HARM_GRID_DB; db < HARM_FLOOR_DB; db += HARM_GRID_DB) {
        draw_dotted_line(u8g2, (uint8_t)(WT_WAVE_TOP + db * HARM_HALF_DB_PER_DB / HARM_HALF_DB_PER_ROW));
    }
    for (uint8_t n = 0; n < count; n++) {
        uint8_t rows_down = (uint8_t)(half_db_down[n] / HARM_HALF_DB_PER_ROW);
        if (rows_down >= WT_WAVE_ROWS) continue;
        u8g2_DrawBox(u8g2, (uint8_t)(x0 + n * slot_w), (uint8_t)(WT_WAVE_TOP + rows_down),
                     (uint8_t)(slot_w - 1u), (uint8_t)(WT_WAVE_ROWS - rows_down));
    }
}

static uint8_t wave_y(int8_t sample)
{
    return (uint8_t)(WT_WAVE_MID - (sample * WT_WAVE_AMP) / INT8_MAX);
}

static void draw_wave_line(u8g2_t *u8g2, const int8_t *samples)
{
    for (uint8_t x = 0; x < WT_VIEW_POINTS - 1; x++) {
        u8g2_DrawLine(u8g2, x, wave_y(samples[x]), (uint8_t)(x + 1u), wave_y(samples[x + 1u]));
    }
}

static void draw_wave_dots(u8g2_t *u8g2, const int8_t *samples)
{
    for (uint8_t x = 0; x < WT_VIEW_POINTS; x += 2u) {
        u8g2_DrawPixel(u8g2, x, wave_y(samples[x]));
    }
}

static void draw_scan_page(u8g2_t *u8g2, const wt_view_t *view)
{
    draw_cell(u8g2, &s_cells[WT_CUR_HARMONICS], view->cells[WT_CUR_HARMONICS], false, false);
    draw_cell(u8g2, &s_scan_cell, view->frame_txt, true, true);
    draw_ruler(u8g2, view->frame < WT_VIEW_FRAMES ? view->frame : WT_VIEW_FRAMES - 1);
    if (view->spectrum) {
        draw_harmonics(u8g2, view->harmonic_half_db_down, view->harmonic_count);
    } else {
        draw_dotted_line(u8g2, WT_WAVE_MID);
        draw_wave_line(u8g2, view->wave[WT_VIEW_SCAN_WAVE]);
    }
}

static void draw_keyframe_page(u8g2_t *u8g2, const wt_view_t *view, uint8_t selected_tab)
{
    for (uint8_t c = 0; c < WT_CUR_COUNT; c++) {
        draw_cell(u8g2, &s_cells[c], view->cells[c], view->cursor == c, view->editing);
    }
    draw_dotted_line(u8g2, WT_WAVE_MID);
    for (uint8_t keyframe = 0; keyframe < WT_VIEW_KEYFRAMES; keyframe++) {
        if (keyframe != selected_tab) draw_wave_dots(u8g2, view->wave[keyframe]);
    }
    draw_wave_line(u8g2, view->wave[selected_tab]);
}

void display_wt_draw_frame(u8g2_t *u8g2, const wt_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    if (view == NULL) return;
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);

    uint8_t selected_tab = (view->tab <= WT_VIEW_TAB_SCAN) ? view->tab : 0;
    draw_tabs(u8g2, selected_tab);
    u8g2_DrawVLine(u8g2, WT_BORDER_X, 0, WT_ROW2_Y + 1);
    if (selected_tab == WT_VIEW_TAB_SCAN) {
        draw_scan_page(u8g2, view);
    } else {
        draw_keyframe_page(u8g2, view, selected_tab);
    }
}
