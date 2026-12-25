#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "synth_ui/ui_turn.h"
#include "sequencer_core.h"
#include "amy.h"
#include "seq_core_config.h"
#include "seq_clamp.h"
#include <math.h>
#include <stdio.h>

#define PERCENT_PER_DETENT       5
#define PITCH_CLASSES            12

typedef struct {
    uint8_t count;
    uint8_t ids[LM_COUNT];
} visible_rows_t;

typedef struct {
    bool         enabled;
    uint8_t      root;
    chord_type_t type;
} layer_chord_t;

static menu_item_view_t    s_items[LM_COUNT];
static voice_target_kind_t s_target = VT_SELECTED_TRACK;

static const char *const ROW_LABELS[] = {
    [LM_TRACK]       = "Track",
    [LM_LEVEL]       = "Level",
    [LM_KEYTRACK]    = "Key",
    [LM_FOLLOW]      = "Follow",
    [LM_MUTE]        = "Mute",
    [LM_SOLO]        = "Solo",
    [LM_CLEAR_SOLOS] = "ClrSolo",
    [LM_FRAME]       = "Frame",
    [LM_UNISON]      = "Unison",
    [LM_PCM]         = "PCM",
    [LM_STEPS]       = "Steps",
    [LM_SWING]       = "Swing",
    [LM_PATCH_SCOPE] = "Patch",
    [LM_GATE]        = "Gate",
    [LM_GLIDE]       = "Glide",
    [LM_GROOVE]      = "Groove",
    [LM_CHORD]       = "Chord",
    [LM_ROOT]        = "Root",
    [LM_TYPE]        = "Type",
    [LM_BACK]        = "< Back",
};
_Static_assert(sizeof(ROW_LABELS) / sizeof(ROW_LABELS[0]) == LM_COUNT, "one label per row");

static const char *const FOLLOW_NAMES[SEQ_FOLLOW_COUNT] = {
    [SEQ_FOLLOW_CHORD] = "CHORD",
    [SEQ_FOLLOW_ROOT]  = "ROOT",
    [SEQ_FOLLOW_OFF]   = "OFF",
};

static const uint16_t ASCENDING_GATE_DETENTS_PCT[] = {
    10, 15, 20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100,
    200, 300, 400, 600, 800, SEQ_GATE_HOLD
};
#define GATE_DETENT_COUNT \
    ((int)(sizeof(ASCENDING_GATE_DETENTS_PCT) / sizeof(ASCENDING_GATE_DETENTS_PCT[0])))

uint8_t ui_swing_step(uint8_t swing_pct, int dir)
{
    int max_delay_ticks = (int)SEQ_SWING_TICKS(SEQ_SWING_PCT_MAX);
    int delay_ticks     = (int)SEQ_SWING_TICKS(swing_pct) + dir;
    return SEQ_SWING_PCT_FOR_TICKS(SEQ_CLAMP_INT(delay_ticks, 0, max_delay_ticks));
}

void ui_swing_format(char *buf, size_t len, uint8_t swing_pct)
{
    uint32_t delay_ticks      = SEQ_SWING_TICKS(swing_pct);
    uint32_t long_step_ticks  = SEQ_TICKS_PER_STEP + delay_ticks;
    uint32_t step_pair_ticks  = 2u * SEQ_TICKS_PER_STEP;
    unsigned long_step_pct    = (unsigned)((100u * long_step_ticks + SEQ_TICKS_PER_STEP - 1u)
                                           / step_pair_ticks);
    bool     is_triplet_swing = 3u * delay_ticks == SEQ_TICKS_PER_STEP;
    snprintf(buf, len, is_triplet_swing ? "%uT" : "%u%%", long_step_pct);
}

uint16_t ui_gate_ladder_step(uint16_t gate_pct, int dir)
{
    const uint16_t *detents = ASCENDING_GATE_DETENTS_PCT;
    if (dir == 0) return gate_pct;
    if (dir > 0) {
        for (int i = 0; i < GATE_DETENT_COUNT; i++) {
            if (detents[i] > gate_pct) return detents[i];
        }
        return detents[GATE_DETENT_COUNT - 1];
    }
    for (int i = GATE_DETENT_COUNT - 1; i >= 0; i--) {
        if (detents[i] < gate_pct) return detents[i];
    }
    return detents[0];
}

