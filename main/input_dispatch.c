#include <stdbool.h>
#include "sdkconfig.h"
#include "input_dispatch.h"
#include "synth_ui.h"
#include "sequencer_core.h"

#define SHORT_PRESS false
#define LONG_PRESS  true

typedef enum {
    SHIFT_0_IDLE,
    SHIFT_0_SEQ_SOLO,
    SHIFT_0_ARP_SOLO,
    SHIFT_0_DROP_SEED,
} shift_0_combo_t;

typedef enum {
    FOLLOW_BUTTON,
    ONLY_RELEASE,
    RELEASE_THIS_HOLD,
    RELEASE_BOTH_HOLDS,
} hold_rule_t;

static volatile bool s_patch_held = false;
static volatile bool s_pitch_held = false;
static volatile bool s_shift_held = false;
static volatile bool s_shoulder_held = false;

static bool s_ignore_until_next_press[MY_BUTTON_COUNT] = { false };
static shift_0_combo_t s_shift_0_combo = SHIFT_0_IDLE;

static void set_patch_hold(bool held)
{
    s_patch_held = held;
    synth_ui_set_patch_select_held(held);
}

static void set_pitch_hold(bool held)
{
    s_pitch_held = held;
    synth_ui_set_pitch_edit_held(held);
}

static void hold_while_pressed(void (*set_hold)(bool held), button_event_t event)
{
    if (event == BUTTON_PRESS_DOWN)    set_hold(true);
    else if (event == BUTTON_PRESS_UP) set_hold(false);
}

static void apply_hold_rule(hold_rule_t rule, void (*set_hold)(bool held), button_event_t event)
{
    switch (rule) {
        case FOLLOW_BUTTON:
            hold_while_pressed(set_hold, event);
            break;
        case ONLY_RELEASE:
            if (event == BUTTON_PRESS_UP) set_hold(false);
            break;
        case RELEASE_THIS_HOLD:
            set_hold(false);
            break;
        case RELEASE_BOTH_HOLDS:
            set_patch_hold(false);
            set_pitch_hold(false);
            break;
    }
}

static void forward_edge_to_drop_screen(drop_button_t button, button_event_t event)
{
    if (event == BUTTON_PRESS_DOWN)    synth_ui_drop_button_edge(button, true);
    else if (event == BUTTON_PRESS_UP) synth_ui_drop_button_edge(button, false);
}

static bool is_voice_editor(ui_view_id_t view)
{
    return view == UI_VIEW_ADSR || view == UI_VIEW_FILTER ||
           view == UI_VIEW_LFO || view == UI_VIEW_DIST;
}

static bool is_instrument_screen(ui_view_id_t view)
{
    return view == UI_VIEW_SEQ || view == UI_VIEW_ARP ||
           view == UI_VIEW_DROP || view == UI_VIEW_DRONE;
}

static bool is_live_play_page(ui_view_id_t view)
{
    return view == UI_VIEW_MENU && synth_ui_wireless_page_is_open();
}

static bool has_editable_voice(ui_view_id_t view)
{
    return is_instrument_screen(view) || is_live_play_page(view);
}

static bool close_and_commit(ui_view_id_t view)
{
    switch (view) {
        case UI_VIEW_FILTER:   synth_ui_filter_close_commit(); return true;
        case UI_VIEW_LFO:      synth_ui_lfo_close_commit();    return true;
        case UI_VIEW_DIST:     synth_ui_dist_close_commit();   return true;
        case UI_VIEW_ADSR:     synth_ui_adsr_close_commit();   return true;
        case UI_VIEW_DUCK:     synth_ui_duck_close_commit();   return true;
        case UI_VIEW_RATCHET:  synth_ui_ratchet_close();       return true;
        case UI_VIEW_STEPEDIT: synth_ui_stepedit_close();      return true;
        case UI_VIEW_DROP_SEG: synth_ui_dropseg_close();       return true;
        default:               return false;
    }
}

