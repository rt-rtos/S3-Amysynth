#include "display_mixer.h"
#include "display_draw.h"
#include "display_seq.h"
#include <string.h>

#define MIX_TITLE_Y           8
#define MIX_TITLE_CHAR_W      6
#define MIX_BADGE_OVERLAY_X   108

#define MIX_ROW_Y0         17
#define MIX_ROW_H          8
#define MIX_TEXT_ASCENT    6
#define MIX_NAME_W         21
#define MIX_BAR_X          22
#define MIX_BAR_W          50
#define MIX_BAR_H          5
#define MIX_FILL_X         (MIX_BAR_X + 1)
#define MIX_FILL_W_MAX     (MIX_BAR_W - 2)
#define MIX_LINK_X         66
#define MIX_MUTE_X         74
#define MIX_MUTE_W         7
#define MIX_QUICK1_X       84
#define MIX_QUICK2_X       106
#define MIX_QUICK_W        20
#define MIX_SCROLL_X       125

_Static_assert(MIX_ROW_Y0 > DISPLAY_HEADER_LINE_Y, "rows start below the header");
_Static_assert(MIX_ROW_Y0 + MIXER_VIS_ROWS * MIX_ROW_H <= DISPLAY_HINT_STRIP_Y,
               "rows end above the hint strip");

static uint8_t fill_width(uint8_t level_pct)
{
    if (level_pct > 100u) level_pct = 100u;
    return (uint8_t)((level_pct * MIX_FILL_W_MAX + 50u) / 100u);
}

static void draw_cell(u8g2_t *u8g2, uint8_t x, uint8_t y, uint8_t w,
                      const char *text, bool filled, uint8_t row_color)
{
    u8g2_SetDrawColor(u8g2, row_color);
    if (filled) {
        u8g2_DrawBox(u8g2, x, y, w, MIX_ROW_H);
        u8g2_SetDrawColor(u8g2, (uint8_t)!row_color);
    }
    u8g2_DrawStr(u8g2, (uint8_t)(x + 1), (uint8_t)(y + MIX_TEXT_ASCENT), text);
    u8g2_SetDrawColor(u8g2, row_color);
}

static void draw_name(u8g2_t *u8g2, const mixer_view_row_t *row, uint8_t y,
                      bool filled, uint8_t row_color)
{
    const char *name = (row->drum_track != MIXER_NO_DRUM)
                     ? display_drum_track_label(row->drum_track) : row->name;
    u8g2_SetDrawColor(u8g2, row_color);
    if (filled) {
        u8g2_DrawBox(u8g2, 0, y, MIX_NAME_W, MIX_ROW_H);
        u8g2_SetDrawColor(u8g2, (uint8_t)!row_color);
    }
    u8g2_DrawStr(u8g2, 0, (uint8_t)(y + MIX_TEXT_ASCENT), name);
    u8g2_SetDrawColor(u8g2, row_color);
}

static void draw_level_bar(u8g2_t *u8g2, uint8_t y, uint8_t level_pct, uint8_t fade_to_pct,
                           bool inverted, uint8_t row_color)
{
    uint8_t bar_y  = (uint8_t)(y + 1);
    uint8_t fill_w = fill_width(level_pct);
    u8g2_SetDrawColor(u8g2, row_color);
    if (inverted) {
        u8g2_DrawBox(u8g2, MIX_BAR_X, bar_y, MIX_BAR_W, MIX_BAR_H);
        u8g2_SetDrawColor(u8g2, (uint8_t)!row_color);
    } else {
        u8g2_DrawFrame(u8g2, MIX_BAR_X, bar_y, MIX_BAR_W, MIX_BAR_H);
    }
    if (fill_w > 0u) u8g2_DrawBox(u8g2, MIX_FILL_X, (uint8_t)(bar_y + 1), fill_w, MIX_BAR_H - 2);
    if (fade_to_pct != MIXER_NO_FADE) {
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_XOR);
        u8g2_DrawVLine(u8g2, (uint8_t)(MIX_FILL_X + fill_width(fade_to_pct)), y, MIX_BAR_H + 2);
    }
    u8g2_SetDrawColor(u8g2, row_color);
}

static void draw_link_group_over_bar(u8g2_t *u8g2, uint8_t y, uint8_t link_group, uint8_t row_color)
{
    char letter[2] = { (char)('A' + link_group - 1u), '\0' };
    u8g2_SetFontMode(u8g2, FONT_MODE_TRANSPARENT);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_XOR);
    u8g2_DrawStr(u8g2, MIX_LINK_X, (uint8_t)(y + MIX_TEXT_ASCENT), letter);
    u8g2_SetDrawColor(u8g2, row_color);
    u8g2_SetFontMode(u8g2, FONT_MODE_SOLID);
}

static void draw_mute_cell(u8g2_t *u8g2, const mixer_view_row_t *row, uint8_t y, uint8_t row_color)
{
    if (!row->has_mute) return;
    bool row_inverted = (row_color == DRAW_COLOR_CLEAR);
    if (row->muted_in_mixer) {
        draw_cell(u8g2, MIX_MUTE_X, y, MIX_MUTE_W, "M", !row_inverted, row_color);
    } else if (row->muted_outside_mixer) {
        draw_cell(u8g2, MIX_MUTE_X, y, MIX_MUTE_W, "m", false, row_color);
    }
}

