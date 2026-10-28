#include "ui_ext_scheme.h"
#include "synth_ui/ui_quick_slots.h"
#include "synth_ui.h"                      /* ui_view_id_t, synth_ui_active_view */
#include <stdio.h>
#include <string.h>

/* External control mapping: contract and the mapping itself in
 * ui_ext_scheme.h. */

#define SCHEME_AXES 2

_Static_assert(QUICK_SLOT_MAX <= EXT_SLOT_MAX, "quick slots fit the CTX frame");

static int8_t       s_selected       = -1;
static ui_view_id_t s_view_at_select = UI_VIEW_COUNT;

/* A selection lapses when the view changes or its slot goes away. */
static void lapse_selection(void)
{
    if (s_selected >= 0 && (synth_ui_active_view() != s_view_at_select
                            || !quick_slot_has((uint8_t)s_selected, 0)))
        s_selected = -1;
}

void ui_ext_scheme_input(const ext_input_t *in)
{
    lapse_selection();
    int sum[SCHEME_AXES] = { 0, 0 };
    uint8_t count = (in->count > EXT_INPUT_MAX) ? EXT_INPUT_MAX : in->count;
    for (uint8_t i = 0; i < count; i++) {
        const ext_input_item_t *it = &in->items[i];
        if (it->kind == EXT_IN_BTN) {
            /* Down edges of buttons 0..QUICK_SLOT_MAX-1 select a slot. */
            if (it->value == 0 || it->index >= QUICK_SLOT_MAX) continue;
            if (!quick_slot_has(it->index, 0)) continue;
            s_selected = (s_selected == (int8_t)it->index) ? -1 : (int8_t)it->index;
            s_view_at_select = synth_ui_active_view();
        } else if (it->kind == EXT_IN_ENC && it->index < SCHEME_AXES) {
            sum[it->index] += it->value;
        }
    }
    if (s_selected < 0) return;
    for (uint8_t axis = 0; axis < SCHEME_AXES; axis++) {
        if (sum[axis] != 0 && quick_slot_has((uint8_t)s_selected, axis))
            quick_slot_step((uint8_t)s_selected, axis, sum[axis]);
    }
}

void ui_ext_scheme_reset(void)
{
    s_selected = -1;
    s_view_at_select = UI_VIEW_COUNT;
}

void ui_ext_scheme_ctx(ext_ctx_t *out)
{
    memset(out, 0, sizeof(*out));
    lapse_selection();

    snprintf(out->view, sizeof(out->view), "%s", quick_slots_view_name());
    quick_slots_target(out->target);
    uint8_t n = quick_slots_count();
    out->n_slots  = (n > EXT_SLOT_MAX) ? EXT_SLOT_MAX : n;
    out->selected = s_selected;
    for (uint8_t s = 0; s < out->n_slots; s++) {
        ext_ctx_slot_t *sl = &out->slots[s];
        if (quick_slot_has(s, 0)) {
            sl->flags |= EXT_SLOT_HAS;
            snprintf(sl->label, sizeof(sl->label), "%s", quick_slot_label(s, 0));
            quick_slot_text(s, 0, sl->text);
        }
        if (quick_slot_has(s, 1)) {
            sl->flags |= EXT_SLOT_HAS2;
            quick_slot_text(s, 1, sl->text2);
        }
    }
}
