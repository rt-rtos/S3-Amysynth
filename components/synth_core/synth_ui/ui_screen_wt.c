#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "custompatches/wt_builder.h"
#include "seq_clamp.h"
#include <stdio.h>
#include <string.h>

#define WT_TAB_COUNT  (WT_KEYFRAME_COUNT + 1)

_Static_assert(WT_VIEW_POINTS == WT_PREVIEW_POINTS, "display_wt.h preview width");
_Static_assert(WT_VIEW_KEYFRAMES == WT_KEYFRAME_COUNT, "display_wt.h keyframe count");
_Static_assert(WT_VIEW_FRAMES == WT_FRAMES, "display_wt.h frame count");
_Static_assert(WT_VIEW_MID_FRAME == WT_MID_FRAME, "display_wt.h middle keyframe");
_Static_assert(SEQ_WT_FRAME_LAST - SEQ_WT_FRAME_FIRST + 1u == WT_FRAMES, "one frame setting per wavetable frame");
_Static_assert(WT_VIEW_HARMONICS == WT_HARMONICS_MAX, "display_wt.h harmonic count");
_Static_assert(WT_VIEW_TAB_SCAN == WT_KEYFRAME_COUNT, "the scan tab follows the keyframe tabs");
_Static_assert((int)WT_CUR_PEAK - (int)WT_CUR_SHAPE == (int)WT_FIELD_PEAK - (int)WT_FIELD_SHAPE &&
               (int)WT_CUR_HARMONICS - (int)WT_CUR_SHAPE == (int)WT_FIELD_HARMONIC_LIMIT - (int)WT_FIELD_SHAPE,
               "cursor stops follow wt_field_t order");

static uint8_t s_wt_focused_tab = WT_KEYFRAME_A;
static uint8_t s_wt_cursor      = WT_CUR_SHAPE;
static bool    s_wt_editing     = false;

static uint8_t s_wt_scan_frame          = 0;
static bool    s_wt_scan_shows_spectrum = false;

static struct {
    bool     valid;
    uint32_t generation;
    uint8_t  frame;
    uint8_t  count;
    uint8_t  half_db_below_full[WT_VIEW_HARMONICS];
} s_wt_spectrum_cache;

bool synth_ui_wt_is_active(void)
{
    return ui_state.ui_mode == UI_MODE_WT && !ui_state.menu_open;
}

bool synth_ui_wt_cursor_on_harmonics(void)
{
    return s_wt_cursor == WT_CUR_HARMONICS;
}

uint8_t synth_ui_wt_focused_tab(void)
{
    return s_wt_focused_tab;
}

static wt_field_t wt_field_under_cursor(void)
{
    return (wt_field_t)(WT_FIELD_SHAPE + (s_wt_cursor - WT_CUR_SHAPE));
}

static const uint8_t *wt_cached_spectrum(uint8_t frame, uint8_t count, uint32_t generation)
{
    if (!s_wt_spectrum_cache.valid || s_wt_spectrum_cache.generation != generation ||
        s_wt_spectrum_cache.frame != frame || s_wt_spectrum_cache.count != count) {
        wt_builder_frame_harmonics(frame, count, s_wt_spectrum_cache.half_db_below_full);
        s_wt_spectrum_cache.generation = generation;
        s_wt_spectrum_cache.frame = frame;
        s_wt_spectrum_cache.count = count;
        s_wt_spectrum_cache.valid = true;
    }
    return s_wt_spectrum_cache.half_db_below_full;
}

static void wt_format_harmonics_cell(wt_view_t *out, uint8_t harmonic_limit_index)
{
    char highest_note[4];
    ui_note_name(wt_synth_highest_unaliased_note(harmonic_limit_index), highest_note);
    snprintf(out->cells[WT_CUR_HARMONICS], WT_CELL_LEN, "%u %s",
             (unsigned)wt_synth_harmonic_count(harmonic_limit_index), highest_note);
}

static void wt_fill_scan_tab(wt_view_t *out, uint8_t harmonic_limit_index)
{
    out->frame = s_wt_scan_frame;
    snprintf(out->frame_txt, sizeof(out->frame_txt), "%u", (unsigned)s_wt_scan_frame);
    if (!s_wt_scan_shows_spectrum) {
        wt_builder_frame_preview(s_wt_scan_frame, out->wave[WT_VIEW_SCAN_WAVE]);
        return;
    }
    const uint8_t count = wt_synth_harmonic_count(harmonic_limit_index);
    out->spectrum       = true;
    out->harmonic_count = count;
    memcpy(out->harmonic_half_db_down, wt_cached_spectrum(s_wt_scan_frame, count, out->table_generation), count);
}

static void wt_fill_keyframe_tab(wt_view_t *out, const wt_params_t *p, uint8_t keyframe)
{
    const uint8_t sync_tenths = p->sync_ratio_tenths[keyframe], peak = p->peak_harmonic[keyframe];
    snprintf(out->cells[WT_CUR_SHAPE], WT_CELL_LEN, "%u", (unsigned)p->shape[keyframe]);
    snprintf(out->cells[WT_CUR_WIDTH], WT_CELL_LEN, "%u", (unsigned)p->width_pct[keyframe]);
    snprintf(out->cells[WT_CUR_BRIGHT], WT_CELL_LEN, "%u", (unsigned)p->bright[keyframe]);
    snprintf(out->cells[WT_CUR_SYNC], WT_CELL_LEN, "%u.%u",
             (unsigned)(sync_tenths / 10u), (unsigned)(sync_tenths % 10u));
    if (peak == WT_PEAK_OFF) snprintf(out->cells[WT_CUR_PEAK], WT_CELL_LEN, "off");
    else                     snprintf(out->cells[WT_CUR_PEAK], WT_CELL_LEN, "%u", (unsigned)peak);

    wt_keyframe_previews_t previews;
    wt_builder_keyframe_previews(&previews);
    memcpy(out->wave, previews.wave, sizeof(out->wave));
}

