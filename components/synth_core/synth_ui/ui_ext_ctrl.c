#include "ui_ext_ctrl.h"
#include "synth_ui/ui_quick_slots.h"
#include "synth_ui.h"
#include "ctl_param.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

#define BUTTON_PAGE_TOGGLE       EXT_BUTTON_ENCODER_A
#define BUTTON_LEAVE_PAGE        EXT_BUTTON_ENCODER_B
#define LEAVE_PAGE_UNDO_HOLD_MS  600u
#define NOT_PRESSED              0u

enum { HOME_SLOT_ENVELOPE, HOME_SLOT_FILTER };
enum { FILTER_SLOT_CUTOFF_AND_Q, FILTER_SLOT_TYPE, FILTER_SLOT_EG_DEPTH, FILTER_SLOT_KEY_TRACK };

_Static_assert(QUICK_SLOT_COUNT <= EXT_SLOT_MAX, "quick slots fit the screen frame");
_Static_assert(QUICK_SLOT_COUNT <= EXT_BUTTON_ENCODER_A, "each quick slot has a panel button");
_Static_assert((int)QUICK_AXIS_ENCODER_A == (int)EXT_ENCODER_A && (int)QUICK_AXIS_ENCODER_B == (int)EXT_ENCODER_B
               && (int)QUICK_AXIS_COUNT == (int)EXT_ENCODER_COUNT, "a panel encoder is the axis it turns");
_Static_assert(EXT_SLOT_VALUE_SIZE >= CTL_PARAM_TEXT_SIZE, "quick_slot_text() fits a screen slot value");
_Static_assert(EXT_TARGET_NAME_SIZE >= QUICK_TARGET_NAME_SIZE, "quick_slots_target_name() fits the screen target");

static int8_t         s_mixer_slot      = EXT_SLOT_NONE;
static ui_view_id_t   s_mixer_slot_view = UI_VIEW_COUNT;

static quick_page_t   s_page = QUICK_PAGE_HOME;
static bool           s_page_shows_eg1;
static mix_src_t      s_page_target;
static ctl_snapshot_t s_values_at_page_entry;
static uint32_t       s_leave_pressed_ms = NOT_PRESSED;

static int8_t         s_latched_slot = EXT_SLOT_NONE;
static int8_t         s_held_slot    = EXT_SLOT_NONE;
static bool           s_held_slot_turned;

static uint32_t now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static uint32_t press_time_ms(void)
{
    uint32_t now = now_ms();
    return now != NOT_PRESSED ? now : NOT_PRESSED + 1u;
}

static int8_t slot_toggled(int8_t current, uint8_t slot)
{
    return current == (int8_t)slot ? EXT_SLOT_NONE : (int8_t)slot;
}

static bool same_target(mix_src_t a, mix_src_t b)
{
    return memcmp(&a, &b, sizeof(a)) == 0;
}

static void step_slot(uint8_t slot, uint8_t axis, int detents)
{
    if (detents != 0 && quick_slot_has(slot, axis)) quick_slot_step(slot, axis, detents);
}

static void drop_stale_mixer_slot(void)
{
    if (s_mixer_slot == EXT_SLOT_NONE) return;
    if (synth_ui_active_view() != s_mixer_slot_view || !quick_slot_has((uint8_t)s_mixer_slot, QUICK_AXIS_ENCODER_A))
        s_mixer_slot = EXT_SLOT_NONE;
}

static void enter_page(quick_page_t page, mix_src_t target)
{
    s_page_target = target;
    ctl_param_snapshot(target, &s_values_at_page_entry);
    s_latched_slot = EXT_SLOT_NONE;
    s_page_shows_eg1 = false;
    s_leave_pressed_ms = NOT_PRESSED;
    s_page = page;
    quick_slots_set_page(page, s_page_shows_eg1);
}

static void go_home(void)
{
    s_page = QUICK_PAGE_HOME;
    s_latched_slot = EXT_SLOT_NONE;
    s_leave_pressed_ms = NOT_PRESSED;
    quick_slots_set_page(QUICK_PAGE_HOME, false);
}

static void undo_page_edits_and_go_home(void)
{
    ctl_param_restore(s_page_target, &s_values_at_page_entry);
    go_home();
}

static void leave_page_if_held_or_target_changed(void)
{
    if (s_page == QUICK_PAGE_HOME) return;
    if (s_leave_pressed_ms != NOT_PRESSED && now_ms() - s_leave_pressed_ms >= LEAVE_PAGE_UNDO_HOLD_MS) {
        undo_page_edits_and_go_home();
        return;
    }
    mix_src_t target;
    if (!quick_view_target(&target) || !same_target(target, s_page_target)) go_home();
}

