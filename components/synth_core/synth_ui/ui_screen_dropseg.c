#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "drop_core.h"
#include "display_dropseg.h"
#include "seq_core_config.h"
#include "seq_clamp.h"

#define VELOCITY_PERCENT_PER_DETENT 5

static bool    s_opened      = false;
static uint8_t s_segment_col = 0;
static uint8_t s_segment_row = 0;
static uint8_t s_field       = DS_FIELD_PITCH;
static bool    s_adjusting   = false;

static bool get_segment(drop_seg_t *out)
{
    return drop_get_seg_at(s_segment_col, s_segment_row, out);
}

bool synth_ui_dropseg_is_active(void)
{
    if (!s_opened) return false;
    bool visible = ui_state.ui_mode == UI_MODE_DROP && !ui_state.menu_open &&
                   drop_find_seg(s_segment_col, s_segment_row) >= 0;
    if (!visible) {
        s_opened    = false;
        s_adjusting = false;
    }
    return visible;
}

void synth_ui_dropseg_open(void)
{
    uint8_t col, row;
    if (!synth_ui_drop_cursor_cell(&col, &row) || drop_find_seg(col, row) < 0) {
        return;
    }
    s_opened        = true;
    s_segment_col   = col;
    s_segment_row   = row;
    s_field         = DS_FIELD_PITCH;
    s_adjusting     = false;
    ui_force_redraw = true;
}

void synth_ui_dropseg_close(void)
{
    s_opened        = false;
    s_adjusting     = false;
    ui_force_redraw = true;
}

bool synth_ui_dropseg_handle_button(void)
{
    if (!s_opened) return false;
    s_adjusting = !s_adjusting;
    ui_force_redraw = true;
    return true;
}

static void select_neighbour_field(long delta)
{
    if (delta > 0)      s_field = (uint8_t)((s_field + 1u) % DS_FIELD_COUNT);
    else if (delta < 0) s_field = (uint8_t)((s_field + DS_FIELD_COUNT - 1u) % DS_FIELD_COUNT);
}

static void adjust_selected_field(drop_seg_t *seg, int detents)
{
    if (s_field == DS_FIELD_PITCH) {
        int semitones = (int)seg->pitch_ofs + detents;
        seg->pitch_ofs = (int8_t)SEQ_CLAMP_INT(semitones, -SEQ_STEP_PITCH_OFS_MAX,
                                               SEQ_STEP_PITCH_OFS_MAX);
    } else {
        int percent = (int)seg->vel_adj_pct + detents * VELOCITY_PERCENT_PER_DETENT;
        seg->vel_adj_pct = (int8_t)SEQ_CLAMP_INT(percent, -SEQ_STEP_VEL_ADJ_PCT_MAX, SEQ_STEP_VEL_ADJ_PCT_MAX);
    }
}

bool synth_ui_dropseg_handle_encoder(long delta)
{
    if (!s_opened) return false;
    if (s_adjusting) {
        drop_seg_t seg;
        if (!get_segment(&seg)) {
            synth_ui_dropseg_close();
            return true;
        }
        adjust_selected_field(&seg, (int)delta);
        (void)drop_set_seg(&seg);
    } else {
        select_neighbour_field(delta);
    }
    ui_force_redraw = true;
    return true;
}

void dropseg_build_view(dropseg_view_t *out)
{
    drop_seg_t seg = { 0 };
    (void)get_segment(&seg);

    out->col       = s_segment_col;
    out->row       = s_segment_row;
    out->field     = s_field;
    out->editing   = s_adjusting ? 1u : 0u;
    out->pitch_ofs = seg.pitch_ofs;
    out->vel_adj   = seg.vel_adj_pct;
}

uint32_t dropseg_view_build_and_hash(dropseg_view_t *out)
{
    dropseg_build_view(out);
    return FNV1A_VALUE(FNV1A_OFFSET, *out);
}
