#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "display_stepedit.h"
#include "seq_core_config.h"
#include "seq_clamp.h"

#define PROB_PERCENT_PER_DETENT     5
#define VELOCITY_PERCENT_PER_DETENT 5
#define TAPER_PERCENT_PER_DETENT    5

static bool    s_opened            = false;
static uint8_t s_field             = SE_FIELD_PITCH;
static bool    s_adjusting         = false;
static uint8_t s_top_visible_field = 0;

static bool selected_track_plays_wavetable(void)
{
    uint8_t layer = ui_state.active_layer_idx;
    return layer < ui_state.num_layers &&
           ui_state.layers[layer].type == SEQ_LAYER_MELODIC &&
           sequencer_core_is_wavetable_patch(
               sequencer_core_get_melodic_track_patch(layer, ui_state.selected_track));
}

static uint8_t listed_field_count(void)
{
    return selected_track_plays_wavetable() ? SE_FIELD_COUNT : SE_FIELD_COUNT_WITHOUT_WT_FRAME;
}

static void scroll_to_selected_field(void)
{
    if (s_field < s_top_visible_field) {
        s_top_visible_field = s_field;
    } else if (s_field >= s_top_visible_field + SE_VISIBLE_ROWS) {
        s_top_visible_field = (uint8_t)(s_field - SE_VISIBLE_ROWS + 1);
    }
}

bool synth_ui_stepedit_is_active(void)
{
    return s_opened
        && ui_state.ui_mode == UI_MODE_SEQUENCER
        && !ui_state.menu_open;
}

void synth_ui_stepedit_open(void)
{
    if (ui_state.ui_mode != UI_MODE_SEQUENCER || ui_state.menu_open) {
        return;
    }
    synth_ui_ratchet_close();
    s_opened            = true;
    s_field             = SE_FIELD_PITCH;
    s_top_visible_field = 0;
    s_adjusting         = false;
    ui_force_redraw     = true;
}

void synth_ui_stepedit_close(void)
{
    s_opened        = false;
    s_adjusting     = false;
    ui_force_redraw = true;
}

static void toggle_needs_previous_step_played(void)
{
    uint8_t layer = ui_state.active_layer_idx;
    uint8_t track = ui_state.selected_track;
    uint8_t step  = ui_state.selected_step;
    sequencer_core_set_step_needs_prev_passed(layer, track, step,
                                              !sequencer_core_get_step_needs_prev_passed(layer, track, step));
}

bool synth_ui_stepedit_handle_button(void)
{
    if (!s_opened) return false;
    switch (s_field) {
        case SE_FIELD_NEEDS_PREV: toggle_needs_previous_step_played(); break;
        case SE_FIELD_RATCHET:    synth_ui_ratchet_open();             break;
        default:                  s_adjusting = !s_adjusting;          break;
    }
    ui_force_redraw = true;
    return true;
}

static void select_neighbour_field(long delta, uint8_t field_count)
{
    if (delta > 0)      s_field = (uint8_t)((s_field + 1) % field_count);
    else if (delta < 0) s_field = (uint8_t)((s_field + field_count - 1) % field_count);
    scroll_to_selected_field();
}

