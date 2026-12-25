#include "sdkconfig.h"
#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_menu_row.h"
#include "sequencer_core.h"
#include "seq_chords.h"
#include "quantizer.h"
#include "seq_core_config.h"
#include <stdio.h>
#include <string.h>

typedef enum { CHORDS_VIEW_SLOT_LIST = 0, CHORDS_VIEW_SLOT_EDIT } chords_view_t;

enum {
    CHORDS_LIST_ROW_BACK = SEQ_CHORD_SLOTS,
    CHORDS_LIST_ROW_COUNT
};

enum {
    CHORDS_EDIT_ROW_ROOT = 0,
    CHORDS_EDIT_ROW_TYPE,
    CHORDS_EDIT_ROW_CLEAR,
    CHORDS_EDIT_ROW_BACK,
    CHORDS_EDIT_ROW_COUNT
};

#define CHORDS_NEW_ROOT_NOTE 60
#define CHORDS_NEW_TYPE      CHORD_MAJ

static chords_view_t s_view       = CHORDS_VIEW_SLOT_LIST;
static uint8_t       s_open_slot  = 0;
static uint8_t       s_root_note  = CHORDS_NEW_ROOT_NOTE;
static chord_type_t  s_chord_type = CHORDS_NEW_TYPE;

static menu_item_view_t s_items[CHORDS_LIST_ROW_COUNT];
_Static_assert((int)CHORDS_EDIT_ROW_COUNT <= (int)CHORDS_LIST_ROW_COUNT, "both views share s_items");

_Static_assert(SEQ_CHORD_MAX_NOTES_DX7_CAN_PLAY <= SEQ_CHORD_MAX_NOTES, "a selectable chord fits its slot");

static bool chord_type_selectable(chord_type_t type)
{
    uint8_t notes = quantizer_chord_tone_count(type);
    return notes >= 2 && notes <= SEQ_CHORD_MAX_NOTES_DX7_CAN_PLAY;
}

static uint8_t chord_type_top_interval(chord_type_t type)
{
    uint8_t notes = quantizer_chord_tone_count(type);
    return notes ? (uint8_t)quantizer_chord_intervals(type)[notes - 1] : 0;
}

static uint8_t highest_root_in_range(chord_type_t type)
{
    int highest = (int)SEQ_MELODIC_NOTE_MAX - (int)chord_type_top_interval(type);
    return (highest < SEQ_MELODIC_NOTE_MIN) ? SEQ_MELODIC_NOTE_MIN : (uint8_t)highest;
}

static chord_type_t next_selectable_type(chord_type_t current, int dir)
{
    chord_type_t candidate = current;
    for (int tried = 0; tried < CHORD_MULTI_NOTE_COUNT; tried++) {
        candidate = chord_type_next_multi_note(candidate, dir);
        if (chord_type_selectable(candidate)) return candidate;
    }
    return current;
}

static void chord_build(uint8_t root_note, chord_type_t type, seq_chord_t *out)
{
    memset(out, 0, sizeof(*out));
    const int8_t *intervals = quantizer_chord_intervals(type);
    if (!intervals) return;
    for (uint8_t i = 0; i < SEQ_CHORD_MAX_NOTES && intervals[i] >= 0; i++) {
        int note = (int)root_note + (int)intervals[i];
        if (note < SEQ_MELODIC_NOTE_MIN) note = SEQ_MELODIC_NOTE_MIN;
        if (note > SEQ_MELODIC_NOTE_MAX) note = SEQ_MELODIC_NOTE_MAX;
        out->notes[out->count++] = (uint8_t)note;
    }
}

static bool chord_has_intervals_of(const seq_chord_t *chord, chord_type_t type)
{
    if (quantizer_chord_tone_count(type) != chord->count) return false;
    const int8_t *intervals = quantizer_chord_intervals(type);
    for (uint8_t i = 0; i < chord->count; i++) {
        if ((int)chord->notes[i] - (int)chord->notes[0] != (int)intervals[i]) return false;
    }
    return true;
}

static bool chord_find_selectable_type(const seq_chord_t *chord, chord_type_t *type)
{
    for (uint8_t i = 0; i < CHORD_MULTI_NOTE_COUNT; i++) {
        chord_type_t candidate = chord_type_menu_order[i];
        if (chord_type_selectable(candidate) && chord_has_intervals_of(chord, candidate)) {
            *type = candidate;
            return true;
        }
    }
    return false;
}

static chord_type_t recognised_type_or(const seq_chord_t *chord, chord_type_t fallback)
{
    chord_type_t recognised;
    return chord_find_selectable_type(chord, &recognised) ? recognised : fallback;
}

static bool layer_is_melodic(uint8_t layer)
{
    return layer < ui_state.num_layers && ui_state.layers[layer].type == SEQ_LAYER_MELODIC;
}

static bool find_audition_track(uint8_t *layer, uint8_t *track)
{
    uint8_t active_layer = ui_state.active_layer_idx;
    if (layer_is_melodic(active_layer)) {
        *layer = active_layer;
        *track = ui_state.selected_track;
        return true;
    }
    for (uint8_t i = 0; i < ui_state.num_layers; i++) {
        if (layer_is_melodic(i)) {
            *layer = i;
            *track = 0;
            return true;
        }
    }
    return false;
}

static void audition(const seq_chord_t *chord)
{
    uint8_t layer, track;
    if (!find_audition_track(&layer, &track)) return;
    sequencer_core_audition_chord(layer, track, chord);
}

static void store_and_audition_open_slot(void)
{
    seq_chord_t chord;
    chord_build(s_root_note, s_chord_type, &chord);
    seq_chords_set(s_open_slot, &chord);
    audition(&chord);
}