void ui_gate_format(char *buf, size_t len, uint16_t gate_pct)
{
    if (gate_pct == SEQ_GATE_HOLD)
        snprintf(buf, len, "Hold");
    else if (gate_pct > GATE_FULL_STEP_PCT)
        snprintf(buf, len, "%u st", (unsigned)(gate_pct / GATE_FULL_STEP_PCT));
    else
        snprintf(buf, len, "%u%%", (unsigned)gate_pct);
}

void layermenu_menu_set_voice_target(voice_target_kind_t kind)
{
    s_target = kind;
}

voice_target_kind_t layermenu_menu_voice_target(void)
{
    return s_target;
}

static bool on_melodic_layer(void)
{
    return vt_active_melodic_layer() != NO_MELODIC_LAYER;
}

static bool on_pcm_drum_layer(void)
{
    uint8_t layer = ui_state.active_layer_idx;
    return layer < ui_state.num_layers &&
           ui_state.layers[layer].type == SEQ_LAYER_DRUM &&
           sequencer_core_get_drum_engine() == SEQ_DRUM_PCM;
}

static bool on_wavetable_track(void)
{
    uint8_t layer = vt_active_melodic_layer();
    if (layer == NO_MELODIC_LAYER) return false;
    return sequencer_core_is_wavetable_patch(
        sequencer_core_get_melodic_track_patch(layer, ui_state.selected_track));
}

static uint8_t active_layer_track_count(void)
{
    uint8_t layer = ui_state.active_layer_idx;
    if (layer >= ui_state.num_layers) return SEQ_TRACKS_DEFAULT;
    return ui_state.layers[layer].num_tracks;
}

static layer_chord_t get_layer_chord(uint8_t layer)
{
    layer_chord_t chord = { .enabled = false, .root = 0, .type = CHORD_MAJ };
    sequencer_core_get_layer_chord(layer, &chord.enabled, &chord.root, &chord.type);
    return chord;
}

static bool row_is_visible(layer_item_id_t row)
{
    switch (row) {
    case LM_BACK:        return true;
    case LM_LEVEL:       return s_target != VT_DRONE;
    case LM_KEYTRACK:    return s_target != VT_DRONE && vt_has_filter(s_target);
    case LM_MUTE:        return vt_has_mute(s_target);
    case LM_SOLO:        return vt_has_solo(s_target);
    case LM_CLEAR_SOLOS: return vt_has_solo(s_target) && sequencer_core_any_solo();
    case LM_UNISON:      return vt_has_unison(s_target);
    case LM_GATE:        return vt_has_gate(s_target);
    case LM_GLIDE:       return vt_has_glide(s_target);
    case LM_FRAME:       return s_target == VT_SELECTED_TRACK && on_wavetable_track();
    case LM_PCM:         return s_target == VT_SELECTED_TRACK && on_pcm_drum_layer();
    default:             return s_target == VT_SELECTED_TRACK;
    }
}

static visible_rows_t get_visible_rows(void)
{
    visible_rows_t rows = { .count = 0 };
    for (uint8_t row = 0; row < LM_COUNT; row++) {
        if (row_is_visible((layer_item_id_t)row)) rows.ids[rows.count++] = row;
    }
    return rows;
}

static layer_item_id_t visible_row_at(uint8_t idx)
{
    visible_rows_t rows = get_visible_rows();
    return (idx < rows.count) ? (layer_item_id_t)rows.ids[idx] : LM_COUNT;
}

uint8_t layermenu_menu_row_index(uint8_t id)
{
    visible_rows_t rows = get_visible_rows();
    for (uint8_t i = 0; i < rows.count; i++) {
        if (rows.ids[i] == id) return i;
    }
    return LAYERMENU_ROW_NOT_VISIBLE;
}

uint8_t layermenu_menu_item_count(void)
{
    return get_visible_rows().count;
}

void layermenu_menu_clamp_selected_track(void)
{
    if (s_target != VT_SELECTED_TRACK) return;
    if (ui_state.selected_track >= active_layer_track_count()) ui_state.selected_track = 0;
}

