#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "custompatches/wt_synth.h"
#include "sdkconfig.h"

ui_view_id_t synth_ui_active_view(void)
{
    if (ui_filter_editor_open)         return UI_VIEW_FILTER;
    if (ui_lfo_editor_open)            return UI_VIEW_LFO;
    if (ui_dist_editor_open)           return UI_VIEW_DIST;
    if (synth_ui_ratchet_is_active())  return UI_VIEW_RATCHET;
    if (synth_ui_stepedit_is_active()) return UI_VIEW_STEPEDIT;
    if (synth_ui_dropseg_is_active())  return UI_VIEW_DROP_SEG;
    if (synth_ui_adsr_is_active())     return UI_VIEW_ADSR;
    if (synth_ui_duck_is_active())     return UI_VIEW_DUCK;
    if (ui_state.menu_open)            return UI_VIEW_MENU;
    switch (ui_state.ui_mode) {
        case UI_MODE_ARP:       return UI_VIEW_ARP;
        case UI_MODE_DROP:      return UI_VIEW_DROP;
        case UI_MODE_DRONE:     return UI_VIEW_DRONE;
        case UI_MODE_PROG:      return UI_VIEW_PROG;
#if CONFIG_SYNTH_CUSTOM_FM
        case UI_MODE_FM:        return UI_VIEW_FM;
#endif
#if CONFIG_SYNTH_DEV_MENU
        case UI_MODE_DEV:       return UI_VIEW_DEV;
#endif
#if CONFIG_SYNTH_CUSTOM_WT
        case UI_MODE_WT:        return UI_VIEW_WT;
#endif
        case UI_MODE_MIXER:     return UI_VIEW_MIXER;
        default:                return UI_VIEW_SEQ;
    }
}

static uint32_t sig_filter(ui_view_data_t *view_data) { (void)view_data; return filter_view_signature(); }
static uint32_t sig_lfo(ui_view_data_t *view_data) { (void)view_data; return lfo_view_refresh_and_hash(); }
static uint32_t sig_dist(ui_view_data_t *view_data) { (void)view_data; return dist_view_signature(); }
static uint32_t sig_ratchet(ui_view_data_t *view_data) { return ratchet_view_build_and_hash(&view_data->ratchet); }
static uint32_t sig_stepedit(ui_view_data_t *view_data) { return stepedit_view_build_and_hash(&view_data->stepedit); }
static uint32_t sig_dropseg(ui_view_data_t *view_data) { return dropseg_view_build_and_hash(&view_data->dropseg); }
static uint32_t sig_adsr(ui_view_data_t *view_data) { (void)view_data; return adsr_view_signature(); }
static uint32_t sig_duck(ui_view_data_t *view_data) { (void)view_data; return duck_view_signature(); }
static uint32_t sig_menu(ui_view_data_t *view_data) { return menu_view_build_and_hash(&view_data->menu); }
static uint32_t sig_arp(ui_view_data_t *view_data) { return arp_view_build_and_hash(&view_data->arp); }
static uint32_t sig_drop(ui_view_data_t *view_data) { return drop_view_build_and_hash(&view_data->drop); }
static uint32_t sig_drone(ui_view_data_t *view_data) { return drone_view_build_and_hash(&view_data->drone); }
static uint32_t sig_prog(ui_view_data_t *view_data) { return prog_view_build_and_hash(&view_data->prog); }
static uint32_t sig_mixer(ui_view_data_t *view_data) { return mixer_view_build_and_hash(&view_data->mixer); }
static uint32_t sig_seq(ui_view_data_t *view_data) { (void)view_data; return seq_view_refresh_and_hash(); }

static void draw_filter(u8g2_t *u8g2, ui_view_data_t *view_data) { (void)view_data; synth_ui_filter_view_draw(u8g2); }
static void draw_lfo(u8g2_t *u8g2, ui_view_data_t *view_data) { (void)view_data; synth_ui_lfo_view_draw(u8g2); }
static void draw_dist(u8g2_t *u8g2, ui_view_data_t *view_data) { (void)view_data; synth_ui_dist_view_draw(u8g2); }
static void draw_ratchet(u8g2_t *u8g2, ui_view_data_t *view_data) { display_ratchet_draw_frame(u8g2, &view_data->ratchet); }
static void draw_stepedit(u8g2_t *u8g2, ui_view_data_t *view_data) { display_stepedit_draw_frame(u8g2, &view_data->stepedit); }
static void draw_dropseg(u8g2_t *u8g2, ui_view_data_t *view_data) { display_dropseg_draw_frame(u8g2, &view_data->dropseg); }
static void draw_adsr(u8g2_t *u8g2, ui_view_data_t *view_data) { (void)view_data; synth_ui_adsr_view_draw(u8g2); }
static void draw_duck(u8g2_t *u8g2, ui_view_data_t *view_data) { (void)view_data; synth_ui_duck_view_draw(u8g2); }
static void draw_menu(u8g2_t *u8g2, ui_view_data_t *view_data) { display_menu_draw_frame_titled(u8g2, menu_page_title(), &view_data->menu); }
static void draw_arp(u8g2_t *u8g2, ui_view_data_t *view_data) { display_arp_draw_frame(u8g2, &view_data->arp); }
static void draw_drop(u8g2_t *u8g2, ui_view_data_t *view_data) { display_drop_draw_frame(u8g2, &view_data->drop); }
static void draw_drone(u8g2_t *u8g2, ui_view_data_t *view_data) { display_drone_draw_frame(u8g2, &view_data->drone); }
static void draw_prog(u8g2_t *u8g2, ui_view_data_t *view_data) { display_prog_draw_frame(u8g2, &view_data->prog); }
static void draw_mixer(u8g2_t *u8g2, ui_view_data_t *view_data) { display_mixer_draw_frame(u8g2, &view_data->mixer); }
static void draw_seq(u8g2_t *u8g2, ui_view_data_t *view_data) { (void)view_data; display_seq_draw_frame(u8g2, &ui_state, seq_get_bpm()); }