const char *chords_menu_title(void)
{
    static char s_title[16];
    if (s_view == CHORDS_VIEW_SLOT_EDIT) {
        snprintf(s_title, sizeof(s_title), "CHORD CH%u", (unsigned)(s_open_slot + 1u));
        return s_title;
    }
    return "CHORDS";
}

static void format_slot_value(char value[MENU_VALUE_LEN], uint8_t slot)
{
    seq_chord_t chord;
    if (!seq_chords_get(slot, &chord) || chord.count == 0) {
        snprintf(value, MENU_VALUE_LEN, "--");
        return;
    }
    char lowest_note[4];
    ui_note_name(chord.notes[0], lowest_note);
    chord_type_t type;
    if (chord_find_selectable_type(&chord, &type)) {
        snprintf(value, MENU_VALUE_LEN, "%s%s", lowest_note, chord_type_name(type));
    } else {
        snprintf(value, MENU_VALUE_LEN, "%s x%u", lowest_note, (unsigned)chord.count);
    }
}

static void build_slot_list_items(void)
{
    for (uint8_t slot = 0; slot < SEQ_CHORD_SLOTS; slot++) {
        snprintf(s_items[slot].label, MENU_LABEL_LEN, "CH%u", (unsigned)(slot + 1u));
        format_slot_value(s_items[slot].value, slot);
    }
    menu_row_set_action(&s_items[CHORDS_LIST_ROW_BACK], "< Back");
}

static void build_slot_edit_items(void)
{
    char root_name[4];
    ui_note_name(s_root_note, root_name);

    menu_row_set(&s_items[CHORDS_EDIT_ROW_ROOT], "Root", "%s", root_name);
    menu_row_set(&s_items[CHORDS_EDIT_ROW_TYPE], "Type", "%s", chord_type_name(s_chord_type));
    menu_row_set_action(&s_items[CHORDS_EDIT_ROW_CLEAR], "Clear");
    menu_row_set_action(&s_items[CHORDS_EDIT_ROW_BACK], "< Back");
}

const menu_item_view_t *chords_menu_build_items(void)
{
    if (s_view == CHORDS_VIEW_SLOT_LIST) build_slot_list_items();
    else                                 build_slot_edit_items();
    return s_items;
}

uint8_t chords_menu_item_count(void)
{
    return (s_view == CHORDS_VIEW_SLOT_LIST) ? CHORDS_LIST_ROW_COUNT : CHORDS_EDIT_ROW_COUNT;
}

bool chords_menu_item_is_back(uint8_t idx)
{
    return s_view == CHORDS_VIEW_SLOT_LIST && idx == CHORDS_LIST_ROW_BACK;
}

static void open_slot(uint8_t slot)
{
    seq_chord_t chord = { 0 };
    bool slot_filled = seq_chords_get(slot, &chord) && chord.count > 0;

    if (slot_filled) {
        chord_type_t type_of_previous_slot = s_chord_type;
        s_root_note  = chord.notes[0];
        s_chord_type = recognised_type_or(&chord, type_of_previous_slot);
    } else {
        s_root_note  = CHORDS_NEW_ROOT_NOTE;
        s_chord_type = CHORDS_NEW_TYPE;
    }
    if (!chord_type_selectable(s_chord_type)) s_chord_type = next_selectable_type(s_chord_type, 1);

    s_open_slot = slot;
    s_view = CHORDS_VIEW_SLOT_EDIT;
    ui_state.menu_cursor = 0;
    if (slot_filled) audition(&chord);
}

static void return_to_slot_list(void)
{
    s_view = CHORDS_VIEW_SLOT_LIST;
    ui_state.menu_cursor = s_open_slot;
}

bool chords_menu_handle_click(uint8_t idx)
{
    bool editing_after_click = false;
    if (s_view == CHORDS_VIEW_SLOT_LIST) {
        if (idx < SEQ_CHORD_SLOTS) open_slot(idx);
        return editing_after_click;
    }

    switch (idx) {
        case CHORDS_EDIT_ROW_ROOT:
        case CHORDS_EDIT_ROW_TYPE:
            editing_after_click = !ui_state.menu_editing;
            break;
        case CHORDS_EDIT_ROW_CLEAR:
            seq_chords_clear(s_open_slot);
            break;
        default:
            return_to_slot_list();
            break;
    }
    return editing_after_click;
}

static void step_root(int semitones)
{
    int root_note = (int)s_root_note + semitones;
    int highest   = (int)highest_root_in_range(s_chord_type);
    if (root_note < SEQ_MELODIC_NOTE_MIN) root_note = SEQ_MELODIC_NOTE_MIN;
    if (root_note > highest)              root_note = highest;
    s_root_note = (uint8_t)root_note;
}

static void step_chord_type(int delta)
{
    int dir   = (delta > 0) ? 1 : -1;
    int steps = (delta > 0) ? delta : -delta;
    for (int i = 0; i < steps; i++) s_chord_type = next_selectable_type(s_chord_type, dir);

    uint8_t highest = highest_root_in_range(s_chord_type);
    if (s_root_note > highest) s_root_note = highest;
}

void chords_menu_edit_value(uint8_t idx, int delta)
{
    if (s_view != CHORDS_VIEW_SLOT_EDIT || delta == 0) return;

    if (idx == CHORDS_EDIT_ROW_ROOT)      step_root(delta);
    else if (idx == CHORDS_EDIT_ROW_TYPE) step_chord_type(delta);
    else                                  return;

    store_and_audition_open_slot();
}

void chords_menu_reset(void)
{
    s_view = CHORDS_VIEW_SLOT_LIST;
}