void layermenu_menu_clamp_cursor(void)
{
    uint8_t last_row = (uint8_t)(layermenu_menu_item_count() - 1u);
    if (ui_state.menu_cursor > last_row) ui_state.menu_cursor = last_row;
}

const char *layermenu_menu_title(void)
{
    const char *voice_title = vt_title(s_target);
    if (voice_title) return voice_title;
    static char s_title[28];
    snprintf(s_title, sizeof(s_title), "LAYER  L%u/%u  T%u",
             (unsigned)(ui_state.active_layer_idx + 1u),
             (unsigned)ui_state.num_layers,
             (unsigned)(ui_state.selected_track + 1u));
    return s_title;
}

static bool row_needs_melodic_layer(layer_item_id_t row)
{
    switch (row) {
    case LM_FOLLOW:
    case LM_PATCH_SCOPE:
    case LM_GLIDE:
    case LM_GROOVE:
    case LM_CHORD:
    case LM_ROOT:
    case LM_TYPE:
        return true;
    default:
        return false;
    }
}

static bool row_applies(layer_item_id_t row)
{
    return s_target != VT_SELECTED_TRACK || !row_needs_melodic_layer(row) || on_melodic_layer();
}

static bool row_is_editable(layer_item_id_t row)
{
    if (!row_applies(row)) return false;
    switch (row) {
    case LM_CHORD:
    case LM_ROOT:
    case LM_TYPE:
        return !sequencer_core_progression_get_enabled();
    case LM_CLEAR_SOLOS:
    case LM_UNISON:
    case LM_PCM:
    case LM_BACK:
    case LM_COUNT:
        return false;
    default:
        return true;
    }
}

static int fraction_to_percent(float fraction)
{
    return (int)lroundf(fraction * 100.0f);
}

static float percent_to_fraction(int percent)
{
    return (float)percent / 100.0f;
}

static void format_text(char *value, const char *text)
{
    snprintf(value, MENU_VALUE_LEN, "%s", text);
}

static void format_on_off(char *value, bool on)
{
    format_text(value, on ? "ON" : "OFF");
}

static void format_number(char *value, unsigned number)
{
    snprintf(value, MENU_VALUE_LEN, "%u", number);
}

static void format_percent(char *value, unsigned percent)
{
    snprintf(value, MENU_VALUE_LEN, "%u%%", percent);
}

static void format_key_tracking(char *value)
{
    seq_filter_t filter = {0};
    vt_get_filter(s_target, &filter);
    format_percent(value, (unsigned)fraction_to_percent(filter.key_track));
}

static void format_wavetable_frame(char *value, uint8_t setting)
{
    if (setting == SEQ_WT_FRAME_UNSET) format_text(value, "Auto");
    else                                  format_number(value, setting - SEQ_WT_FRAME_FIRST);
}

static void format_chord_row(char *value, layer_item_id_t row, uint8_t layer)
{
    if (sequencer_core_progression_get_enabled()) {
        format_text(value, row == LM_CHORD ? "(prog)" : "--");
        return;
    }
    layer_chord_t chord = get_layer_chord(layer);
    if (row == LM_CHORD)     format_on_off(value, chord.enabled);
    else if (row == LM_ROOT) format_text(value, chord_root_name(chord.root));
    else                     format_text(value, chord_type_name(chord.type));
}

