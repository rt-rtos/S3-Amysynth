#include "synth_ui/ui_quick_slots.h"
#include "synth_ui/ui_mixer_quick.h"
#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "mixer.h"
#include "ctl_param.h"
#include "sequencer_core.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#include <stdio.h>

_Static_assert(MIXER_QUICK_SLOT_COUNT <= QUICK_SLOT_COUNT, "mixer quick cells fit the slots");
_Static_assert(QUICK_TARGET_NAME_SIZE >= MIXER_ROW_NAME_SIZE, "synth_ui_mixer_cursor_row() fits the target name");

static const char *const s_view_names[] = {
    [UI_VIEW_FILTER]    = "FILT",
    [UI_VIEW_LFO]       = "LFO",
    [UI_VIEW_DIST]      = "DIST",
    [UI_VIEW_RATCHET]   = "RTCH",
    [UI_VIEW_STEPEDIT]  = "STEP",
    [UI_VIEW_DROP_SEG]  = "DSEG",
    [UI_VIEW_ADSR]      = "ADSR",
    [UI_VIEW_DUCK]      = "DUCK",
    [UI_VIEW_MENU]      = "MENU",
    [UI_VIEW_ARP]       = "ARP",
    [UI_VIEW_DROP]      = "DROP",
    [UI_VIEW_DRONE]     = "DRON",
    [UI_VIEW_PROG]      = "PROG",
    [UI_VIEW_FM]        = "FM",
    [UI_VIEW_DEV]       = "DEV",
    [UI_VIEW_WT]        = "WT",
    [UI_VIEW_MIXER]     = "MIX",
    [UI_VIEW_SEQ]       = "SEQ",
};
_Static_assert(sizeof(s_view_names) / sizeof(s_view_names[0]) == UI_VIEW_COUNT,
               "one name per ui_view_id_t");

#define NO_PARAM CTL_COUNT

typedef struct {
    const char    *label;
    ctl_param_id_t param_on_axis[QUICK_AXIS_COUNT];
} page_cell_t;

static const page_cell_t s_home_page[QUICK_SLOT_COUNT] = {
    { "EG0", { CTL_EG0_ATTACK, CTL_EG0_RELEASE } },
    { "FLT", { CTL_CUTOFF,     CTL_Q } },
    { "",    { NO_PARAM,       NO_PARAM } },
    { "",    { NO_PARAM,       NO_PARAM } },
};

static const page_cell_t s_filter_page[QUICK_SLOT_COUNT] = {
    { "CUT", { CTL_CUTOFF,                  CTL_Q } },
    { "TYP", { CTL_FILTER_TYPE_ORDER_INDEX, CTL_FILTER_ON } },
    { "DEP", { CTL_EG1_CUTOFF_DEPTH,        NO_PARAM } },
    { "KEY", { CTL_KEY_TRACK,               NO_PARAM } },
};

_Static_assert(CTL_EG0_RELEASE - CTL_EG0_ATTACK + 1 == QUICK_SLOT_COUNT, "one slot per envelope stage");

static quick_page_t s_page = QUICK_PAGE_HOME;
static bool         s_eg_page_shows_eg1;

void quick_slots_set_page(quick_page_t page, bool show_eg1)
{
    s_page = page;
    s_eg_page_shows_eg1 = show_eg1;
}

static bool select_grid_track(mix_src_t *target)
{
    uint8_t layer = ui_state.active_layer_idx;
    if (layer >= sequencer_core_get_num_layers()
        || sequencer_core_get_layer_type(layer) != SEQ_LAYER_MELODIC) return false;
    target->kind = MIX_SRC_TRACK;
    target->layer = layer;
    target->track = ui_state.selected_track;
    return true;
}

bool quick_view_target(mix_src_t *target)
{
    *target = (mix_src_t){ 0 };
#if CONFIG_SYNTH_WIRELESS
    if (synth_ui_wireless_page_is_open() && live_play_is_ready()) {
        target->kind = MIX_SRC_LIVE;
        return true;
    }
#endif
    switch (synth_ui_active_view()) {
        case UI_VIEW_ARP:   target->kind = MIX_SRC_ARP;   return true;
        case UI_VIEW_DRONE: target->kind = MIX_SRC_DRONE; return true;
        case UI_VIEW_SEQ:   return select_grid_track(target);
        default:            return false;
    }
}

static void write_target_name(mix_src_t target, char name[QUICK_TARGET_NAME_SIZE])
{
    switch (target.kind) {
        case MIX_SRC_TRACK:
            snprintf(name, QUICK_TARGET_NAME_SIZE, "L%u T%u", target.layer + 1u, target.track + 1u);
            break;
        case MIX_SRC_ARP:   snprintf(name, QUICK_TARGET_NAME_SIZE, "ARP");   break;
        case MIX_SRC_DRONE: snprintf(name, QUICK_TARGET_NAME_SIZE, "DRONE"); break;
        case MIX_SRC_LIVE:  snprintf(name, QUICK_TARGET_NAME_SIZE, "MIDI");  break;
        default:            name[0] = '\0'; break;
    }
}