static bool close_and_discard(ui_view_id_t view)
{
    switch (view) {
        case UI_VIEW_FILTER: synth_ui_filter_handle_button(LONG_PRESS); return true;
        case UI_VIEW_LFO:    synth_ui_lfo_handle_button(LONG_PRESS);    return true;
        case UI_VIEW_DIST:   synth_ui_dist_handle_button(LONG_PRESS);   return true;
        case UI_VIEW_ADSR:   synth_ui_adsr_handle_button(LONG_PRESS);   return true;
        case UI_VIEW_DUCK:   synth_ui_duck_handle_button(LONG_PRESS);   return true;
        case UI_VIEW_RATCHET:
        case UI_VIEW_STEPEDIT:
        case UI_VIEW_DROP_SEG:
            return close_and_commit(view);
        default:
            return false;
    }
}

static void on_shoulder_pressed(ui_view_id_t view)
{
    switch (view) {
        case UI_VIEW_SEQ:     synth_ui_toggle_step_at_cursor();    break;
        case UI_VIEW_ADSR:    synth_ui_adsr_flip_depth_polarity(); break;
        case UI_VIEW_MENU:    synth_ui_menu_go_main();             break;
        case UI_VIEW_RATCHET: synth_ui_ratchet_handle_button();    break;
        default:              break;
    }
}

static void on_shoulder_clicked(ui_view_id_t view)
{
    switch (view) {
#if CONFIG_SYNTH_CUSTOM_FM
        case UI_VIEW_FM:    synth_ui_fm_toggle_page();   break;
#endif
#if CONFIG_SYNTH_CUSTOM_WT
        case UI_VIEW_WT:    synth_ui_wt_next_tab(); break;
#endif
        case UI_VIEW_MIXER: synth_ui_mixer_open_main_menu();   break;
        default:            break;
    }
}

static void on_shoulder(button_event_t event)
{
    const ui_view_id_t view = synth_ui_active_view();
    if (event == BUTTON_PRESS_DOWN) {
        s_shoulder_held = true;
        on_shoulder_pressed(view);
    } else if (event == BUTTON_PRESS_UP) {
        s_shoulder_held = false;
    } else if (event == BUTTON_SINGLE_CLICK) {
        on_shoulder_clicked(view);
    }
}

static void on_shift(button_event_t event)
{
    if (event == BUTTON_PRESS_DOWN)    s_shift_held = true;
    else if (event == BUTTON_PRESS_UP) s_shift_held = false;
    else return;
    synth_ui_mixer_set_shift_held(s_shift_held);
}

static void on_shift_0_pressed(ui_view_id_t view)
{
    switch (view) {
        case UI_VIEW_SEQ:
            s_shift_0_combo = SHIFT_0_SEQ_SOLO;
            break;
        case UI_VIEW_ARP:
            s_shift_0_combo = SHIFT_0_ARP_SOLO;
            break;
        case UI_VIEW_DROP:
            s_shift_0_combo = SHIFT_0_DROP_SEED;
            synth_ui_drop_seed_button_edge(true);
            break;
        default:
            s_shift_0_combo = SHIFT_0_IDLE;
            break;
    }
}

static void finish_solo_combo(bool long_press)
{
    const shift_0_combo_t combo = s_shift_0_combo;
    s_shift_0_combo = SHIFT_0_IDLE;
    if (combo == SHIFT_0_ARP_SOLO) synth_ui_arp_solo_press(long_press);
    else                           synth_ui_seq_solo_press(long_press);
}

static void finish_drop_seed_combo(void)
{
    s_shift_0_combo = SHIFT_0_IDLE;
    synth_ui_drop_seed_button_edge(false);
}

static bool shift_0_combo_consumes(button_event_t event)
{
    if (s_shift_0_combo == SHIFT_0_IDLE) return false;

    const bool on_drop_screen = s_shift_0_combo == SHIFT_0_DROP_SEED;
    switch (event) {
        case BUTTON_PRESS_DOWN:
            s_shift_0_combo = SHIFT_0_IDLE;
            return false;
        case BUTTON_LONG_PRESS_START:
            if (on_drop_screen) synth_ui_drop_mark_long_press(DROP_BUTTON_SEGMENT);
            else                finish_solo_combo(LONG_PRESS);
            return true;
        case BUTTON_PRESS_UP:
            if (on_drop_screen) finish_drop_seed_combo();
            else                finish_solo_combo(SHORT_PRESS);
            return true;
        default:
            return true;
    }
}

