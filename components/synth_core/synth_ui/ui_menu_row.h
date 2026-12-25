#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include "display_menu.h"
#include "note_div.h"
#include "synth_ui.h"

static inline void menu_row_set_action(menu_item_view_t *row, const char *label)
{
    snprintf(row->label, sizeof row->label, "%s", label);
    row->value[0] = '\0';
}

[[gnu::format(printf, 3, 4)]]
static inline void menu_row_set(menu_item_view_t *row, const char *label, const char *value_format, ...)
{
    snprintf(row->label, sizeof row->label, "%s", label);
    va_list args;
    va_start(args, value_format);
    vsnprintf(row->value, sizeof row->value, value_format, args);
    va_end(args);
}

static inline void menu_row_set_sync_note(menu_item_view_t *row, const char *label, note_div_t div,
                                          bool synced, int longest_ms)
{
    if (!synced) {
        menu_row_set(row, label, "(%s)", note_div_label(div));
        return;
    }
    bool is_cut_short = note_div_ms(div, (float)seq_get_bpm()) > (float)longest_ms;
    menu_row_set(row, label, is_cut_short ? "%s*" : "%s", note_div_label(div));
}