static bool mixer_cursor_row(mix_src_t *row, char name[QUICK_TARGET_NAME_SIZE])
{
    return synth_ui_active_view() == UI_VIEW_MIXER && synth_ui_mixer_cursor_row(row, name);
}

static bool find_mixer_cell(uint8_t slot, uint8_t axis, mix_src_t *row)
{
    char unused_name[QUICK_TARGET_NAME_SIZE];
    return axis == QUICK_AXIS_ENCODER_A && slot < MIXER_QUICK_SLOT_COUNT
        && mixer_cursor_row(row, unused_name) && mixer_quick_has(*row, slot);
}

bool quick_slots_encoder_b_is_fine_step(void)
{
    return s_page == QUICK_PAGE_EG;
}

static ctl_param_id_t eg_page_param(uint8_t slot)
{
    return (ctl_param_id_t)((s_eg_page_shows_eg1 ? CTL_EG1_ATTACK : CTL_EG0_ATTACK) + slot);
}

static ctl_param_id_t page_param(uint8_t slot, uint8_t axis)
{
    if (quick_slots_encoder_b_is_fine_step()) return eg_page_param(slot);
    const page_cell_t *page = (s_page == QUICK_PAGE_FILT) ? s_filter_page : s_home_page;
    return page[slot].param_on_axis[axis];
}

static bool find_page_param(uint8_t slot, uint8_t axis, mix_src_t *target, ctl_param_id_t *param)
{
    if (slot >= QUICK_SLOT_COUNT || axis >= QUICK_AXIS_COUNT) return false;
    if (!quick_view_target(target)) return false;
    *param = page_param(slot, axis);
    return *param != NO_PARAM && ctl_param_has(*target, *param);
}

const char *quick_slots_view_name(void)
{
    mix_src_t target;
    if (quick_view_target(&target)) {
        if (s_page == QUICK_PAGE_EG)     return s_eg_page_shows_eg1 ? "EG1" : "EG0";
        if (s_page == QUICK_PAGE_FILT)   return "FILT";
        if (target.kind == MIX_SRC_LIVE) return "LIVE";
    }
    ui_view_id_t view = synth_ui_active_view();
    const char *name = (view < UI_VIEW_COUNT) ? s_view_names[view] : NULL;
    return name ? name : "";
}

void quick_slots_target_name(char name[QUICK_TARGET_NAME_SIZE])
{
    mix_src_t src;
    if (mixer_cursor_row(&src, name)) return;
    if (quick_view_target(&src)) write_target_name(src, name);
    else                         name[0] = '\0';
}

uint8_t quick_slots_count(void)
{
    mix_src_t src;
    char unused_name[QUICK_TARGET_NAME_SIZE];
    if (mixer_cursor_row(&src, unused_name)) return MIXER_QUICK_SLOT_COUNT;
    if (quick_view_target(&src))             return QUICK_SLOT_COUNT;
    return 0;
}

bool quick_slot_has(uint8_t slot, uint8_t axis)
{
    mix_src_t src;
    ctl_param_id_t param;
    return find_mixer_cell(slot, axis, &src) || find_page_param(slot, axis, &src, &param);
}

const char *quick_slot_label(uint8_t slot, uint8_t axis)
{
    mix_src_t src;
    ctl_param_id_t param;
    if (find_mixer_cell(slot, axis, &src)) return mixer_quick_label(src, slot);
    if (!find_page_param(slot, axis, &src, &param)) return "";
    switch (s_page) {
        case QUICK_PAGE_EG:   return ctl_param_label(param);
        case QUICK_PAGE_FILT: return s_filter_page[slot].label;
        default:              return s_home_page[slot].label;
    }
}

void quick_slot_text(uint8_t slot, uint8_t axis, char text[CTL_PARAM_TEXT_SIZE])
{
    mix_src_t src;
    ctl_param_id_t param;
    if (find_mixer_cell(slot, axis, &src))              mixer_quick_text(src, slot, text);
    else if (find_page_param(slot, axis, &src, &param)) ctl_param_text(src, param, text);
    else                                                text[0] = '\0';
}

void quick_slot_step(uint8_t slot, uint8_t axis, int detents)
{
    mix_src_t src;
    ctl_param_id_t param;
    if (find_mixer_cell(slot, axis, &src)) {
        mixer_quick_step(src, slot, detents);
    } else if (find_page_param(slot, axis, &src, &param)) {
        bool fine = (axis == QUICK_AXIS_ENCODER_B && quick_slots_encoder_b_is_fine_step());
        ctl_param_step(src, param, detents, fine);
    }
}