#if CONFIG_SYNTH_CUSTOM_FM
static uint32_t sig_fm(ui_view_data_t *view_data) { return fm_view_build_and_hash(&view_data->fm); }
static void draw_fm(u8g2_t *u8g2, ui_view_data_t *view_data) { display_fm_draw_frame(u8g2, &view_data->fm); }
#endif

#if CONFIG_SYNTH_CUSTOM_WT
static uint32_t sig_wt(ui_view_data_t *view_data) { return wt_view_build_and_hash(&view_data->wt); }
static void draw_wt(u8g2_t *u8g2, ui_view_data_t *view_data) { display_wt_draw_frame(u8g2, &view_data->wt); }
#endif

#if CONFIG_SYNTH_DEV_MENU
static uint32_t sig_dev(ui_view_data_t *view_data) { return dev_view_build_and_hash(&view_data->dev); }
static void draw_dev(u8g2_t *u8g2, ui_view_data_t *view_data) { display_dev_draw_frame(u8g2, &view_data->dev); }
#endif

static const char *hint_menu_button1(void)
{
    return synth_ui_menu_rename_active() ? "Save" : "-";
}

static const char *hint_menu_button2(void)
{
    return synth_ui_menu_rename_active() ? "Disc" : "-";
}

static const char *hint_menu_shoulder(void)
{
    return menu_on_sub_page() ? "Main" : NULL;
}
#if CONFIG_SYNTH_CUSTOM_FM
static const char *hint_fm_shoulder(void)
{
    return synth_ui_fm_on_freq_eg_page() ? "Pg1" : "Pg2";
}

static const char *hint_fm_button1(void)
{
    return synth_ui_fm_on_freq_eg_page() ? "-" : "Link";
}

static const char *hint_fm_button3(void)
{
    return synth_ui_fm_link_active() ? "Done" : "Menu";
}
#endif
#if CONFIG_SYNTH_CUSTOM_WT
static const char *hint_wt_button1(void)
{
    return (synth_ui_wt_cursor_on_harmonics() || synth_ui_wt_focused_tab() >= WT_VIEW_TAB_SCAN) ? "-" : "Copy";
}

static const char *hint_wt_button2(void)
{
    if (synth_ui_wt_focused_tab() >= WT_VIEW_TAB_SCAN) return "-";
    return (synth_ui_wt_focused_tab() == WT_KEYFRAME_MID && !synth_ui_wt_cursor_on_harmonics()) ? "Blend" : "Reset";
}

static const char *hint_wt_shoulder(void)
{
    return "Key";
}
#endif

static const char *hint_mixer_button2(void)
{
    return mixer_page_encoder_on_cells() ? "List" : "Param";
}

static const char *hint_mixer_button3(void)
{
    return mixer_page_in_dive() ? "Back" : "Menu";
}

static const char *hint_mixer_shoulder(void)
{
    return "Main";
}

