#include "ui_ext_scheme.h"
#include "synth_ui/ui_quick_slots.h"
#include "synth_ui.h"                      /* ui_view_id_t, synth_ui_active_view */
#include "ctl_param.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"                 /* xTaskGetTickCount */
#include <stdio.h>
#include <string.h>

/* External control mapping: contract and the mapping itself in
 * ui_ext_scheme.h. */

#define SCHEME_AXES 2
#define BTN_A_PUSH  4
#define BTN_B_PUSH  5
#define CANCEL_MS   600u

_Static_assert(QUICK_SLOT_MAX <= EXT_SLOT_MAX, "quick slots fit the CTX frame");

/* Mixer view selection. */
static int8_t       s_selected       = -1;
static ui_view_id_t s_view_at_select = UI_VIEW_COUNT;

/* Pages on views with a target. */
static quick_page_t   s_page = QUICK_PAGE_HOME;
static uint8_t        s_eg;
static mix_src_t      s_target;
static ctl_snapshot_t s_snapshot;
static int8_t         s_latched = -1;
static int8_t         s_held    = -1;
static bool           s_held_turned;
static uint32_t       s_b_push_down_ms;   /* 0 while up */

static uint32_t now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

/* A selection lapses when the view changes or its slot goes away. */
static void lapse_selection(void)
{
    if (s_selected >= 0 && (synth_ui_active_view() != s_view_at_select
                            || !quick_slot_has((uint8_t)s_selected, 0)))
        s_selected = -1;
}

static void enter_page(quick_page_t page, mix_src_t t)
{
    s_target = t;
    ctl_param_snapshot(t, &s_snapshot);
    s_latched = -1;
    s_eg = 0;
    s_b_push_down_ms = 0;
    s_page = page;
    quick_slots_set_page(page, s_eg);
}

static void leave_page(bool restore)
{
    if (restore) ctl_param_restore(s_target, &s_snapshot);
    s_page = QUICK_PAGE_HOME;
    s_latched = -1;
    s_b_push_down_ms = 0;
    quick_slots_set_page(QUICK_PAGE_HOME, 0);
}

/* B push held past CANCEL_MS restores and leaves; a changed or lost target
 * leaves without restore. */
static void page_check(void)
{
    if (s_page == QUICK_PAGE_HOME) return;
    if (s_b_push_down_ms != 0 && now_ms() - s_b_push_down_ms >= CANCEL_MS) {
        leave_page(true);
        return;
    }
    mix_src_t t;
    if (!quick_target(&t) || memcmp(&t, &s_target, sizeof(t)) != 0) leave_page(false);
}

static void toggle_latch(uint8_t i)
{
    s_latched = (s_latched == (int8_t)i) ? -1 : (int8_t)i;
}

static void tap(uint8_t i, mix_src_t t)
{
    switch (s_page) {
        case QUICK_PAGE_HOME:
            if (i == 0 && ctl_param_has(t, CTL_EG0_A))  enter_page(QUICK_PAGE_EG, t);
            if (i == 1 && ctl_param_has(t, CTL_CUTOFF)) enter_page(QUICK_PAGE_FILT, t);
            break;
        case QUICK_PAGE_EG:
            toggle_latch(i);
            break;
        case QUICK_PAGE_FILT:
            if (i == 1) ctl_param_step(t, CTL_FILT_TYPE, 1, false);
            else if (i >= 2) toggle_latch(i);
            break;
    }
}

static void page_button(const ext_input_item_t *it, mix_src_t t)
{
    uint8_t i = it->index;
    bool down = (it->value != 0);
    if (i < QUICK_SLOT_MAX) {
        if (down) {
            s_held = (int8_t)i;
            s_held_turned = false;
            return;
        }
        if (s_held != (int8_t)i) return;   /* not the held button */
        s_held = -1;
        if (!s_held_turned) tap(i, t);
    } else if (i == BTN_A_PUSH) {
        if (!down) return;
        if (s_page == QUICK_PAGE_EG) {
            s_eg ^= 1u;
            quick_slots_set_page(s_page, s_eg);
        } else if (s_page == QUICK_PAGE_FILT) {
            ctl_param_step(t, CTL_FILT_ON, 1, false);
        }
    } else if (i == BTN_B_PUSH) {
        if (down) {
            if (s_page != QUICK_PAGE_HOME) {
                uint32_t now = now_ms();
                s_b_push_down_ms = now ? now : 1u;
            }
        } else if (s_b_push_down_ms != 0) {
            leave_page(false);
        }
    }
}

