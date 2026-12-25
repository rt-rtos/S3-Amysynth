#include "synth_ui_hint.h"
#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include <stdio.h>

static const char *fixed_or_dynamic(const char *fixed_label, const char *(*dynamic_label)(void))
{
    return fixed_label ? fixed_label : dynamic_label();
}

const char *synth_ui_hint_text(void)
{
    static char text[32];
    const ui_view_desc_t *view = &ui_view_table[synth_ui_active_view()];
    const char *shoulder_label = view->shoulder_label_fn ? view->shoulder_label_fn() : NULL;
    snprintf(text, sizeof(text), "1:%s 2:%s 3:%s%s%s",
             fixed_or_dynamic(view->button1_label, view->button1_label_fn),
             fixed_or_dynamic(view->button2_label, view->button2_label_fn),
             fixed_or_dynamic(view->button3_label, view->button3_label_fn),
             shoulder_label ? " LB:" : "", shoulder_label ? shoulder_label : "");
    return text;
}

bool synth_ui_hint_visible(void)
{
    const ui_view_id_t view = synth_ui_active_view();
    const bool view_draws_over_hint_rows = view == UI_VIEW_PROG || view == UI_VIEW_DROP;
    return !view_draws_over_hint_rows;
}
