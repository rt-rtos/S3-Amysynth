#include "sdkconfig.h"

#if CONFIG_SYNTH_WIRELESS

#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_menu_row.h"
#include "radio_manager.h"
#include "live_play.h"
#include "patch_names.h"
#include "seq_clamp.h"
#include <stdio.h>

enum {
    WI_BACK = 0,
    WI_BLE_MIDI,
    WI_STATUS,
    WI_SOURCE,
    WI_PATCH,
    WI_GLIDE,
    WI_COUNT
};

static menu_item_view_t s_items[WI_COUNT];

uint8_t wireless_menu_item_count(void)
{
    return WI_COUNT;
}

bool wireless_menu_item_is_back(uint8_t idx)
{
    return idx == WI_BACK;
}

static const char *session_text(radio_state_t state)
{
    switch (state) {
        case RADIO_ACTIVE:     return "ON";
        case RADIO_STARTING:
        case RADIO_STOPPING:   return "..";
        case RADIO_FAILED_RAM: return "NO RAM";
        case RADIO_FAILED_ERR: return "ERR";
        case RADIO_OFF:
        default:               return "OFF";
    }
}

static const char *connection_text(radio_state_t state)
{
    if (state == RADIO_ACTIVE) {
        return radio_manager_connected() ? "connected" : "advertising";
    }
    return state == RADIO_FAILED_RAM ? "free RAM?" : "off";
}

static void format_patch(char *value)
{
    uint16_t patch = live_play_get_patch();
    const char *name = patch_name_for(patch);
    if (name) {
        snprintf(value, MENU_VALUE_LEN, "%s", name);
    } else {
        snprintf(value, MENU_VALUE_LEN, "%u", (unsigned)patch);
    }
}

static void format_glide(char *value)
{
    uint16_t glide_ms = live_play_get_glide_ms();
    if (glide_ms == 0) {
        snprintf(value, MENU_VALUE_LEN, "OFF");
    } else {
        snprintf(value, MENU_VALUE_LEN, "%ums", (unsigned)glide_ms);
    }
}

const menu_item_view_t *wireless_menu_build_items(void)
{
    radio_state_t state = radio_manager_state();

    menu_row_set_action(&s_items[WI_BACK], "< Back");
    menu_row_set(&s_items[WI_BLE_MIDI], "BLE MIDI", "%s", session_text(state));
    menu_row_set(&s_items[WI_STATUS], "Status", "%s", connection_text(state));
    menu_row_set(&s_items[WI_SOURCE], "Source", "%s", live_play_get_wave_group_selected() ? "WAVE" : "PATCH");

    snprintf(s_items[WI_PATCH].label, MENU_LABEL_LEN, "Patch");
    format_patch(s_items[WI_PATCH].value);

    snprintf(s_items[WI_GLIDE].label, MENU_LABEL_LEN, "Glide");
    format_glide(s_items[WI_GLIDE].value);

    return s_items;
}

static void toggle_radio_session(void)
{
    if (radio_manager_state() == RADIO_ACTIVE) {
        radio_manager_request_stop();
    } else {
        radio_manager_request_start();
    }
}

bool wireless_menu_handle_click(uint8_t idx)
{
    bool editing_after_click = false;
    switch (idx) {
        case WI_BLE_MIDI:
            toggle_radio_session();
            break;
        case WI_SOURCE:
            live_play_set_wave_group_selected(!live_play_get_wave_group_selected());
            break;
        case WI_PATCH:
        case WI_GLIDE:
            editing_after_click = !ui_state.menu_editing;
            break;
        default:
            break;
    }
    return editing_after_click;
}

void wireless_menu_edit_value(uint8_t idx, int delta)
{
    if (idx == WI_PATCH) {
        synth_ui_cycle_live_patch(delta);
    } else if (idx == WI_GLIDE) {
        int glide_ms = (int)live_play_get_glide_ms() + delta;
        live_play_set_glide_ms(SEQ_CLAMP_U16(glide_ms, 0, LIVE_PLAY_GLIDE_MAX_MS));
    }
}

#endif