static void on_shift_1_pressed(ui_view_id_t view)
{
    if (view == UI_VIEW_MIXER) {
        synth_ui_mixer_toggle_link();
    } else if (is_voice_editor(view)) {
        close_and_commit(view);
    } else if (has_editable_voice(view)) {
        synth_ui_adsr_open();
    }
}

static void on_shift_2_pressed(ui_view_id_t view)
{
    switch (view) {
        case UI_VIEW_MIXER:
            synth_ui_mixer_toggle_fade();
            break;
        case UI_VIEW_ADSR:
        case UI_VIEW_FILTER:
        case UI_VIEW_LFO:
        case UI_VIEW_DIST:
            synth_ui_editor_revert_to_patch();
            break;
        case UI_VIEW_RATCHET:
        case UI_VIEW_STEPEDIT:
            synth_ui_stepedit_close();
            break;
        case UI_VIEW_DROP_SEG:
            synth_ui_dropseg_close();
            break;
        case UI_VIEW_DROP:
            synth_ui_dropseg_open();
            break;
        case UI_VIEW_SEQ:
            synth_ui_stepedit_open();
            break;
        default:
            break;
    }
}

static void on_shift_3_pressed(ui_view_id_t view)
{
    if (is_voice_editor(view)) {
        synth_ui_toggle_track_voice_source();
    } else if (is_instrument_screen(view) || view == UI_VIEW_MENU) {
        synth_ui_menu_toggle_layer_page();
    }
}

static bool has_shift_combo(my_button_id_t button)
{
    return button == MY_BUTTON_0 || button == MY_BUTTON_1 ||
           button == MY_BUTTON_2 || button == MY_BUTTON_3;
}

static void on_shift_combo_pressed(my_button_id_t button)
{
    const ui_view_id_t view = synth_ui_active_view();
    switch (button) {
        case MY_BUTTON_0: on_shift_0_pressed(view); break;
        case MY_BUTTON_1: on_shift_1_pressed(view); break;
        case MY_BUTTON_2: on_shift_2_pressed(view); break;
        case MY_BUTTON_3: on_shift_3_pressed(view); break;
        default:          break;
    }
}

static void on_button_0_in_drop_screen(button_event_t event)
{
    if (event == BUTTON_LONG_PRESS_START) {
        synth_ui_drop_mark_long_press(DROP_BUTTON_SEGMENT);
        if (!synth_ui_drop_hold_was_turned(DROP_BUTTON_SEGMENT)) synth_ui_toggle_playing();
    } else {
        forward_edge_to_drop_screen(DROP_BUTTON_SEGMENT, event);
    }
}

static void on_button_0(button_event_t event)
{
    const ui_view_id_t view = synth_ui_active_view();
    if (view == UI_VIEW_DROP) {
        on_button_0_in_drop_screen(event);
    } else if (event == BUTTON_LONG_PRESS_START) {
        if (!close_and_discard(view)) synth_ui_toggle_playing();
    } else if (event == BUTTON_SINGLE_CLICK) {
        const bool has_no_layers = view == UI_VIEW_ARP || view == UI_VIEW_DRONE ||
                                   view == UI_VIEW_PROG;
        if (!close_and_commit(view) && !has_no_layers) synth_ui_cycle_active_layer();
    }
}

static hold_rule_t patch_hold_rule(ui_view_id_t view)
{
    switch (view) {
        case UI_VIEW_ADSR:
        case UI_VIEW_FILTER:
        case UI_VIEW_LFO:
        case UI_VIEW_DIST:
        case UI_VIEW_PROG:
            return ONLY_RELEASE;
        case UI_VIEW_FM:
            return RELEASE_THIS_HOLD;
        case UI_VIEW_WT:
        case UI_VIEW_MIXER:
        case UI_VIEW_DEV:
            return RELEASE_BOTH_HOLDS;
        case UI_VIEW_SEQ:
        case UI_VIEW_ARP:
        case UI_VIEW_DROP:
        case UI_VIEW_DRONE:
        case UI_VIEW_RATCHET:
        case UI_VIEW_STEPEDIT:
        case UI_VIEW_DROP_SEG:
        case UI_VIEW_DUCK:
        case UI_VIEW_MENU:
        case UI_VIEW_COUNT:
            break;
    }
    return FOLLOW_BUTTON;
}

