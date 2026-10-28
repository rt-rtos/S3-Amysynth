#include "synth_ui/ui_quick_slots.h"
#include "synth_ui/ui_mixer_quick.h"
#include "synth_ui/synth_ui_internal.h"   /* synth_ui_mixer_cursor_row */
#include "synth_ui.h"                      /* ui_view_id_t, synth_ui_active_view */
#include "mixer.h"

/* Quick slots over the active view: contract in ui_quick_slots.h. */

_Static_assert(MIXER_QUICK_MAX <= QUICK_SLOT_MAX, "mixer cells fit the slots");

static const char *const s_view_names[] = {
    [UI_VIEW_FILTER]    = "FILT",
    [UI_VIEW_LFO]       = "LFO",
    [UI_VIEW_DIST]      = "DIST",
    [UI_VIEW_STEPEDIT]  = "STEP",
    [UI_VIEW_DROP_SEG]  = "DSEG",
    [UI_VIEW_ADSR]      = "ADSR",
    [UI_VIEW_DUCK]      = "DUCK",
    [UI_VIEW_MENU]      = "MENU",
    [UI_VIEW_ARP]       = "ARP",
    [UI_VIEW_DROP]      = "DROP",
    [UI_VIEW_DRONE]     = "DRON",
    [UI_VIEW_DRONE_STD] = "DRNS",
    [UI_VIEW_PROG]      = "PROG",
    [UI_VIEW_FM]        = "FM",
    [UI_VIEW_DEV]       = "DEV",
    [UI_VIEW_WT]        = "WT",
    [UI_VIEW_MIXER]     = "MIX",
    [UI_VIEW_SEQ]       = "SEQ",
};
_Static_assert(sizeof(s_view_names) / sizeof(s_view_names[0]) == UI_VIEW_COUNT,
               "one name per ui_view_id_t");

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

const char *quick_slots_view_name(void)
{
    ui_view_id_t v = synth_ui_active_view();
    const char *name = (v < UI_VIEW_COUNT) ? s_view_names[v] : NULL;
    return name ? name : "";
}

void quick_slots_target(char out[12])
{
    mix_src_t src;
    if (!mixer_row(&src, out)) out[0] = '\0';
}

uint8_t quick_slots_count(void)
{
    mix_src_t src;
    char name[12];
    return mixer_row(&src, name) ? MIXER_QUICK_MAX : 0;
}

bool quick_slot_has(uint8_t slot, uint8_t axis)
{
    mix_src_t src;
    return mixer_slot(slot, axis, &src);
}

const char *quick_slot_label(uint8_t slot, uint8_t axis)
{
    mix_src_t src;
    return mixer_slot(slot, axis, &src) ? mixer_quick_label(src, slot) : "";
}

void quick_slot_text(uint8_t slot, uint8_t axis, char out[5])
{
    mix_src_t src;
    if (mixer_slot(slot, axis, &src)) mixer_quick_text(src, slot, out);
    else out[0] = '\0';
}

void quick_slot_step(uint8_t slot, uint8_t axis, int detents)
{
    mix_src_t src;
    if (mixer_slot(slot, axis, &src)) mixer_quick_step(src, slot, detents);
}