static void format_row_value(char *value, layer_item_id_t row)
{
    uint8_t layer = ui_state.active_layer_idx;
    uint8_t track = ui_state.selected_track;

    if (!row_applies(row)) {
        format_text(value, "--");
        return;
    }
    switch (row) {
    case LM_TRACK:
        format_number(value, track + 1u);
        break;
    case LM_LEVEL:
        format_percent(value, (unsigned)fraction_to_percent(vt_get_level(s_target)));
        break;
    case LM_KEYTRACK:
        format_key_tracking(value);
        break;
    case LM_FOLLOW:
        format_text(value, FOLLOW_NAMES[sequencer_core_get_track_follow(layer, track)]);
        break;
    case LM_MUTE:
        format_on_off(value, vt_get_mute(s_target));
        break;
    case LM_SOLO:
        format_on_off(value, vt_get_solo(s_target));
        break;
    case LM_FRAME:
        format_wavetable_frame(value, sequencer_core_get_track_wt_frame(layer, track));
        break;
    case LM_UNISON:
    case LM_PCM:
        format_text(value, ">");
        break;
    case LM_STEPS:
        format_number(value, ui_state.layers[layer].num_steps);
        break;
    case LM_SWING:
        ui_swing_format(value, MENU_VALUE_LEN, sequencer_core_get_layer_swing_pct(layer));
        break;
    case LM_PATCH_SCOPE:
        format_text(value, sequencer_core_get_patch_scope(layer) == SEQ_PATCH_SCOPE_TRACK
                               ? "TRACK" : "LAYER");
        break;
    case LM_GATE:
        ui_gate_format(value, MENU_VALUE_LEN, vt_get_gate_pct(s_target));
        break;
    case LM_GLIDE:
        snprintf(value, MENU_VALUE_LEN, "%ums", (unsigned)vt_get_glide_ms(s_target));
        break;
    case LM_GROOVE:
        format_percent(value, sequencer_core_get_melodic_groove_pct(layer));
        break;
    case LM_CHORD:
    case LM_ROOT:
    case LM_TYPE:
        format_chord_row(value, row, layer);
        break;
    case LM_CLEAR_SOLOS:
    case LM_BACK:
    default:
        format_text(value, "");
        break;
    }
}

const menu_item_view_t *layermenu_menu_build_items(void)
{
    visible_rows_t rows = get_visible_rows();
    for (uint8_t i = 0; i < rows.count; i++) {
        layer_item_id_t row = (layer_item_id_t)rows.ids[i];
        snprintf(s_items[i].label, MENU_LABEL_LEN, "%s", ROW_LABELS[row]);
        format_row_value(s_items[i].value, row);
    }
    return s_items;
}

bool layermenu_menu_item_is_back(uint8_t idx)
{
    return visible_row_at(idx) == LM_BACK;
}

bool layermenu_menu_handle_click(uint8_t idx)
{
    layer_item_id_t row = visible_row_at(idx);
    if (row == LM_CLEAR_SOLOS) sequencer_core_clear_all_solos();
    return row_is_editable(row) && !ui_state.menu_editing;
}

static int step_percent(int percent, int dir)
{
    return SEQ_CLAMP_INT(percent + dir * PERCENT_PER_DETENT, 0, 100);
}

static void step_selected_track(int dir)
{
    int count = active_layer_track_count();
    int track = (int)ui_state.selected_track + dir;
    if (track < 0)           track += count;
    else if (track >= count) track -= count;
    ui_state.selected_track = (uint8_t)track;
}

static void step_level(int dir)
{
    int percent = step_percent(fraction_to_percent(vt_get_level(s_target)), dir);
    vt_set_level(s_target, percent_to_fraction(percent));
}

static void step_key_tracking(int dir)
{
    seq_filter_t filter;
    if (!vt_get_filter(s_target, &filter)) return;
    sequencer_core_filter_seed_default(&filter);
    filter.key_track =
        percent_to_fraction(step_percent(fraction_to_percent(filter.key_track), dir));
    vt_set_filter(s_target, &filter);
}

static void step_follow(uint8_t layer, uint8_t track, int dir)
{
    int follow = ui_wrap_index((int)sequencer_core_get_track_follow(layer, track) + dir,
                               SEQ_FOLLOW_COUNT);
    sequencer_core_set_track_follow(layer, track, (seq_follow_t)follow);
}

static void step_wavetable_frame(uint8_t layer, uint8_t track, int dir)
{
    uint8_t setting = (uint8_t)SEQ_CLAMP_INT(
        (int)sequencer_core_get_track_wt_frame(layer, track) + dir,
        SEQ_WT_FRAME_UNSET, SEQ_WT_FRAME_LAST);
    if (sequencer_core_get_patch_scope(layer) == SEQ_PATCH_SCOPE_TRACK)
        sequencer_core_set_track_wt_frame(layer, track, setting);
    else
        sequencer_core_set_layer_wt_frame(layer, setting);
}

static void toggle_step_count(uint8_t layer)
{
    bool is_long = ui_state.layers[layer].num_steps == SEQ_MAX_STEPS;
    synth_ui_set_layer_steps(layer, is_long ? SEQ_STEPS_DEFAULT : SEQ_MAX_STEPS);
}