static void tap_home_slot(uint8_t slot, mix_src_t target)
{
    if (slot == HOME_SLOT_ENVELOPE && ctl_param_has(target, CTL_EG0_ATTACK)) enter_page(QUICK_PAGE_EG, target);
    if (slot == HOME_SLOT_FILTER && ctl_param_has(target, CTL_CUTOFF))       enter_page(QUICK_PAGE_FILT, target);
}

static void tap_filter_slot(uint8_t slot, mix_src_t target)
{
    switch (slot) {
        case FILTER_SLOT_CUTOFF_AND_Q:
            break;
        case FILTER_SLOT_TYPE:
            ctl_param_step(target, CTL_FILTER_TYPE_ORDER_INDEX, 1, false);
            break;
        case FILTER_SLOT_EG_DEPTH:
        case FILTER_SLOT_KEY_TRACK:
            s_latched_slot = slot_toggled(s_latched_slot, slot);
            break;
    }
}

static void tap_slot(uint8_t slot, mix_src_t target)
{
    switch (s_page) {
        case QUICK_PAGE_HOME: tap_home_slot(slot, target);                         break;
        case QUICK_PAGE_EG:   s_latched_slot = slot_toggled(s_latched_slot, slot); break;
        case QUICK_PAGE_FILT: tap_filter_slot(slot, target);                       break;
    }
}

static void slot_button(uint8_t slot, bool pressed, mix_src_t target)
{
    if (pressed) {
        s_held_slot = (int8_t)slot;
        s_held_slot_turned = false;
        return;
    }
    if (s_held_slot != (int8_t)slot) return;
    s_held_slot = EXT_SLOT_NONE;
    if (!s_held_slot_turned) tap_slot(slot, target);
}

static void press_page_toggle(mix_src_t target)
{
    if (s_page == QUICK_PAGE_EG) {
        s_page_shows_eg1 = !s_page_shows_eg1;
        quick_slots_set_page(s_page, s_page_shows_eg1);
    } else if (s_page == QUICK_PAGE_FILT) {
        ctl_param_step(target, CTL_FILTER_ON, 1, false);
    }
}

static void leave_button(bool pressed)
{
    if (pressed && s_page != QUICK_PAGE_HOME)               s_leave_pressed_ms = press_time_ms();
    else if (!pressed && s_leave_pressed_ms != NOT_PRESSED) go_home();
}

static void page_button(uint8_t button, bool pressed, mix_src_t target)
{
    if (button < QUICK_SLOT_COUNT)                    slot_button(button, pressed, target);
    else if (button == BUTTON_PAGE_TOGGLE && pressed) press_page_toggle(target);
    else if (button == BUTTON_LEAVE_PAGE)             leave_button(pressed);
}

static void turn_with_slot_held(uint8_t encoder, int detents)
{
    if (detents == 0) return;
    s_held_slot_turned = true;
    if (s_page == QUICK_PAGE_FILT && encoder == EXT_ENCODER_B)
        step_slot(FILTER_SLOT_CUTOFF_AND_Q, QUICK_AXIS_ENCODER_B, detents);
    else
        step_slot((uint8_t)s_held_slot, encoder, detents);
}

static void turn_with_no_slot_held(const int detents[EXT_ENCODER_COUNT])
{
    bool latched = s_latched_slot != EXT_SLOT_NONE;
    if (s_page == QUICK_PAGE_EG && latched) {
        step_slot((uint8_t)s_latched_slot, QUICK_AXIS_ENCODER_A, detents[EXT_ENCODER_A]);
        step_slot((uint8_t)s_latched_slot, QUICK_AXIS_ENCODER_B, detents[EXT_ENCODER_B]);
    } else if (s_page == QUICK_PAGE_FILT) {
        uint8_t encoder_a_slot = latched ? (uint8_t)s_latched_slot : FILTER_SLOT_CUTOFF_AND_Q;
        step_slot(encoder_a_slot, QUICK_AXIS_ENCODER_A, detents[EXT_ENCODER_A]);
        step_slot(FILTER_SLOT_CUTOFF_AND_Q, QUICK_AXIS_ENCODER_B, detents[EXT_ENCODER_B]);
    }
}

static bool is_encoder_turn(const ext_input_item_t *item)
{
    return item->kind == EXT_INPUT_ENCODER_DETENTS && item->index < EXT_ENCODER_COUNT;
}

static void page_input(const ext_input_item_t *items, uint8_t count, mix_src_t target)
{
    int unheld_detents[EXT_ENCODER_COUNT] = { 0 };
    for (const ext_input_item_t *item = items; item < items + count; item++) {
        if (item->kind == EXT_INPUT_BUTTON_EDGE) page_button(item->index, item->value != 0, target);
        else if (!is_encoder_turn(item))         continue;
        else if (s_held_slot != EXT_SLOT_NONE)   turn_with_slot_held(item->index, item->value);
        else                                     unheld_detents[item->index] += item->value;
    }
    turn_with_no_slot_held(unheld_detents);
}

