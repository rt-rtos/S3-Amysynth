#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "custompatches/drone_core.h"
#include "custompatches/drone_common.h"
#include "patch_names.h"
#include "seq_clamp.h"
#include <stdio.h>

typedef enum {
    DRONE_ROW_ENABLE = 0,
    DRONE_ROW_STUTTER,
    DRONE_ROW_PATCH,
    DRONE_ROW_ROOT,
    DRONE_ROW_CHORD,
    DRONE_ROW_FOLLOW,
    DRONE_ROW_LEVEL,
    DRONE_ROW_DUCK,
    DRONE_ROW_RATE,
    DRONE_ROW_GATE_LEN,
    DRONE_ROW_SWING,
    DRONE_ROW_PATTERN,
    DRONE_ROW_BLIP,
    DRONE_ROW_SUB,
    DRONE_ROW_SUB_INTERVAL,
    DRONE_ROW_COUNT
} drone_row_t;

static const char *const s_row_labels[DRONE_ROW_COUNT] = {
    [DRONE_ROW_ENABLE]       = "DRONE",
    [DRONE_ROW_STUTTER]      = "STUTTER",
    [DRONE_ROW_PATCH]        = "PATCH",
    [DRONE_ROW_ROOT]         = "ROOT",
    [DRONE_ROW_CHORD]        = "CHORD",
    [DRONE_ROW_FOLLOW]       = "FOLLOW",
    [DRONE_ROW_LEVEL]        = "LEVEL",
    [DRONE_ROW_DUCK]         = "DUCK",
    [DRONE_ROW_RATE]         = "RATE",
    [DRONE_ROW_GATE_LEN]     = "GATE",
    [DRONE_ROW_SWING]        = "SWING",
    [DRONE_ROW_PATTERN]      = "PATTERN",
    [DRONE_ROW_BLIP]         = "BLIP",
    [DRONE_ROW_SUB]          = "SUB",
    [DRONE_ROW_SUB_INTERVAL] = "SUB INT",
};

#define LEVEL_STEP      0.1f
#define DUCK_STEP       0.1f
#define GATE_LEN_STEP   0.05f
#define BLIP_STEP       0.05f
#define SWING_STEP_PCT  2

static drone_row_view_t s_row_views[DRONE_ROW_COUNT];
static drone_row_t      s_cursor_row  = DRONE_ROW_ENABLE;
static bool             s_editing_row = false;

static const char *on_off(bool on) { return on ? "ON" : "OFF"; }

static void write_patch_value(char value[DRONE_VALUE_LEN])
{
    uint16_t patch = drone_get_patch();
    const char *name = patch_name_for(patch);
    if (name) snprintf(value, DRONE_VALUE_LEN, "%s", name);
    else      snprintf(value, DRONE_VALUE_LEN, "%u", (unsigned)patch);
}

static void write_root_value(char value[DRONE_VALUE_LEN])
{
    char note_name[4];
    ui_note_name(drone_get_root_note(), note_name);
    snprintf(value, DRONE_VALUE_LEN, "%s", note_name);
}

static void write_chord_value(char value[DRONE_VALUE_LEN])
{
    bool set_by_progression = (drone_get_follow() == DRONE_FOLLOW_CHORD);
    snprintf(value, DRONE_VALUE_LEN, "%s",
             set_by_progression ? "(prog)" : chord_type_name(drone_get_chord()));
}

static void write_row_value(drone_row_t row, char value[DRONE_VALUE_LEN])
{
    switch (row) {
        case DRONE_ROW_ENABLE:
            snprintf(value, DRONE_VALUE_LEN, "%s", on_off(drone_get_enabled()));
            break;
        case DRONE_ROW_STUTTER:
            snprintf(value, DRONE_VALUE_LEN, "%s", on_off(drone_get_stutter()));
            break;
        case DRONE_ROW_PATCH: write_patch_value(value); break;
        case DRONE_ROW_ROOT:  write_root_value(value);  break;
        case DRONE_ROW_CHORD: write_chord_value(value); break;
        case DRONE_ROW_FOLLOW:
            snprintf(value, DRONE_VALUE_LEN, "%s", drone_follow_name(drone_get_follow()));
            break;
        case DRONE_ROW_LEVEL:
            snprintf(value, DRONE_VALUE_LEN, "%.1f", (double)drone_get_amp_peak());
            break;
        case DRONE_ROW_DUCK:
            snprintf(value, DRONE_VALUE_LEN, "%.1f", (double)drone_get_duck_depth());
            break;
        case DRONE_ROW_RATE:
            snprintf(value, DRONE_VALUE_LEN, "%s", note_div_label(drone_get_rate()));
            break;
        case DRONE_ROW_GATE_LEN:
            snprintf(value, DRONE_VALUE_LEN, "%.2f", (double)drone_get_gate_fraction());
            break;
        case DRONE_ROW_SWING:
            snprintf(value, DRONE_VALUE_LEN, "%u%%", (unsigned)drone_get_swing_pct());
            break;
        case DRONE_ROW_PATTERN:
            snprintf(value, DRONE_VALUE_LEN, "%s", drone_pattern_name(drone_get_pattern()));
            break;
        case DRONE_ROW_BLIP:
            snprintf(value, DRONE_VALUE_LEN, "%.2f", (double)drone_get_cutoff_dip_depth());
            break;
        case DRONE_ROW_SUB:
            snprintf(value, DRONE_VALUE_LEN, "%s", on_off(drone_get_sub_enabled()));
            break;
        case DRONE_ROW_SUB_INTERVAL:
            snprintf(value, DRONE_VALUE_LEN, "%d", (int)drone_get_sub_interval());
            break;
        default:
            value[0] = '\0';
            break;
    }
}

