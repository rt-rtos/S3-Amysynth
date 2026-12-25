#include "display_prog.h"
#include "priv_display_widgets.h"

#define ROW_PITCH      12
#define FIRST_BASELINE 25
#define VISIBLE_ROWS   3

static uint8_t entry_cursor_stop(uint8_t entry)
{
    return PROG_CURSOR_FIRST_ENTRY + entry;
}

static void draw_title_toggle(u8g2_t *u8g2, uint8_t x, const char *text, bool selected)
{
    if (selected) draw_inverted_text(u8g2, x, HEADER_BASELINE, text, 10);
    else          u8g2_DrawStr(u8g2, x, HEADER_BASELINE, text);
}

static void draw_title_toggles(u8g2_t *u8g2, const prog_view_t *view)
{
    const char *enabled_text = view && view->enabled ? "ON" : "OFF";
    const uint8_t enabled_x  = DISPLAY_WIDTH - text_width(u8g2, enabled_text) - TEXT_X;
    draw_title_toggle(u8g2, enabled_x, enabled_text,
                      view && view->cursor == PROG_CURSOR_ENABLE);
    if (view == NULL) return;

    const char *apply_text          = view->apply_at_bar ? "BAR" : "INST";
    const uint8_t apply_x           = enabled_x - text_width(u8g2, apply_text) - 10;
    const uint8_t apply_cursor_stop = entry_cursor_stop(view->count);
    draw_title_toggle(u8g2, apply_x, apply_text, view->cursor == apply_cursor_stop);
}

static void format_entry(char *out, size_t size, const prog_view_t *view, uint8_t index)
{
    const prog_entry_view_t *entry = &view->entries[index];
    const bool editing       = view->editing && view->cursor == entry_cursor_stop(index);
    const bool edit_root     = editing && view->edit_field == PROG_EDIT_ROOT;
    const bool edit_chord    = editing && view->edit_field == PROG_EDIT_CHORD_TYPE;
    const bool edit_duration = editing && view->edit_field == PROG_EDIT_DURATION;

    snprintf(out, size, "%u.%s%s%s%s%s%s%s%u%s", index + 1u,
             edit_root ? "<" : " ", chord_root_name(entry->root), edit_root ? ">" : " ",
             edit_chord ? "<" : " ", chord_type_name(entry->chord_type), edit_chord ? ">" : " ",
             edit_duration ? "<" : " ", (unsigned)entry->duration_bars, edit_duration ? ">" : "b");
}

static void draw_entry_row(u8g2_t *u8g2, const prog_view_t *view, uint8_t index, uint8_t baseline)
{
    char text[32];
    format_entry(text, sizeof(text), view, index);

    if (view->cursor == entry_cursor_stop(index)) {
        draw_inverted_text(u8g2, TEXT_X, baseline, text, ROW_PITCH);
        return;
    }
    u8g2_DrawStr(u8g2, 8, baseline, text);
    const bool is_playing = view->enabled && index == view->current_entry;
    if (is_playing) draw_row_marker(u8g2, baseline);
}

static void draw_entry_list(u8g2_t *u8g2, const prog_view_t *view)
{
    const uint8_t cursor_entry = view->cursor >= PROG_CURSOR_FIRST_ENTRY
                               ? view->cursor - PROG_CURSOR_FIRST_ENTRY : 0;
    const uint8_t first_visible = cursor_entry >= VISIBLE_ROWS
                                ? cursor_entry - (VISIBLE_ROWS - 1) : 0;

    for (uint8_t row = 0; row < VISIBLE_ROWS && first_visible + row < view->count; row++)
        draw_entry_row(u8g2, view, first_visible + row, FIRST_BASELINE + row * ROW_PITCH);
}

static void draw_status_line(u8g2_t *u8g2, const prog_view_t *view)
{
    const uint8_t baseline = DISPLAY_HEIGHT - 1;
    if (view->enabled) {
        char bar_position[16];
        snprintf(bar_position, sizeof(bar_position), "bar %u/%u",
                 (unsigned)(view->bars_in_current + 1),
                 (unsigned)view->entries[view->current_entry].duration_bars);
        u8g2_DrawStr(u8g2, TEXT_X, baseline, bar_position);
    }
    const char *button_hint = "+:B2 -:B1";
    u8g2_DrawStr(u8g2, DISPLAY_WIDTH - text_width(u8g2, button_hint) - TEXT_X, baseline, button_hint);
}

void display_prog_draw_frame(u8g2_t *u8g2, const prog_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);

    u8g2_DrawStr(u8g2, TEXT_X, HEADER_BASELINE, "PROG");
    draw_title_toggles(u8g2, view);
    draw_header_rule(u8g2);

    if (view == NULL || view->count == 0) {
        u8g2_SetFont(u8g2, u8g2_font_5x7_tf);
        u8g2_DrawStr(u8g2, 8, 38, "No entries");
        return;
    }

    draw_entry_list(u8g2, view);
    u8g2_SetFont(u8g2, u8g2_font_5x7_tf);
    draw_status_line(u8g2, view);
}