const ui_view_desc_t ui_view_table[UI_VIEW_COUNT] = {
    [UI_VIEW_FILTER] = {
        .name = "FILTER", .badge_preferred_x = 52,
        .build_and_hash = sig_filter, .draw_to_buffer = draw_filter,
        .button1_label = "On/Off", .button2_label = "-", .button3_label = "Next",
    },
    [UI_VIEW_LFO] = {
        .name = "LFO", .badge_preferred_x = 68,
        .build_and_hash = sig_lfo, .draw_to_buffer = draw_lfo,
        .button1_label = "On/Off", .button2_label_fn = synth_ui_lfo_hint_button2, .button3_label = "Next",
    },
    [UI_VIEW_DIST] = {
        .name = "DIST", .badge_preferred_x = 0,
        .build_and_hash = sig_dist, .draw_to_buffer = draw_dist,
        .button1_label = "-", .button2_label = "-", .button3_label = "Next",
    },
    [UI_VIEW_RATCHET] = {
        .name = "RTCH", .badge_preferred_x = 0,
        .build_and_hash = sig_ratchet, .draw_to_buffer = draw_ratchet,
        .button1_label = "-", .button2_label = "-", .button3_label = "Back",
    },
    [UI_VIEW_STEPEDIT] = {
        .name = "STEP", .badge_preferred_x = 0,
        .build_and_hash = sig_stepedit, .draw_to_buffer = draw_stepedit,
        .button1_label = "-", .button2_label = "-", .button3_label = "Close",
    },
    [UI_VIEW_DROP_SEG] = {
        .name = "SEG", .badge_preferred_x = 0,
        .build_and_hash = sig_dropseg, .draw_to_buffer = draw_dropseg,
        .button1_label = "-", .button2_label = "-", .button3_label = "Close",
    },
    [UI_VIEW_ADSR] = {
        .name = "ADSR", .badge_preferred_x = 52,
        .build_and_hash = sig_adsr, .draw_to_buffer = draw_adsr,
        .button1_label = "Type", .button2_label_fn = synth_ui_adsr_hint_button2, .button3_label = "Next",
    },
    [UI_VIEW_DUCK] = {
        .name = "DUCK", .badge_preferred_x = 52,
        .build_and_hash = sig_duck, .draw_to_buffer = draw_duck,
        .button1_label = "-", .button2_label = "-", .button3_label = "Back",
    },
    [UI_VIEW_MENU] = {
        .name = "MENU", .badge_preferred_x = 52,
        .build_and_hash = sig_menu, .draw_to_buffer = draw_menu,
        .button1_label_fn = hint_menu_button1, .button2_label_fn = hint_menu_button2, .button3_label = "Menu",
        .shoulder_label_fn = hint_menu_shoulder,
    },
    [UI_VIEW_ARP] = {
        .name = "ARP", .badge_preferred_x = 52,
        .build_and_hash = sig_arp, .draw_to_buffer = draw_arp,
        .button1_label = "Patch", .button2_label = "-", .button3_label = "Menu",
    },
    [UI_VIEW_DROP] = {
        .name = "DROP", .badge_preferred_x = 108,
        .build_and_hash = sig_drop, .draw_to_buffer = draw_drop,
        .button1_label = "Focus", .button2_label = "Jackpt", .button3_label = "Menu",
    },
    [UI_VIEW_DRONE] = {
        .name = "DRONE", .badge_preferred_x = 52,
        .build_and_hash = sig_drone, .draw_to_buffer = draw_drone,
        .button1_label = "Patch", .button2_label = "-", .button3_label = "Menu",
    },
    [UI_VIEW_PROG] = {
        .name = "PROG", .badge_preferred_x = 30,
        .build_and_hash = sig_prog, .draw_to_buffer = draw_prog,
        .button1_label = "Del", .button2_label = "+Add", .button3_label = "Menu",
    },
#if CONFIG_SYNTH_CUSTOM_FM
    [UI_VIEW_FM] = {
        .name = "FM", .badge_preferred_x = 64,
        .build_and_hash = sig_fm, .draw_to_buffer = draw_fm,
        .button1_label_fn = hint_fm_button1, .button2_label = "Mute", .button3_label_fn = hint_fm_button3,
        .shoulder_label_fn = hint_fm_shoulder,
    },
#else
    [UI_VIEW_FM] = {
        .name = "FM", .badge_preferred_x = 64,
        .button1_label = "Patch", .button2_label = "-", .button3_label = "Menu",
    },
#endif
#if CONFIG_SYNTH_DEV_MENU
    [UI_VIEW_DEV] = {
        .name = "DEV", .badge_preferred_x = 30,
        .build_and_hash = sig_dev, .draw_to_buffer = draw_dev,
        .button1_label = "-", .button2_label = "-", .button3_label = "Menu",
    },
#else
    [UI_VIEW_DEV] = {
        .name = "DEV", .badge_preferred_x = 30,
        .button1_label = "-", .button2_label = "-", .button3_label = "Menu",
    },
#endif
#if CONFIG_SYNTH_CUSTOM_WT
    [UI_VIEW_WT] = {
        .name = "WT", .badge_preferred_x = 110,
        .build_and_hash = sig_wt, .draw_to_buffer = draw_wt,
        .button1_label_fn = hint_wt_button1, .button2_label_fn = hint_wt_button2, .button3_label = "Menu",
        .shoulder_label_fn = hint_wt_shoulder,
    },
#else
    [UI_VIEW_WT] = {
        .name = "WT", .badge_preferred_x = 0,
        .button1_label = "-", .button2_label = "-", .button3_label = "Menu",
    },
#endif
    [UI_VIEW_MIXER] = {
        .name = "MIXER", .badge_preferred_x = 110,
        .build_and_hash = sig_mixer, .draw_to_buffer = draw_mixer,
        .button1_label = "Mute", .button2_label_fn = hint_mixer_button2,
        .button3_label_fn = hint_mixer_button3,
        .shoulder_label_fn = hint_mixer_shoulder,
    },
    [UI_VIEW_SEQ] = {
        .name = "SEQ", .badge_preferred_x = 44,
        .build_and_hash = sig_seq, .draw_to_buffer = draw_seq,
        .button1_label = "Patch", .button2_label = "Pitch", .button3_label = "Menu",
    },
};