void wt_build_view(wt_view_t *out)
{
    wt_params_t p;
    memset(out, 0, sizeof(*out));
    wt_builder_get_params(&p);

    out->cursor           = s_wt_cursor;
    out->editing          = s_wt_editing;
    out->tab              = s_wt_focused_tab;
    out->table_generation = wt_builder_generation();
    wt_format_harmonics_cell(out, p.harmonic_limit_index);

    if (s_wt_focused_tab == WT_VIEW_TAB_SCAN) wt_fill_scan_tab(out, p.harmonic_limit_index);
    else                                      wt_fill_keyframe_tab(out, &p, s_wt_focused_tab);
}

uint32_t wt_view_build_and_hash(wt_view_t *out)
{
    wt_build_view(out);
    return FNV1A_VALUE(FNV1A_OFFSET, *out);
}

static int wt_step_peak(uint8_t peak, int delta)
{
    const int just_below_range = WT_PEAK_HARMONIC_MIN - 1;
    const int stepped = (peak == WT_PEAK_OFF ? just_below_range : (int)peak) + delta;
    if (stepped < WT_PEAK_HARMONIC_MIN) return WT_PEAK_OFF;
    return SEQ_CLAMP_INT(stepped, WT_PEAK_HARMONIC_MIN, WT_PEAK_HARMONIC_MAX);
}

static void wt_edit_field_under_cursor(int delta)
{
    wt_params_t p;
    wt_builder_get_params(&p);
    const uint8_t k = s_wt_focused_tab;
    const wt_field_t field = wt_field_under_cursor();
    int value;
    switch (field) {
        case WT_FIELD_SHAPE:
            value = SEQ_CLAMP_INT((int)p.shape[k] + delta, WT_SHAPE_SAW, WT_SHAPE_SQUARE);
            break;
        case WT_FIELD_WIDTH:
            value = SEQ_CLAMP_INT((int)p.width_pct[k] + delta, WT_WIDTH_PCT_MIN, WT_WIDTH_PCT_MAX);
            break;
        case WT_FIELD_BRIGHT:
            value = SEQ_CLAMP_INT((int)p.bright[k] + delta, 0, WT_BRIGHT_MAX);
            break;
        case WT_FIELD_SYNC:
            value = SEQ_CLAMP_INT((int)p.sync_ratio_tenths[k] + delta, WT_SYNC_TENTHS_MIN, WT_SYNC_TENTHS_MAX);
            break;
        case WT_FIELD_PEAK:
            value = wt_step_peak(p.peak_harmonic[k], delta);
            break;
        case WT_FIELD_HARMONIC_LIMIT:
            value = SEQ_CLAMP_INT((int)p.harmonic_limit_index - delta,
                                  WT_HARMONIC_LIMIT_MOST, WT_HARMONIC_LIMIT_FEWEST);
            break;
        default:
            return;
    }
    wt_builder_set_field(field, k, (uint8_t)value);
}

bool synth_ui_wt_handle_encoder(int delta)
{
    if (!synth_ui_wt_is_active()) return false;
    if (delta == 0) return true;
    if (s_wt_focused_tab == WT_VIEW_TAB_SCAN) {
        s_wt_scan_frame = (uint8_t)SEQ_CLAMP_INT((int)s_wt_scan_frame + delta, 0, (int)WT_FRAMES - 1);
    } else if (s_wt_editing) {
        wt_edit_field_under_cursor(delta);
    } else {
        s_wt_cursor = (uint8_t)SEQ_CLAMP_INT((int)s_wt_cursor + delta, 0, (int)WT_CUR_COUNT - 1);
    }
    ui_force_redraw = true;
    return true;
}

bool synth_ui_wt_handle_button(void)
{
    if (!synth_ui_wt_is_active()) return false;
    if (s_wt_focused_tab == WT_VIEW_TAB_SCAN) s_wt_scan_shows_spectrum = !s_wt_scan_shows_spectrum;
    else                                      s_wt_editing = !s_wt_editing;
    ui_force_redraw = true;
    return true;
}

bool synth_ui_wt_next_tab(void)
{
    if (!synth_ui_wt_is_active()) return false;
    s_wt_focused_tab = (uint8_t)((s_wt_focused_tab + 1u) % WT_TAB_COUNT);
    ui_force_redraw = true;
    return true;
}

bool synth_ui_wt_copy_to_next_keyframe(void)
{
    if (!synth_ui_wt_is_active()) return false;
    if (s_wt_cursor == WT_CUR_HARMONICS || s_wt_focused_tab == WT_VIEW_TAB_SCAN) return true;
    wt_builder_copy_to_next_keyframe(s_wt_focused_tab);
    ui_force_redraw = true;
    return true;
}

bool synth_ui_wt_reset_or_blend_keyframe(void)
{
    if (!synth_ui_wt_is_active()) return false;
    if (s_wt_focused_tab == WT_VIEW_TAB_SCAN) return true;
    if (s_wt_cursor == WT_CUR_HARMONICS) {
        wt_params_t defaults;
        wt_params_default(&defaults);
        wt_builder_set_field(WT_FIELD_HARMONIC_LIMIT, WT_KEYFRAME_A, defaults.harmonic_limit_index);
    } else if (s_wt_focused_tab == WT_KEYFRAME_MID) {
        wt_builder_blend_mid();
    } else {
        wt_builder_reset_keyframe(s_wt_focused_tab);
    }
    ui_force_redraw = true;
    return true;
}