static void step_swing(uint8_t layer, int dir)
{
    sequencer_core_set_layer_swing_pct(
        layer, ui_swing_step(sequencer_core_get_layer_swing_pct(layer), dir));
}

static void toggle_patch_scope(uint8_t layer)
{
    bool is_per_track = sequencer_core_get_patch_scope(layer) == SEQ_PATCH_SCOPE_TRACK;
    sequencer_core_set_patch_scope(layer, is_per_track ? SEQ_PATCH_SCOPE_LAYER
                                                       : SEQ_PATCH_SCOPE_TRACK);
}

static void step_gate(int dir)
{
    uint16_t gate_pct = vt_get_gate_pct(s_target);
    if (s_target == VT_SELECTED_TRACK)
        gate_pct = ui_gate_ladder_step(gate_pct, dir);
    else
        gate_pct = (uint16_t)SEQ_CLAMP_INT((int)gate_pct + dir * PERCENT_PER_DETENT,
                                           SEQ_GATE_PCT_MIN, GATE_FULL_STEP_PCT);
    vt_set_gate_pct(s_target, gate_pct);
}

static void step_glide(int dir)
{
    int glide_ms = (int)vt_get_glide_ms(s_target) + dir;
    vt_set_glide_ms(s_target, (uint16_t)(glide_ms < 0 ? 0 : glide_ms));
}

static void step_groove(uint8_t layer, int dir)
{
    int percent = step_percent(sequencer_core_get_melodic_groove_pct(layer), dir);
    sequencer_core_set_melodic_groove_pct(layer, (uint8_t)percent);
}

static void toggle_chord(uint8_t layer)
{
    layer_chord_t chord = get_layer_chord(layer);
    if (chord.enabled) sequencer_core_clear_layer_chord(layer);
    else               sequencer_core_set_layer_chord(layer, chord.root, chord.type);
}

static void step_chord_root(uint8_t layer, int dir)
{
    layer_chord_t chord = get_layer_chord(layer);
    if (!chord.enabled) return;
    uint8_t root = (uint8_t)ui_wrap_index(chord.root + dir, PITCH_CLASSES);
    sequencer_core_set_layer_chord(layer, root, chord.type);
}

static void step_chord_type(uint8_t layer, int dir)
{
    layer_chord_t chord = get_layer_chord(layer);
    if (!chord.enabled) return;
    sequencer_core_set_layer_chord(layer, chord.root,
                                   chord_type_next_multi_note(chord.type, dir));
}

void layermenu_menu_edit_value(uint8_t idx, int delta)
{
    if (delta == 0) return;
    int             dir = (delta > 0) ? 1 : -1;
    layer_item_id_t row = visible_row_at(idx);
    if (!row_is_editable(row)) return;

    uint8_t layer = ui_state.active_layer_idx;
    uint8_t track = ui_state.selected_track;

    switch (row) {
    case LM_TRACK:       step_selected_track(dir);                          break;
    case LM_LEVEL:       step_level(dir);                                   break;
    case LM_KEYTRACK:    step_key_tracking(dir);                            break;
    case LM_FOLLOW:      step_follow(layer, track, dir);                    break;
    case LM_MUTE:        vt_set_mute(s_target, !vt_get_mute(s_target));     break;
    case LM_SOLO:        vt_set_solo(s_target, !vt_get_solo(s_target));     break;
    case LM_FRAME:       step_wavetable_frame(layer, track, dir);           break;
    case LM_STEPS:       toggle_step_count(layer);                          break;
    case LM_SWING:       step_swing(layer, dir);                            break;
    case LM_PATCH_SCOPE: toggle_patch_scope(layer);                         break;
    case LM_GATE:        step_gate(dir);                                    break;
    case LM_GLIDE:       step_glide(dir);                                   break;
    case LM_GROOVE:      step_groove(layer, dir);                           break;
    case LM_CHORD:       toggle_chord(layer);                               break;
    case LM_ROOT:        step_chord_root(layer, dir);                       break;
    case LM_TYPE:        step_chord_type(layer, dir);                       break;
    default:                                                                break;
    }
}
