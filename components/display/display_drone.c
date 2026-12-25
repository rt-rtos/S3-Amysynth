#include "display_drone.h"
#include "priv_display_widgets.h"

#define ROW_PITCH       12
#define FIRST_BASELINE  25
#define VISIBLE_ROWS    3
#define ROW_ASCENT      9
#define STEP_MASK_STEPS 8
#define BANNER_TOP      34

static void draw_step_mask(u8g2_t *u8g2, uint8_t x, uint8_t baseline, uint8_t step_mask)
{
    const uint8_t cell_w = 4;
    const uint8_t cell_h = 6;
    const uint8_t cell_y = baseline - 7;
    for (uint8_t step = 0; step < STEP_MASK_STEPS; step++) {
        const uint8_t cell_x = x + step * (cell_w + 1);
        if (step_mask & (1u << step)) u8g2_DrawBox(u8g2, cell_x, cell_y, cell_w, cell_h);
        else                          u8g2_DrawFrame(u8g2, cell_x, cell_y, cell_w, cell_h);
    }
}

static void draw_value(u8g2_t *u8g2, uint8_t baseline, const char *value, bool editing)
{
    const uint8_t right_x = DISPLAY_WIDTH - TEXT_PAD;
    const uint8_t value_w = text_width(u8g2, value);
    const uint8_t value_x = value_w < right_x - TEXT_PAD ? right_x - value_w : TEXT_PAD;
    if (editing) {
        u8g2_DrawFrame(u8g2, value_x - TEXT_PAD, baseline - ROW_ASCENT, value_w + 2 * TEXT_PAD,
                       ROW_PITCH);
    }
    u8g2_DrawStr(u8g2, value_x, baseline, value);
}

static void draw_row(u8g2_t *u8g2, const drone_row_view_t *row, uint8_t baseline,
                     bool selected, bool editing)
{
    if (selected) {
        u8g2_DrawBox(u8g2, 0, baseline - ROW_ASCENT, DISPLAY_WIDTH, ROW_PITCH);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    }

    u8g2_DrawStr(u8g2, TEXT_X, baseline, row->label);
    if (row->has_step_mask)
        draw_step_mask(u8g2, text_width(u8g2, row->label) + 6, baseline, row->step_mask);
    if (row->value[0] != '\0') draw_value(u8g2, baseline, row->value, selected && editing);

    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_scroll_arrows(u8g2_t *u8g2, bool rows_above, bool rows_below)
{
    if (rows_above) u8g2_DrawTriangle(u8g2, 112, 2, 108, 8, 116, 8);
    if (rows_below) u8g2_DrawTriangle(u8g2, 118, 2, 126, 2, 122, 8);
}

void display_drone_draw_frame(u8g2_t *u8g2, const drone_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    u8g2_DrawStr(u8g2, TEXT_X, HEADER_BASELINE, "DRONE");
    draw_header_rule(u8g2);

    if (view == NULL || view->count == 0) return;

    const uint8_t first_visible = view->cursor >= VISIBLE_ROWS
                                ? view->cursor - (VISIBLE_ROWS - 1) : 0;
    uint8_t end_visible = first_visible + VISIBLE_ROWS;
    if (end_visible > view->count) end_visible = view->count;

    for (uint8_t i = first_visible; i < end_visible; i++) {
        const uint8_t baseline = FIRST_BASELINE + (i - first_visible) * ROW_PITCH;
        draw_row(u8g2, &view->rows[i], baseline, i == view->cursor, view->editing);
    }
    draw_scroll_arrows(u8g2, first_visible > 0, end_visible < view->count);

    if (view->patch_select && view->patch_name) draw_banner(u8g2, BANNER_TOP, view->patch_name);
}