static void on_button_1_pressed(ui_view_id_t view)
{
    switch (view) {
        case UI_VIEW_FILTER: synth_ui_filter_toggle_enabled(); break;
        case UI_VIEW_ADSR:   synth_ui_adsr_cycle_eg_type();    break;
        case UI_VIEW_LFO:    synth_ui_lfo_toggle_enabled();    break;
        case UI_VIEW_PROG:   synth_ui_prog_delete_entry();     break;
#if CONFIG_SYNTH_CUSTOM_FM
        case UI_VIEW_FM:     synth_ui_fm_link_button();        break;
#endif
#if CONFIG_SYNTH_CUSTOM_WT
        case UI_VIEW_WT:     synth_ui_wt_copy_to_next_keyframe();      break;
#endif
        case UI_VIEW_MIXER:  synth_ui_mixer_toggle_mute();         break;
        default:             break;
    }
}

static void on_button_1(button_event_t event)
{
    const bool pressed = event == BUTTON_PRESS_DOWN;
    if (synth_ui_menu_rename_active()) {
        if (pressed) synth_ui_menu_rename_save();
        return;
    }
    const ui_view_id_t view = synth_ui_active_view();
    apply_hold_rule(patch_hold_rule(view), set_patch_hold, event);
    if (view == UI_VIEW_DROP) forward_edge_to_drop_screen(DROP_BUTTON_FOCUS, event);
    else if (pressed)         on_button_1_pressed(view);
}

static hold_rule_t pitch_hold_rule(ui_view_id_t view)
{
    switch (view) {
        case UI_VIEW_ADSR:
        case UI_VIEW_FILTER:
        case UI_VIEW_LFO:
        case UI_VIEW_RATCHET:
        case UI_VIEW_STEPEDIT:
        case UI_VIEW_DROP_SEG:
            return ONLY_RELEASE;
        case UI_VIEW_ARP:
        case UI_VIEW_DRONE:
        case UI_VIEW_PROG:
        case UI_VIEW_DROP:
        case UI_VIEW_FM:
            return RELEASE_THIS_HOLD;
        case UI_VIEW_WT:
        case UI_VIEW_MIXER:
        case UI_VIEW_DEV:
            return RELEASE_BOTH_HOLDS;
        case UI_VIEW_SEQ:
        case UI_VIEW_DIST:
        case UI_VIEW_DUCK:
        case UI_VIEW_MENU:
        case UI_VIEW_COUNT:
            break;
    }
    return FOLLOW_BUTTON;
}

static void on_button_2_in_drop_screen(button_event_t event)
{
    if (event == BUTTON_LONG_PRESS_START) synth_ui_drop_mark_long_press(DROP_BUTTON_JACKPOT);
    else                                  forward_edge_to_drop_screen(DROP_BUTTON_JACKPOT, event);
}

static void on_button_2_pressed(ui_view_id_t view)
{
    switch (view) {
        case UI_VIEW_ADSR:  synth_ui_adsr_cycle_encoder_edit(); break;
        case UI_VIEW_LFO:   synth_ui_lfo_toggle_lfo2();         break;
        case UI_VIEW_PROG:  synth_ui_prog_add_entry();          break;
#if CONFIG_SYNTH_CUSTOM_FM
        case UI_VIEW_FM:    synth_ui_fm_toggle_mute();          break;
#endif
#if CONFIG_SYNTH_CUSTOM_WT
        case UI_VIEW_WT:    synth_ui_wt_reset_or_blend_keyframe();       break;
#endif
        case UI_VIEW_MIXER: synth_ui_mixer_toggle_cells();      break;
        default:            break;
    }
}

