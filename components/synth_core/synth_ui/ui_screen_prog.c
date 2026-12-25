#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "synth_ui/ui_turn.h"
#include "sequencer_core.h"
#include "seq_core_config.h"

_Static_assert(PROG_VIEW_MAX_ENTRIES == PROG_GEN_MAX_ENTRIES,
               "the view holds every progression entry");

#define PITCH_CLASSES 12

static const uint8_t s_duration_choices_bars[] = { 1, 2, 3, 4, 8, 16 };
#define DURATION_CHOICE_COUNT \
    ((int)(sizeof(s_duration_choices_bars) / sizeof(s_duration_choices_bars[0])))

static uint8_t s_cursor     = PROG_CURSOR_ENABLE;
static bool    s_editing    = false;
static uint8_t s_edit_field = PROG_EDIT_ROOT;

static uint8_t cursor_stop_of_last_entry(void)
{
    uint8_t entry_count = sequencer_core_progression_get_count();
    return (uint8_t)(PROG_CURSOR_FIRST_ENTRY + entry_count - 1);
}

static uint8_t cursor_stop_of_apply_mode_toggle(uint8_t last_entry_stop)
{
    return (uint8_t)(last_entry_stop + 1);
}

static bool cursor_is_on_entry(uint8_t last_entry_stop)
{
    return s_cursor >= PROG_CURSOR_FIRST_ENTRY && s_cursor <= last_entry_stop;
}

static uint8_t entry_index_at_cursor(void)
{
    return (uint8_t)(s_cursor - PROG_CURSOR_FIRST_ENTRY);
}

void prog_build_view(prog_view_t *out)
{
    out->count           = sequencer_core_progression_get_count();
    out->enabled         = sequencer_core_progression_get_enabled();
    out->apply_at_bar    = sequencer_core_progression_get_apply_at_bar();
    out->current_entry   = sequencer_core_progression_get_current();
    out->cursor          = s_cursor;
    out->editing         = s_editing;
    out->edit_field      = s_edit_field;
    out->bars_in_current = sequencer_core_progression_bars_in_current();

    for (uint8_t i = 0; i < out->count && i < PROG_VIEW_MAX_ENTRIES; i++) {
        prog_entry_view_t *entry = &out->entries[i];
        sequencer_core_progression_get_entry(i, &entry->root, &entry->chord_type,
                                             &entry->duration_bars);
    }
}

uint32_t prog_view_build_and_hash(prog_view_t *out)
{
    prog_build_view(out);
    uint32_t hash = FNV1A_OFFSET;
    hash = FNV1A_VALUE(hash, out->enabled);
    hash = FNV1A_VALUE(hash, out->apply_at_bar);
    hash = FNV1A_VALUE(hash, out->count);
    hash = FNV1A_VALUE(hash, out->current_entry);
    hash = FNV1A_VALUE(hash, out->cursor);
    hash = FNV1A_VALUE(hash, out->editing);
    hash = FNV1A_VALUE(hash, out->edit_field);
    hash = FNV1A_VALUE(hash, out->bars_in_current);
    for (uint8_t i = 0; i < out->count; i++) hash = FNV1A_VALUE(hash, out->entries[i]);
    return hash;
}

bool synth_ui_prog_is_active(void)
{
    return ui_state.ui_mode == UI_MODE_PROG && !ui_state.menu_open;
}

static int longest_duration_choice_up_to(uint8_t duration_bars)
{
    int index = 0;
    for (int i = 0; i < DURATION_CHOICE_COUNT; i++) {
        if (s_duration_choices_bars[i] <= duration_bars) index = i;
    }
    return index;
}

static void edit_selected_entry(int delta)
{
    uint8_t      root;
    chord_type_t chord_type;
    uint8_t      duration_bars;
    uint8_t      index = entry_index_at_cursor();
    sequencer_core_progression_get_entry(index, &root, &chord_type, &duration_bars);
    switch (s_edit_field) {
        case PROG_EDIT_ROOT:
            root = (uint8_t)ui_wrap_index((int)root + delta, PITCH_CLASSES);
            break;
        case PROG_EDIT_CHORD_TYPE:
            chord_type = chord_type_next_multi_note(chord_type, delta);
            break;
        default:
            duration_bars = s_duration_choices_bars[
                ui_wrap_index(longest_duration_choice_up_to(duration_bars) + delta, DURATION_CHOICE_COUNT)];
            break;
    }
    sequencer_core_progression_set_entry(index, root, chord_type, duration_bars);
}

static void move_cursor(int delta, uint8_t last_entry_stop)
{
    int last   = (int)cursor_stop_of_apply_mode_toggle(last_entry_stop);
    int cursor = (int)s_cursor + delta;
    if (cursor < PROG_CURSOR_ENABLE) cursor = last;
    else if (cursor > last)          cursor = PROG_CURSOR_ENABLE;
    s_cursor = (uint8_t)cursor;
}

bool synth_ui_prog_handle_encoder(int delta)
{
    if (!synth_ui_prog_is_active()) return false;
    uint8_t last_entry_stop = cursor_stop_of_last_entry();
    if (s_editing && cursor_is_on_entry(last_entry_stop)) edit_selected_entry(delta);
    else                                                  move_cursor(delta, last_entry_stop);
    ui_force_redraw = true;
    return true;
}

static void advance_entry_edit(void)
{
    if (!s_editing) {
        s_editing    = true;
        s_edit_field = PROG_EDIT_ROOT;
    } else if (s_edit_field < PROG_EDIT_DURATION) {
        s_edit_field++;
    } else {
        s_editing    = false;
        s_edit_field = PROG_EDIT_ROOT;
    }
}

bool synth_ui_prog_handle_button(void)
{
    if (!synth_ui_prog_is_active()) return false;
    if (s_cursor == PROG_CURSOR_ENABLE) {
        sequencer_core_progression_set_enabled(!sequencer_core_progression_get_enabled());
    } else if (s_cursor == cursor_stop_of_apply_mode_toggle(cursor_stop_of_last_entry())) {
        sequencer_core_progression_set_apply_at_bar(!sequencer_core_progression_get_apply_at_bar());
    } else {
        advance_entry_edit();
    }
    ui_force_redraw = true;
    return true;
}

bool synth_ui_prog_add_entry(void)
{
    if (!synth_ui_prog_is_active()) return false;
    if (sequencer_core_progression_add_entry()) {
        s_cursor  = cursor_stop_of_last_entry();
        s_editing = false;
    }
    ui_force_redraw = true;
    return true;
}

bool synth_ui_prog_delete_entry(void)
{
    if (!synth_ui_prog_is_active()) return false;
    if (cursor_is_on_entry(cursor_stop_of_last_entry())) {
        sequencer_core_progression_delete_entry(entry_index_at_cursor());
        uint8_t last_remaining_stop = cursor_stop_of_last_entry();
        if (s_cursor > last_remaining_stop) s_cursor = last_remaining_stop;
        s_editing = false;
    }
    ui_force_redraw = true;
    return true;
}
