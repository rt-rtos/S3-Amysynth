#include "synth_ui/ui_quick_slots.h"
#include "synth_ui/ui_mixer_quick.h"
#include "synth_ui/synth_ui_internal.h"   /* synth_ui_mixer_cursor_row, seq_state */
#include "synth_ui.h"                      /* ui_view_id_t, synth_ui_active_view */
#include "mixer.h"
#include "ctl_param.h"
#include "sequencer_core.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#include <stdio.h>

/* Quick slots over the active view: contract in ui_quick_slots.h. */

_Static_assert(MIXER_QUICK_MAX <= QUICK_SLOT_MAX, "mixer cells fit the slots");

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

/* One page cell: a label and the parameter of each axis (CTL_COUNT = none). */
typedef struct { const char *label; uint8_t p[2]; } quick_cell_t;

static const quick_cell_t s_home[QUICK_SLOT_MAX] = {
    { "EG0", { CTL_EG0_A, CTL_EG0_R } },
    { "FLT", { CTL_CUTOFF, CTL_Q } },
    { "",    { CTL_COUNT, CTL_COUNT } },
    { "",    { CTL_COUNT, CTL_COUNT } },
};

static const quick_cell_t s_filt[QUICK_SLOT_MAX] = {
    { "CUT", { CTL_CUTOFF, CTL_Q } },
    { "TYP", { CTL_FILT_TYPE, CTL_FILT_ON } },
    { "DEP", { CTL_EG_DEPTH_CUT, CTL_COUNT } },
    { "KEY", { CTL_KEY_TRACK, CTL_COUNT } },
};

static quick_page_t s_page = QUICK_PAGE_HOME;
static uint8_t      s_eg;

void quick_slots_set_page(quick_page_t page, uint8_t eg)
{
    s_page = page;
    s_eg   = eg ? 1 : 0;
}

bool quick_target(mix_src_t *out)
{
    *out = (mix_src_t){ 0 };
#if CONFIG_SYNTH_WIRELESS
    if (synth_ui_wireless_page_is_open() && live_play_is_ready()) {
        out->kind = MIX_SRC_LIVE;
        return true;
    }
#endif
    switch (synth_ui_active_view()) {
        case UI_VIEW_ARP:   out->kind = MIX_SRC_ARP;   return true;
        case UI_VIEW_DRONE: out->kind = MIX_SRC_DRONE; return true;
        case UI_VIEW_SEQ: {
            uint8_t l = seq_state.active_layer_idx;
            if (l >= sequencer_core_get_num_layers()
                || sequencer_core_get_layer_type(l) != SEQ_LAYER_MELODIC) return false;
            out->kind = MIX_SRC_TRACK;
            out->a = l;
            out->b = seq_state.selected_track;
            return true;
        }
        default:
            return false;
    }
}

void quick_target_name(mix_src_t t, char out[12])
{
    switch (t.kind) {
        case MIX_SRC_TRACK: snprintf(out, 12, "L%u T%u", t.a + 1u, t.b + 1u); break;
        case MIX_SRC_ARP:   snprintf(out, 12, "ARP");   break;
        case MIX_SRC_DRONE: snprintf(out, 12, "DRONE"); break;
        case MIX_SRC_LIVE:  snprintf(out, 12, "MIDI");  break;
        default:            out[0] = '\0';              break;
    }
}

/* The mixer cursor row when the mixer is the active view. */
static bool mixer_row(mix_src_t *src, char name[12])
{
    return synth_ui_active_view() == UI_VIEW_MIXER && synth_ui_mixer_cursor_row(src, name);
}

static bool mixer_slot(uint8_t slot, uint8_t axis, mix_src_t *src)
{
    char name[12];
    return axis == 0 && slot < MIXER_QUICK_MAX && mixer_row(src, name)
        && mixer_quick_has(*src, slot);
}

/* The page cell's parameter on a view with a target. */
static bool page_slot(uint8_t slot, uint8_t axis, mix_src_t *t, ctl_param_id_t *p, bool *fine)
{
    if (slot >= QUICK_SLOT_MAX || axis > 1) return false;
    if (synth_ui_active_view() == UI_VIEW_MIXER || !quick_target(t)) return false;
    *fine = false;
    switch (s_page) {
        case QUICK_PAGE_EG:
            *p = (ctl_param_id_t)((s_eg ? CTL_EG1_A : CTL_EG0_A) + slot);
            *fine = (axis == 1);
            break;
        case QUICK_PAGE_FILT:
            *p = (ctl_param_id_t)s_filt[slot].p[axis];
            break;
        default:
            *p = (ctl_param_id_t)s_home[slot].p[axis];
            break;
    }
    return *p < CTL_COUNT && ctl_param_has(*t, *p);
}

const char *quick_slots_view_name(void)
{
    mix_src_t t;
    if (synth_ui_active_view() != UI_VIEW_MIXER && quick_target(&t)) {
        if (s_page == QUICK_PAGE_EG)   return s_eg ? "EG1" : "EG0";
        if (s_page == QUICK_PAGE_FILT) return "FILT";
        if (t.kind == MIX_SRC_LIVE)    return "LIVE";
    }
    ui_view_id_t v = synth_ui_active_view();
    const char *name = (v < UI_VIEW_COUNT) ? s_view_names[v] : NULL;
    return name ? name : "";
}

void quick_slots_target(char out[12])
{
    mix_src_t src;
    if (mixer_row(&src, out)) return;
    if (synth_ui_active_view() != UI_VIEW_MIXER && quick_target(&src)) quick_target_name(src, out);
    else out[0] = '\0';
}

uint8_t quick_slots_count(void)
{
    mix_src_t src;
    char name[12];
    if (mixer_row(&src, name)) return MIXER_QUICK_MAX;
    if (synth_ui_active_view() != UI_VIEW_MIXER && quick_target(&src)) return QUICK_SLOT_MAX;
    return 0;
}

bool quick_slot_has(uint8_t slot, uint8_t axis)
{
    mix_src_t src;
    ctl_param_id_t p;
    bool fine;
    return mixer_slot(slot, axis, &src) || page_slot(slot, axis, &src, &p, &fine);
}

const char *quick_slot_label(uint8_t slot, uint8_t axis)
{
    mix_src_t src;
    ctl_param_id_t p;
    bool fine;
    if (mixer_slot(slot, axis, &src)) return mixer_quick_label(src, slot);
    if (!page_slot(slot, axis, &src, &p, &fine)) return "";
    switch (s_page) {
        case QUICK_PAGE_EG:   return ctl_param_label(p);
        case QUICK_PAGE_FILT: return s_filt[slot].label;
        default:              return s_home[slot].label;
    }
}

void quick_slot_text(uint8_t slot, uint8_t axis, char out[5])
{
    mix_src_t src;
    ctl_param_id_t p;
    bool fine;
    if (mixer_slot(slot, axis, &src)) mixer_quick_text(src, slot, out);
    else if (page_slot(slot, axis, &src, &p, &fine)) ctl_param_text(src, p, out);
    else out[0] = '\0';
}

void quick_slot_step(uint8_t slot, uint8_t axis, int detents)
{
    mix_src_t src;
    ctl_param_id_t p;
    bool fine;
    if (mixer_slot(slot, axis, &src)) mixer_quick_step(src, slot, detents);
    else if (page_slot(slot, axis, &src, &p, &fine)) ctl_param_step(src, p, detents, fine);
}