static void press_mixer_button(uint8_t button)
{
    if (button >= QUICK_SLOT_COUNT || !quick_slot_has(button, QUICK_AXIS_ENCODER_A)) return;
    s_mixer_slot = slot_toggled(s_mixer_slot, button);
    s_mixer_slot_view = synth_ui_active_view();
}

static void mixer_input(const ext_input_item_t *items, uint8_t count)
{
    int detents[EXT_ENCODER_COUNT] = { 0 };
    for (const ext_input_item_t *item = items; item < items + count; item++) {
        if (item->kind == EXT_INPUT_BUTTON_EDGE && item->value != 0) press_mixer_button(item->index);
        else if (is_encoder_turn(item))                              detents[item->index] += item->value;
    }
    if (s_mixer_slot == EXT_SLOT_NONE) return;
    step_slot((uint8_t)s_mixer_slot, QUICK_AXIS_ENCODER_A, detents[EXT_ENCODER_A]);
    step_slot((uint8_t)s_mixer_slot, QUICK_AXIS_ENCODER_B, detents[EXT_ENCODER_B]);
}

static void forget_released_buttons(const ext_input_item_t *items, uint8_t count)
{
    for (const ext_input_item_t *item = items; item < items + count; item++) {
        bool released = item->kind == EXT_INPUT_BUTTON_EDGE && item->value == 0;
        if (!released) continue;
        if (item->index < QUICK_SLOT_COUNT && s_held_slot == (int8_t)item->index) s_held_slot = EXT_SLOT_NONE;
        else if (item->index == BUTTON_LEAVE_PAGE) s_leave_pressed_ms = NOT_PRESSED;
    }
}

void ui_ext_ctrl_tick(void)
{
    drop_stale_mixer_slot();
    leave_page_if_held_or_target_changed();
}

void ui_ext_ctrl_input(const ext_input_t *input)
{
    ui_ext_ctrl_tick();
    uint8_t count = (input->count > EXT_INPUT_MAX) ? EXT_INPUT_MAX : input->count;
    mix_src_t target;
    if (synth_ui_active_view() == UI_VIEW_MIXER) {
        forget_released_buttons(input->items, count);
        mixer_input(input->items, count);
    } else if (quick_view_target(&target)) {
        page_input(input->items, count, target);
    } else {
        forget_released_buttons(input->items, count);
        if (s_page != QUICK_PAGE_HOME) go_home();
    }
}

void ui_ext_ctrl_reset(void)
{
    s_mixer_slot = EXT_SLOT_NONE;
    s_mixer_slot_view = UI_VIEW_COUNT;
    s_held_slot = EXT_SLOT_NONE;
    s_held_slot_turned = false;
    go_home();
}

static int8_t highlighted_slot(bool mixer)
{
    if (mixer) return s_mixer_slot;
    return s_held_slot != EXT_SLOT_NONE ? s_held_slot : s_latched_slot;
}

static void fill_screen_slot(ext_screen_slot_t *out, uint8_t slot, bool encoder_b_has_own_value)
{
    if (quick_slot_has(slot, QUICK_AXIS_ENCODER_A)) {
        out->flags |= EXT_SLOT_HAS_ENCODER_A_VALUE;
        snprintf(out->label, sizeof(out->label), "%s", quick_slot_label(slot, QUICK_AXIS_ENCODER_A));
        quick_slot_text(slot, QUICK_AXIS_ENCODER_A, out->encoder_a_value);
    }
    if (encoder_b_has_own_value && quick_slot_has(slot, QUICK_AXIS_ENCODER_B)) {
        out->flags |= EXT_SLOT_HAS_ENCODER_B_VALUE;
        quick_slot_text(slot, QUICK_AXIS_ENCODER_B, out->encoder_b_value);
    }
}

void ui_ext_ctrl_render(ext_screen_t *screen)
{
    memset(screen, 0, sizeof(*screen));
    bool mixer = synth_ui_active_view() == UI_VIEW_MIXER;
    bool encoder_b_is_fine_step = !mixer && quick_slots_encoder_b_is_fine_step();
    snprintf(screen->view, sizeof(screen->view), "%s", quick_slots_view_name());
    quick_slots_target_name(screen->target);
    uint8_t slot_count = quick_slots_count();
    screen->slot_count = (slot_count > EXT_SLOT_MAX) ? EXT_SLOT_MAX : slot_count;
    screen->selected   = highlighted_slot(mixer);
    for (uint8_t slot = 0; slot < screen->slot_count; slot++)
        fill_screen_slot(&screen->slots[slot], slot, !encoder_b_is_fine_step);
}