static void adjust_selected_field(int detents)
{
    uint8_t layer = ui_state.active_layer_idx;
    uint8_t track = ui_state.selected_track;
    uint8_t step  = ui_state.selected_step;

    switch (s_field) {
        case SE_FIELD_PITCH: {
            int semitones = (int)sequencer_core_get_step_pitch_ofs(layer, track, step) + detents;
            semitones = SEQ_CLAMP_INT(semitones, -SEQ_STEP_PITCH_OFS_MAX, SEQ_STEP_PITCH_OFS_MAX);
            sequencer_core_set_step_pitch_ofs(layer, track, step, (int8_t)semitones);
            break;
        }
        case SE_FIELD_PROB: {
            int percent = (int)sequencer_core_get_step_prob(layer, track, step)
                        + detents * PROB_PERCENT_PER_DETENT;
            sequencer_core_set_step_prob(layer, track, step, SEQ_CLAMP_U8(percent, 0, 100));
            break;
        }
        case SE_FIELD_EVERY_N_LOOPS: {
            int loops = (int)sequencer_core_get_step_every_n_loops(layer, track, step) + detents;
            sequencer_core_set_step_every_n_loops(layer, track, step,
                                                  SEQ_CLAMP_U8(loops, 1, SEQ_STEP_EVERY_N_LOOPS_MAX));
            break;
        }
        case SE_FIELD_VEL: {
            int percent = (int)sequencer_core_get_step_velocity_adj(layer, track, step)
                        + detents * VELOCITY_PERCENT_PER_DETENT;
            percent = SEQ_CLAMP_INT(percent, -SEQ_STEP_VEL_ADJ_PCT_MAX, SEQ_STEP_VEL_ADJ_PCT_MAX);
            sequencer_core_set_step_velocity_adj(layer, track, step, (int8_t)percent);
            break;
        }
        case SE_FIELD_NUDGE: {
            int ticks = (int)sequencer_core_get_step_nudge(layer, track, step) + detents;
            ticks = SEQ_CLAMP_INT(ticks, -SEQ_STEP_NUDGE_TICKS_MAX, SEQ_STEP_NUDGE_TICKS_MAX);
            sequencer_core_set_step_nudge(layer, track, step, (int8_t)ticks);
            break;
        }
        case SE_FIELD_TAPER: {
            int percent = (int)sequencer_core_get_step_ratchet_taper(layer, track, step)
                        + detents * TAPER_PERCENT_PER_DETENT;
            percent = SEQ_CLAMP_INT(percent, -SEQ_STEP_TAPER_PCT_MAX, SEQ_STEP_TAPER_PCT_MAX);
            sequencer_core_set_step_ratchet_taper(layer, track, step, (int8_t)percent);
            break;
        }
        case SE_FIELD_WT_FRAME: {
            int frame_lock = (int)sequencer_core_get_step_wt_frame(layer, track, step) + detents;
            frame_lock = SEQ_CLAMP_INT(frame_lock, SEQ_WT_FRAME_UNSET, SEQ_WT_FRAME_LAST);
            sequencer_core_set_step_wt_frame(layer, track, step, (uint8_t)frame_lock);
            break;
        }
        default:
            break;
    }
}

bool synth_ui_stepedit_handle_encoder(long delta)
{
    if (!s_opened) return false;
    uint8_t field_count = listed_field_count();
    bool selected_field_vanished = s_field >= field_count;
    if (selected_field_vanished) {
        s_field     = (uint8_t)(field_count - 1u);
        s_adjusting = false;
    }
    if (s_adjusting) adjust_selected_field((int)delta);
    else             select_neighbour_field(delta, field_count);
    ui_force_redraw = true;
    return true;
}

void stepedit_build_view(stepedit_view_t *out)
{
    uint8_t layer = ui_state.active_layer_idx;
    uint8_t track = ui_state.selected_track;
    uint8_t step  = ui_state.selected_step;

    out->layer_idx                 = layer;
    out->track_idx                 = track;
    out->step_idx                  = step;
    out->pitch_ofs                 = sequencer_core_get_step_pitch_ofs(layer, track, step);
    out->prob                      = sequencer_core_get_step_prob(layer, track, step);
    out->ratchet                   = sequencer_core_get_step_ratchet(layer, track, step);
    out->every_n_loops             = sequencer_core_get_step_every_n_loops(layer, track, step);
    out->needs_prev_played         = sequencer_core_get_step_needs_prev_passed(layer, track, step);
    out->field_cursor              = s_field;
    out->editing                   = s_adjusting;
    out->vel_adj                   = sequencer_core_get_step_velocity_adj(layer, track, step);
    out->nudge                     = sequencer_core_get_step_nudge(layer, track, step);
    out->ratchet_taper_pct_per_hit = sequencer_core_get_step_ratchet_taper(layer, track, step);
    out->first_visible_field       = s_top_visible_field;
    out->track_plays_wavetable     = selected_track_plays_wavetable();
    out->wt_frame_lock             = sequencer_core_get_step_wt_frame(layer, track, step);
}

uint32_t stepedit_view_build_and_hash(stepedit_view_t *out)
{
    stepedit_build_view(out);
    return FNV1A_VALUE(FNV1A_OFFSET, *out);
}