static void draw_quick_cell(u8g2_t *u8g2, uint8_t x, uint8_t y, const char *text,
                            bool selected, bool editing, uint8_t row_color)
{
    if (text[0] == '\0' && !selected) return;
    draw_cell(u8g2, x, y, MIX_QUICK_W, text, selected && editing, row_color);
    if (selected && !editing) u8g2_DrawFrame(u8g2, x, y, MIX_QUICK_W, MIX_ROW_H);
}

static uint8_t last_cell_end_x(const mixer_view_row_t *row)
{
    if (row->has_level) {
        if (row->quick2_text[0] != '\0') return MIX_QUICK2_X + MIX_QUICK_W;
        if (row->quick1_text[0] != '\0') return MIX_QUICK1_X + MIX_QUICK_W;
        if (row->has_mute)               return MIX_MUTE_X + MIX_MUTE_W;
    }
    return MIX_BAR_X + MIX_BAR_W;
}

static void draw_row(u8g2_t *u8g2, const mixer_view_row_t *row, uint8_t y,
                     bool on_cursor, uint8_t focus, bool editing)
{
    bool    row_inverted = (focus == MIXER_FOCUS_ROW);
    uint8_t row_color    = row_inverted ? DRAW_COLOR_CLEAR : DRAW_COLOR_SET;
    if (row_inverted) {
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
        u8g2_DrawBox(u8g2, 0, y, DISPLAY_WIDTH, MIX_ROW_H);
    }

    draw_name(u8g2, row, y, on_cursor && !row_inverted, row_color);
    if (row->has_level) {
        draw_level_bar(u8g2, y, row->level_pct, row->fade_to_pct, focus == MIXER_FOCUS_LEVEL, row_color);
        if (row->link_group) draw_link_group_over_bar(u8g2, y, row->link_group, row_color);
    } else {
        draw_cell(u8g2, MIX_BAR_X - 1, y, MIX_BAR_W + 1, row->setting_text,
                  focus == MIXER_FOCUS_LEVEL, row_color);
    }
    draw_mute_cell(u8g2, row, y, row_color);
    draw_quick_cell(u8g2, MIX_QUICK1_X, y, row->quick1_text, focus == MIXER_FOCUS_QUICK1, editing, row_color);
    draw_quick_cell(u8g2, MIX_QUICK2_X, y, row->quick2_text, focus == MIXER_FOCUS_QUICK2, editing, row_color);
    if (!row_inverted) {
        u8g2_DrawHLine(u8g2, 0, (uint8_t)(y + MIX_ROW_H - 1), last_cell_end_x(row));
    }
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_header(u8g2_t *u8g2, const mixer_view_t *view)
{
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    u8g2_DrawStr(u8g2, 2, MIX_TITLE_Y, view->title);
    if (view->clock[0] != '\0') {
        uint8_t clock_x = (uint8_t)(MIX_BADGE_OVERLAY_X - MIX_TITLE_CHAR_W * strlen(view->clock));
        u8g2_DrawStr(u8g2, clock_x, MIX_TITLE_Y, view->clock);
    }
    u8g2_DrawHLine(u8g2, 0, DISPLAY_HEADER_LINE_Y, DISPLAY_WIDTH);
}

static void draw_scroll_arrows(u8g2_t *u8g2, const mixer_view_t *view)
{
    if (view->more_above) {
        u8g2_DrawTriangle(u8g2, MIX_SCROLL_X, 3, MIX_SCROLL_X + 2, 3, MIX_SCROLL_X + 1, 1);
    }
    if (view->more_below) {
        bool over_inverted_row = view->row_count >= MIXER_VIS_ROWS
                              && view->cursor == MIXER_VIS_ROWS - 1u
                              && view->focus == MIXER_FOCUS_ROW;
        u8g2_SetDrawColor(u8g2, over_inverted_row ? DRAW_COLOR_CLEAR : DRAW_COLOR_SET);
        u8g2_DrawTriangle(u8g2, MIX_SCROLL_X, 50, MIX_SCROLL_X + 2, 50, MIX_SCROLL_X + 1, 52);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    }
}

void display_mixer_draw_frame(u8g2_t *u8g2, const mixer_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    if (view == NULL) return;
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    draw_header(u8g2, view);

    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    uint8_t row_count = (view->row_count <= MIXER_VIS_ROWS) ? view->row_count : MIXER_VIS_ROWS;
    for (uint8_t i = 0; i < row_count; i++) {
        bool    on_cursor = (view->cursor == i);
        uint8_t focus     = on_cursor ? view->focus : (uint8_t)MIXER_FOCUS_NONE;
        draw_row(u8g2, &view->rows[i], (uint8_t)(MIX_ROW_Y0 + MIX_ROW_H * i), on_cursor,
                 focus, on_cursor && view->editing);
    }
    draw_scroll_arrows(u8g2, view);
}