static void on_button_2(button_event_t event)
{
    const bool pressed = event == BUTTON_PRESS_DOWN;
    if (synth_ui_menu_rename_active()) {
        if (pressed) synth_ui_menu_rename_discard();
        return;
    }
    const ui_view_id_t view = synth_ui_active_view();
    apply_hold_rule(pitch_hold_rule(view), set_pitch_hold, event);
    if (view == UI_VIEW_DROP) on_button_2_in_drop_screen(event);
    else if (pressed)         on_button_2_pressed(view);
}

static void on_button_3_clicked(void)
{
    const ui_view_id_t view = synth_ui_active_view();
#if CONFIG_SYNTH_CUSTOM_FM
    if (view == UI_VIEW_FM && synth_ui_fm_link_active()) {
        synth_ui_fm_link_end();
        return;
    }
#endif
    if (is_voice_editor(view)) {
        synth_ui_voice_editor_next_tab();
        return;
    }
    if (view == UI_VIEW_MIXER && synth_ui_mixer_leave_dive()) return;
    if (!close_and_commit(view)) synth_ui_menu_toggle();
}

static void on_encoder_pressed(void)
{
    switch (synth_ui_active_view()) {
        case UI_VIEW_FILTER:   synth_ui_filter_handle_button(SHORT_PRESS); break;
        case UI_VIEW_LFO:      synth_ui_lfo_handle_button(SHORT_PRESS);    break;
        case UI_VIEW_DIST:     synth_ui_dist_handle_button(SHORT_PRESS);   break;
        case UI_VIEW_ADSR:     synth_ui_adsr_handle_button(SHORT_PRESS);   break;
        case UI_VIEW_DUCK:     synth_ui_duck_handle_button(SHORT_PRESS); break;
        case UI_VIEW_RATCHET:  synth_ui_ratchet_handle_button();         break;
        case UI_VIEW_STEPEDIT: synth_ui_stepedit_handle_button();        break;
        case UI_VIEW_DROP_SEG: synth_ui_dropseg_handle_button();         break;
        case UI_VIEW_MENU:     synth_ui_menu_handle_button();            break;
        case UI_VIEW_ARP:      synth_ui_arp_handle_button();             break;
        case UI_VIEW_DROP:     synth_ui_drop_handle_button();            break;
        case UI_VIEW_DRONE:    synth_ui_drone_handle_button();           break;
        case UI_VIEW_PROG:     synth_ui_prog_handle_button();            break;
#if CONFIG_SYNTH_DEV_MENU
        case UI_VIEW_DEV:      synth_ui_dev_handle_button();             break;
#endif
#if CONFIG_SYNTH_CUSTOM_FM
        case UI_VIEW_FM:       synth_ui_fm_handle_button();              break;
#endif
#if CONFIG_SYNTH_CUSTOM_WT
        case UI_VIEW_WT:       synth_ui_wt_handle_button();              break;
#endif
        case UI_VIEW_MIXER:    synth_ui_mixer_handle_button();           break;
        default:               synth_ui_seq_handle_button();             break;
    }
}

void input_dispatch_button(my_button_id_t button, button_event_t event)
{
    if (button == MY_BUTTON_SHOULDER) {
        on_shoulder(event);
        return;
    }
    if (button == MY_BUTTON_SHIFT) {
        on_shift(event);
        return;
    }

    /* Keep this before the ignore latch: the latch would swallow the chord release. */
    if (button == MY_BUTTON_0 && shift_0_combo_consumes(event)) return;

    const bool pressed = event == BUTTON_PRESS_DOWN;
    if (pressed) s_ignore_until_next_press[button] = false;
    if (s_ignore_until_next_press[button]) return;

    if (pressed && s_shift_held && has_shift_combo(button)) {
        s_ignore_until_next_press[button] = true;
        on_shift_combo_pressed(button);
        return;
    }

    switch (button) {
        case MY_BUTTON_0:
            on_button_0(event);
            break;
        case MY_BUTTON_1:
            on_button_1(event);
            break;
        case MY_BUTTON_2:
            on_button_2(event);
            break;
        case MY_BUTTON_3:
            if (event == BUTTON_SINGLE_CLICK) on_button_3_clicked();
            break;
        case MY_BUTTON_ENCODER:
            if (pressed) on_encoder_pressed();
            break;
        default:
            break;
    }
}