static bool row_acts_only_with_stutter(drone_row_t row)
{
    switch (row) {
        case DRONE_ROW_DUCK:
        case DRONE_ROW_RATE:
        case DRONE_ROW_GATE_LEN:
        case DRONE_ROW_SWING:
        case DRONE_ROW_PATTERN:
        case DRONE_ROW_BLIP:
            return true;
        default:
            return false;
    }
}

static void parenthesize(char value[DRONE_VALUE_LEN])
{
    char bare_value[DRONE_VALUE_LEN];
    snprintf(bare_value, sizeof(bare_value), "%s", value);
    snprintf(value, DRONE_VALUE_LEN, "(%.*s)", (int)(DRONE_VALUE_LEN - sizeof("()")), bare_value);
}

void drone_build_view(drone_view_t *out)
{
    for (drone_row_t row = 0; row < DRONE_ROW_COUNT; row++) {
        drone_row_view_t *view = &s_row_views[row];
        snprintf(view->label, sizeof(view->label), "%s", s_row_labels[row]);
        write_row_value(row, view->value);
        if (!drone_get_stutter() && row_acts_only_with_stutter(row)) parenthesize(view->value);
        view->has_step_mask = (row == DRONE_ROW_PATTERN);
        view->step_mask     = drone_pattern_mask(drone_get_pattern());
    }
    out->rows    = s_row_views;
    out->count   = DRONE_ROW_COUNT;
    out->cursor  = s_cursor_row;
    out->editing = s_editing_row;
    out->patch_select = ui_state.patch_select_held;
    out->patch_name   = patch_name_for(drone_get_patch());
}

static void step_row_value(drone_row_t row, int dir)
{
    switch (row) {
        case DRONE_ROW_ENABLE:
            drone_set_enabled(!drone_get_enabled());
            break;
        case DRONE_ROW_STUTTER:
            drone_set_stutter(!drone_get_stutter());
            break;
        case DRONE_ROW_PATCH:
            synth_ui_drone_cycle_patch(dir);
            break;
        case DRONE_ROW_ROOT:
            drone_set_root_note((uint8_t)SEQ_CLAMP_INT((int)drone_get_root_note() + dir,
                                                       DRONE_ROOT_MIN, DRONE_ROOT_MAX));
            break;
        case DRONE_ROW_CHORD:
            drone_set_chord(chord_type_next(drone_get_chord(), dir));
            break;
        case DRONE_ROW_FOLLOW: {
            int wrapped = ((int)drone_get_follow() + dir + DRONE_FOLLOW_COUNT) % DRONE_FOLLOW_COUNT;
            drone_set_follow((drone_follow_t)wrapped);
            break;
        }
        case DRONE_ROW_LEVEL:
            drone_set_amp_peak(drone_get_amp_peak() + (float)dir * LEVEL_STEP);
            break;
        case DRONE_ROW_DUCK:
            drone_set_duck_depth(drone_get_duck_depth() + (float)dir * DUCK_STEP);
            break;
        case DRONE_ROW_RATE:
            drone_set_rate((note_div_t)SEQ_CLAMP_INT((int)drone_get_rate() + dir,
                                                     0, NOTE_DIV_STD_COUNT - 1));
            break;
        case DRONE_ROW_GATE_LEN:
            drone_set_gate_fraction(drone_get_gate_fraction() + (float)dir * GATE_LEN_STEP);
            break;
        case DRONE_ROW_SWING:
            drone_set_swing_pct((uint8_t)SEQ_CLAMP_INT((int)drone_get_swing_pct() + dir * SWING_STEP_PCT,
                                                       0, DRONE_SWING_PCT_MAX));
            break;
        case DRONE_ROW_PATTERN:
            drone_set_pattern((drone_pattern_t)SEQ_CLAMP_INT((int)drone_get_pattern() + dir,
                                                             0, DRONE_PAT_COUNT - 1));
            break;
        case DRONE_ROW_BLIP:
            drone_set_cutoff_dip_depth(drone_get_cutoff_dip_depth() + (float)dir * BLIP_STEP);
            break;
        case DRONE_ROW_SUB:
            drone_set_sub_enabled(!drone_get_sub_enabled());
            break;
        case DRONE_ROW_SUB_INTERVAL:
            drone_set_sub_interval((int8_t)SEQ_CLAMP_INT((int)drone_get_sub_interval() + dir,
                                                         DRONE_SUB_INTERVAL_MIN,
                                                         DRONE_SUB_INTERVAL_MAX));
            break;
        default:
            break;
    }
}

void synth_ui_drone_handle_encoder(long delta)
{
    if (delta == 0) return;
    if (s_editing_row) {
        step_row_value(s_cursor_row, (delta > 0) ? 1 : -1);
    } else {
        s_cursor_row = (drone_row_t)SEQ_CLAMP_INT((int)s_cursor_row + (int)delta,
                                                  0, DRONE_ROW_COUNT - 1);
    }
    ui_force_redraw = true;
}

void synth_ui_drone_handle_button(void)
{
    s_editing_row = !s_editing_row;
    ui_force_redraw = true;
}

uint32_t drone_view_build_and_hash(drone_view_t *out)
{
    drone_build_view(out);
    uint32_t hash = FNV1A_OFFSET;
    hash = FNV1A_VALUE(hash, out->cursor);
    hash = FNV1A_VALUE(hash, out->editing);
    hash = FNV1A_VALUE(hash, out->patch_select);
    hash = FNV1A_VALUE(hash, out->count);
    for (uint8_t i = 0; i < out->count; i++) {
        hash = FNV1A_VALUE(hash, out->rows[i].label);
        hash = FNV1A_VALUE(hash, out->rows[i].value);
    }
    return hash;
}