static void page_step(uint8_t slot, uint8_t axis, int detents)
{
    if (detents != 0 && quick_slot_has(slot, axis)) quick_slot_step(slot, axis, detents);
}

/* One encoder item while a button is held: at once, on the held slot. */
static void held_encoder(uint8_t enc, int detents)
{
    if (detents == 0) return;
    s_held_turned = true;
    if (enc == 1 && s_page == QUICK_PAGE_FILT) page_step(0, 1, detents);   /* B stays on Q */
    else                                       page_step((uint8_t)s_held, enc, detents);
}

/* The frame's detents that arrived with nothing held. */
static void page_encoders(const int sum[SCHEME_AXES])
{
    switch (s_page) {
        case QUICK_PAGE_EG:
            if (s_latched >= 0) {
                page_step((uint8_t)s_latched, 0, sum[0]);
                page_step((uint8_t)s_latched, 1, sum[1]);
            }
            break;
        case QUICK_PAGE_FILT:
            page_step((s_latched >= 0) ? (uint8_t)s_latched : 0, 0, sum[0]);
            page_step(0, 1, sum[1]);
            break;
        default:
            break;
    }
}

static void mixer_input(const ext_input_t *in, uint8_t count)
{
    int sum[SCHEME_AXES] = { 0, 0 };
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

/* Release bookkeeping on frames that are otherwise ignored. */
static void release_scan(const ext_input_t *in, uint8_t count)
{
    for (uint8_t i = 0; i < count; i++) {
        const ext_input_item_t *it = &in->items[i];
        if (it->kind != EXT_IN_BTN || it->value != 0) continue;
        if (it->index < QUICK_SLOT_MAX && s_held == (int8_t)it->index) s_held = -1;
        else if (it->index == BTN_B_PUSH) s_b_push_down_ms = 0;
    }
}

void ui_ext_scheme_input(const ext_input_t *in)
{
    lapse_selection();
    page_check();
    uint8_t count = (in->count > EXT_INPUT_MAX) ? EXT_INPUT_MAX : in->count;
    if (synth_ui_active_view() == UI_VIEW_MIXER) {
        release_scan(in, count);
        mixer_input(in, count);
        return;
    }
    mix_src_t t;
    if (!quick_target(&t)) {
        release_scan(in, count);
        if (s_page != QUICK_PAGE_HOME) leave_page(false);
        return;
    }
    int sum[SCHEME_AXES] = { 0, 0 };
    for (uint8_t i = 0; i < count; i++) {
        const ext_input_item_t *it = &in->items[i];
        if (it->kind == EXT_IN_BTN) {
            page_button(it, t);
        } else if (it->kind == EXT_IN_ENC && it->index < SCHEME_AXES) {
            if (s_held >= 0) held_encoder(it->index, it->value);
            else             sum[it->index] += it->value;
        }
    }
    page_encoders(sum);
}

void ui_ext_scheme_reset(void)
{
    s_selected = -1;
    s_view_at_select = UI_VIEW_COUNT;
    s_page = QUICK_PAGE_HOME;
    s_latched = -1;
    s_held = -1;
    s_held_turned = false;
    s_b_push_down_ms = 0;
    quick_slots_set_page(QUICK_PAGE_HOME, 0);
}

void ui_ext_scheme_ctx(ext_ctx_t *out)
{
    memset(out, 0, sizeof(*out));
    lapse_selection();
    page_check();

    bool mixer = (synth_ui_active_view() == UI_VIEW_MIXER);
    snprintf(out->view, sizeof(out->view), "%s", quick_slots_view_name());
    quick_slots_target(out->target);
    uint8_t n = quick_slots_count();
    out->n_slots  = (n > EXT_SLOT_MAX) ? EXT_SLOT_MAX : n;
    out->selected = mixer ? s_selected : (s_held >= 0) ? s_held : s_latched;
    for (uint8_t s = 0; s < out->n_slots; s++) {
        ext_ctx_slot_t *sl = &out->slots[s];
        if (quick_slot_has(s, 0)) {
            sl->flags |= EXT_SLOT_HAS;
            snprintf(sl->label, sizeof(sl->label), "%s", quick_slot_label(s, 0));
            quick_slot_text(s, 0, sl->text);
        }
        /* EG's axis 1 is the same value stepped fine: no second line. */
        if ((mixer || s_page != QUICK_PAGE_EG) && quick_slot_has(s, 1)) {
            sl->flags |= EXT_SLOT_HAS2;
            quick_slot_text(s, 1, sl->text2);
        }
    }
}