static void turn_in_overlay(ui_view_id_t view, long steps)
{
    switch (view) {
        case UI_VIEW_FILTER:   synth_ui_filter_handle_encoder(steps);                break;
        case UI_VIEW_LFO:      synth_ui_lfo_handle_encoder(steps);                   break;
        case UI_VIEW_DIST:     synth_ui_dist_handle_encoder(steps);                  break;
        case UI_VIEW_RATCHET:  synth_ui_ratchet_handle_encoder(steps, s_shift_held); break;
        case UI_VIEW_STEPEDIT: synth_ui_stepedit_handle_encoder(steps);              break;
        case UI_VIEW_DROP_SEG: synth_ui_dropseg_handle_encoder(steps);               break;
        case UI_VIEW_ADSR:     synth_ui_adsr_handle_encoder(steps);                  break;
        case UI_VIEW_DUCK:     synth_ui_duck_handle_encoder(steps);                  break;
        case UI_VIEW_MENU:     synth_ui_menu_handle_encoder(steps);                  break;
        default:               break;
    }
}

static void cycle_patch(ui_view_id_t view, int steps)
{
    if (view == UI_VIEW_DRONE) {
        synth_ui_drone_cycle_patch(steps);
    } else if (view == UI_VIEW_ARP) {
        synth_ui_arp_cycle_patch(steps);
    } else if (view == UI_VIEW_DROP) {
        synth_ui_drop_cycle_patch(steps);
    } else if (sequencer_core_get_layer_type(seq_get_active_layer_idx()) == SEQ_LAYER_DRUM) {
        synth_ui_cycle_drum_patch(steps);
    } else {
        synth_ui_cycle_melodic_patch(steps);
    }
}

static void turn_in_screen(ui_view_id_t view, long steps)
{
    switch (view) {
        case UI_VIEW_DRONE:
            synth_ui_drone_handle_encoder(steps);
            break;
        case UI_VIEW_DROP:
            synth_ui_drop_handle_encoder(steps, s_shift_held, s_shoulder_held);
            break;
        case UI_VIEW_ARP:
            synth_ui_arp_handle_encoder(steps);
            break;
        case UI_VIEW_PROG:
            synth_ui_prog_handle_encoder((int)steps);
            break;
#if CONFIG_SYNTH_DEV_MENU
        case UI_VIEW_DEV:
            synth_ui_dev_handle_encoder((int)steps);
            break;
#endif
#if CONFIG_SYNTH_CUSTOM_FM
        case UI_VIEW_FM:
            if (s_shift_held) synth_ui_fm_step_algorithm((int)steps);
            else              synth_ui_fm_handle_encoder((int)steps);
            break;
#endif
#if CONFIG_SYNTH_CUSTOM_WT
        case UI_VIEW_WT:
            synth_ui_wt_handle_encoder((int)steps);
            break;
#endif
        case UI_VIEW_MIXER:
            synth_ui_mixer_handle_encoder((int)steps, s_shift_held);
            break;
        default:
            if (s_shift_held) synth_ui_cycle_fm_algo((int)steps);
            else              synth_ui_seq_handle_encoder(steps);
            break;
    }
}

void input_dispatch_encoder_steps(long steps)
{
    const ui_view_id_t view = synth_ui_active_view();
    const bool pitch_hold_applies = view != UI_VIEW_DRONE && view != UI_VIEW_DROP;

    if (UI_VIEW_IS_OVERLAY(view)) {
        turn_in_overlay(view, steps);
    } else if (s_patch_held) {
        cycle_patch(view, (int)steps);
    } else if (s_pitch_held && pitch_hold_applies) {
        synth_ui_adjust_track_note((int)steps);
    } else {
        turn_in_screen(view, steps);
    }
}
