#include "sdkconfig.h"
#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_turn.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "arp_core.h"
#include "custompatches/drone_core.h"
#include "custompatches/clip_player.h"
#include "quantizer.h"
#include "amy_fx.h"
#include "transport_stop.h"
#if CONFIG_SYNTH_PROJECT_STORE
#include "project_fs.h"
#endif
#if CONFIG_SYNTH_WIRELESS
#include "radio_manager.h"
#endif
#include "esp_log.h"
#include <stdio.h>

#define PITCH_CLASSES      12
#define MIDI_NOTE_C4       60
#define MASTER_VOLUME_STEP 0.05f

static const char *TAG = "synth_ui";

static const bool NOT_EDITING_AFTER_CLICK = false;

typedef enum {
    MENU_PAGE_MAIN = 0,
    MENU_PAGE_LAYER,
    MENU_PAGE_LAYER_UNISON,
    MENU_PAGE_LAYER_PCM,
    MENU_PAGE_FX_HUB,
    MENU_PAGE_FX_BUS,
    MENU_PAGE_DYNAMICS,
    MENU_PAGE_SETTINGS,
    MENU_PAGE_PROJECTS,
    MENU_PAGE_CHORDS,
    MENU_PAGE_BOUNCE,
    MENU_PAGE_PROG_GEN,
    MENU_PAGE_WIRELESS,
    MENU_PAGE_COUNT
} menu_page_id_t;

typedef struct {
    const char             *fixed_title;
    const char             *(*title)(void);
    uint8_t                 (*row_count)(void);
    const menu_item_view_t *(*build_rows)(void);
    bool                    (*row_is_back)(uint8_t row);
    void                    (*go_back)(void);
    bool                    (*click_row)(uint8_t row);
    void                    (*edit_row)(uint8_t row, int delta);
    void                    (*reset)(void);
    bool                     resets_on_reopen;
} menu_page_t;

static const menu_page_t MENU_PAGES[MENU_PAGE_COUNT];

typedef enum {
    MAIN_ROW_TRANSPORT = 0,
#if CONFIG_SYNTH_DEV_MENU
    MAIN_ROW_DEV,
#endif
    MAIN_ROW_LAYER,
    MAIN_ROW_SCREEN_SEQ,
    MAIN_ROW_SCREEN_MIXER,
    MAIN_ROW_SCREEN_ARP,
    MAIN_ROW_SCREEN_DROP,
    MAIN_ROW_SCREEN_DRONE,
    MAIN_ROW_SCREEN_PROG,
#if CONFIG_SYNTH_CUSTOM_FM
    MAIN_ROW_SCREEN_FM,
#endif
#if CONFIG_SYNTH_CUSTOM_WT
    MAIN_ROW_SCREEN_WT,
#endif
    MAIN_ROW_BPM,
    MAIN_ROW_QUANT_ENABLED,
    MAIN_ROW_QUANT_SCALE,
    MAIN_ROW_QUANT_ROOT,
    MAIN_ROW_ARP_ENABLED,
    MAIN_ROW_DRONE_ENABLED,
    MAIN_ROW_DRUM_BANK,
    MAIN_ROW_ADD_LAYER,
    MAIN_ROW_REMOVE_LAYER,
    MAIN_ROW_CHORDS,
    MAIN_ROW_BOUNCE,
    MAIN_ROW_PROG_GEN,
    MAIN_ROW_FX,
    MAIN_ROW_SETTINGS,
#if CONFIG_SYNTH_PROJECT_STORE
    MAIN_ROW_PROJECTS,
#endif
#if CONFIG_SYNTH_WIRELESS
    MAIN_ROW_WIRELESS,
#endif
    MAIN_ROW_VOLUME,
    MAIN_ROW_COUNT
} main_row_t;

static const char *const MAIN_ROW_LABELS[MAIN_ROW_COUNT] = {
    [MAIN_ROW_TRANSPORT]     = "Play",
#if CONFIG_SYNTH_DEV_MENU
    [MAIN_ROW_DEV]           = "DEV",
#endif
    [MAIN_ROW_LAYER]         = "Layer",
    [MAIN_ROW_SCREEN_SEQ]    = "Sequencer",
    [MAIN_ROW_SCREEN_MIXER]  = "Mixer",
    [MAIN_ROW_SCREEN_ARP]    = "Arpeggiator",
    [MAIN_ROW_SCREEN_DROP]   = "Ball Drop",
    [MAIN_ROW_SCREEN_DRONE]  = "Drones",
    [MAIN_ROW_SCREEN_PROG]   = "Progression",
#if CONFIG_SYNTH_CUSTOM_FM
    [MAIN_ROW_SCREEN_FM]     = "FM",
#endif
#if CONFIG_SYNTH_CUSTOM_WT
    [MAIN_ROW_SCREEN_WT]     = "Wavetable",
#endif
    [MAIN_ROW_BPM]           = "BPM",
    [MAIN_ROW_QUANT_ENABLED] = "Quant",
    [MAIN_ROW_QUANT_SCALE]   = "Scale",
    [MAIN_ROW_QUANT_ROOT]    = "Root",
    [MAIN_ROW_ARP_ENABLED]   = "Arp",
    [MAIN_ROW_DRONE_ENABLED] = "Drone",
    [MAIN_ROW_DRUM_BANK]     = "Drum Bank",
    [MAIN_ROW_ADD_LAYER]     = "Add Layer",
    [MAIN_ROW_REMOVE_LAYER]  = "Del Layer",
    [MAIN_ROW_CHORDS]        = "Chords",
    [MAIN_ROW_BOUNCE]        = "Bounce",
    [MAIN_ROW_PROG_GEN]      = "Prog Gen",
    [MAIN_ROW_FX]            = "FX",
    [MAIN_ROW_SETTINGS]      = "Settings",
#if CONFIG_SYNTH_PROJECT_STORE
    [MAIN_ROW_PROJECTS]      = "Projects",
#endif
#if CONFIG_SYNTH_WIRELESS
    [MAIN_ROW_WIRELESS]      = "Wireless",
#endif
    [MAIN_ROW_VOLUME]        = "Volume",
};

static menu_page_id_t   s_page = MENU_PAGE_MAIN;
static uint8_t          s_parked_main_cursor   = 0;
static uint8_t          s_parked_fx_hub_cursor = 0;
static menu_item_view_t s_main_rows[MAIN_ROW_COUNT];

static bool editing_after_click(bool row_has_value)
{
    return row_has_value ? !ui_state.menu_editing : ui_state.menu_editing;
}

static void show_page(menu_page_id_t page, uint8_t cursor)
{
    s_page = page;
    ui_state.menu_cursor  = cursor;
    ui_state.menu_editing = false;
}

static void open_page(menu_page_id_t page)
{
    show_page(page, 0);
    if (MENU_PAGES[page].reset) MENU_PAGES[page].reset();
}

static void open_page_from_main(menu_page_id_t page)
{
    s_parked_main_cursor = ui_state.menu_cursor;
    open_page(page);
}

static void open_page_from_fx_hub(menu_page_id_t page)
{
    s_parked_fx_hub_cursor = ui_state.menu_cursor;
    open_page(page);
}

static void return_to_main(void)
{
    show_page(MENU_PAGE_MAIN, s_parked_main_cursor);
}

static void return_to_fx_hub(void)
{
    show_page(MENU_PAGE_FX_HUB, s_parked_fx_hub_cursor);
}

static bool on_layer_sub_page(void)
{
    return s_page == MENU_PAGE_LAYER_UNISON || s_page == MENU_PAGE_LAYER_PCM;
}

static void return_to_layer_page(void)
{
    layer_item_id_t row = (s_page == MENU_PAGE_LAYER_UNISON) ? LM_UNISON : LM_PCM;
    show_page(MENU_PAGE_LAYER, layermenu_menu_row_index(row));
}

static bool layer_page_was_opened_from_wireless(void)
{
    return layermenu_menu_voice_target() == VT_LIVE;
}

static void leave_layer_page(void)
{
    if (layer_page_was_opened_from_wireless()) open_page(MENU_PAGE_WIRELESS);
    else                                       return_to_main();
}

static void clamp_cursor_to_layer_rows(void)
{
    if (s_page == MENU_PAGE_LAYER) layermenu_menu_clamp_cursor();
}

static uint8_t main_row_count(void)
{
    return MAIN_ROW_COUNT;
}

static const char *transport_label(void)
{
    if (!ui_state.playing) return "Play";
    return transport_stop_is_armed() ? "Stop.." : "Stop";
}

static const char *on_off(bool on)
{
    return on ? "ON" : "OFF";
}

static const char *quantizer_scale_name(void)
{
    const quantizer_scale_t *scale = quantizer_get_scale(sequencer_core_get_quantizer_scale());
    return scale ? scale->name : "?";
}

static unsigned loaded_clip_count(void)
{
    unsigned loaded = 0;
    for (uint8_t slot = 0; slot < CLIP_SLOT_COUNT; slot++) {
        if (clip_player_slot_state(slot) == CLIP_SLOT_ALLOCATED) loaded++;
    }
    return loaded;
}

static void set_main_value(main_row_t row, const char *text)
{
    snprintf(s_main_rows[row].value, MENU_VALUE_LEN, "%s", text);
}

static void set_main_value_of_total(main_row_t row, unsigned count, unsigned total)
{
    snprintf(s_main_rows[row].value, MENU_VALUE_LEN, "%u/%u", count, total);
}

static void set_remove_layer_value(void)
{
    uint8_t layer = ui_state.active_layer_idx;
    bool is_removable = layer > 0 && ui_state.num_layers > 1;
    if (is_removable)
        snprintf(s_main_rows[MAIN_ROW_REMOVE_LAYER].value, MENU_VALUE_LEN, "L%u",
                 (unsigned)(layer + 1));
    else
        set_main_value(MAIN_ROW_REMOVE_LAYER, "--");
}

static const menu_item_view_t *build_main_rows(void)
{
    for (int row = 0; row < MAIN_ROW_COUNT; row++) {
        snprintf(s_main_rows[row].label, MENU_LABEL_LEN, "%s", MAIN_ROW_LABELS[row]);
        s_main_rows[row].value[0] = '\0';
    }
    snprintf(s_main_rows[MAIN_ROW_TRANSPORT].label, MENU_LABEL_LEN, "%s", transport_label());

    snprintf(s_main_rows[MAIN_ROW_BPM].value, MENU_VALUE_LEN, "%u", (unsigned)seq_get_bpm());
    set_main_value(MAIN_ROW_QUANT_ENABLED, on_off(sequencer_core_get_quantizer_enabled()));
    set_main_value(MAIN_ROW_QUANT_SCALE, quantizer_scale_name());
    set_main_value(MAIN_ROW_QUANT_ROOT,
                   chord_root_name(sequencer_core_get_quantizer_root_note() % PITCH_CLASSES));
    set_main_value(MAIN_ROW_ARP_ENABLED, on_off(arp_get_enabled()));
    set_main_value(MAIN_ROW_DRONE_ENABLED, on_off(drone_get_enabled()));
    set_main_value(MAIN_ROW_DRUM_BANK,
                   sequencer_core_drum_source_name(sequencer_core_get_drum_source()));
    set_main_value_of_total(MAIN_ROW_ADD_LAYER, ui_state.num_layers, SEQ_MAX_LAYERS);
    set_remove_layer_value();
    set_main_value(MAIN_ROW_LAYER, ">");
    set_main_value_of_total(MAIN_ROW_CHORDS, seq_chords_defined_count(), SEQ_CHORD_SLOTS);
    set_main_value_of_total(MAIN_ROW_BOUNCE, loaded_clip_count(), CLIP_SLOT_COUNT);
    set_main_value(MAIN_ROW_PROG_GEN, ">");
    set_main_value(MAIN_ROW_FX, ">");
    set_main_value(MAIN_ROW_SETTINGS, ">");
#if CONFIG_SYNTH_PROJECT_STORE
    set_main_value(MAIN_ROW_PROJECTS, project_fs_ok() ? ">" : "ERR");
#endif
#if CONFIG_SYNTH_WIRELESS
    set_main_value(MAIN_ROW_WIRELESS, radio_manager_state() == RADIO_ACTIVE ? "ON" : ">");
#endif
    snprintf(s_main_rows[MAIN_ROW_VOLUME].value, MENU_VALUE_LEN, "%.0f%%",
             (double)(amy_fx_get_master_volume() * 100.0f));
    return s_main_rows;
}

static bool main_row_has_value(uint8_t row)
{
    switch (row) {
        case MAIN_ROW_BPM:
        case MAIN_ROW_QUANT_ENABLED:
        case MAIN_ROW_QUANT_SCALE:
        case MAIN_ROW_QUANT_ROOT:
        case MAIN_ROW_ARP_ENABLED:
        case MAIN_ROW_DRONE_ENABLED:
        case MAIN_ROW_DRUM_BANK:
        case MAIN_ROW_VOLUME:
            return true;
        default:
            return false;
    }
}

static void step_quantizer_scale(int direction)
{
    int scale = (int)sequencer_core_get_quantizer_scale() + direction;
    sequencer_core_set_quantizer_scale((uint8_t)ui_wrap_index(scale, QUANTIZER_SCALE_COUNT));
}

static void step_quantizer_root(int semitones)
{
    int pitch_class = (int)sequencer_core_get_quantizer_root_note() % PITCH_CLASSES + semitones;
    sequencer_core_set_quantizer_root_note(
        (uint8_t)(MIDI_NOTE_C4 + ui_wrap_index(pitch_class, PITCH_CLASSES)));
}

static void mirror_drum_presets_from_core(void)
{
    for (uint8_t layer = 0; layer < ui_state.num_layers; layer++) {
        if (ui_state.layers[layer].type != SEQ_LAYER_DRUM) continue;
        for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
            ui_state.layers[layer].track_pcm_preset[track] =
                sequencer_core_get_drum_pcm_preset(layer, track);
        }
    }
}

static void step_drum_bank(int direction)
{
    int bank = (int)sequencer_core_get_drum_source() + direction;
    sequencer_core_set_drum_source(
        (uint8_t)ui_wrap_index(bank, (int)sequencer_core_drum_source_count()));
    mirror_drum_presets_from_core();
}

static void edit_main_row(uint8_t row, int delta)
{
    int direction = ui_turn_direction(delta);
    if (direction == 0) return;
    switch (row) {
        case MAIN_ROW_BPM:
            synth_ui_set_bpm((uint16_t)((int)seq_get_bpm() + delta));
            break;
        case MAIN_ROW_QUANT_ENABLED:
            sequencer_core_set_quantizer_enabled(!sequencer_core_get_quantizer_enabled());
            break;
        case MAIN_ROW_QUANT_SCALE:
            step_quantizer_scale(direction);
            break;
        case MAIN_ROW_QUANT_ROOT:
            step_quantizer_root(delta);
            break;
        case MAIN_ROW_ARP_ENABLED:
            arp_set_enabled(!arp_get_enabled());
            break;
        case MAIN_ROW_DRONE_ENABLED:
            drone_set_enabled(!drone_get_enabled());
            break;
        case MAIN_ROW_DRUM_BANK:
            step_drum_bank(direction);
            break;
        case MAIN_ROW_VOLUME:
            amy_fx_set_master_volume(amy_fx_get_master_volume()
                                     + (float)direction * MASTER_VOLUME_STEP);
            break;
        default:
            break;
    }
}

static void close_menu_to_screen(ui_mode_t screen)
{
    ui_state.ui_mode   = screen;
    ui_state.menu_open = false;
}

static void run_main_row(uint8_t row)
{
    switch (row) {
        case MAIN_ROW_TRANSPORT:    synth_ui_toggle_playing(); break;

        case MAIN_ROW_SCREEN_SEQ:   close_menu_to_screen(UI_MODE_SEQUENCER); break;
        case MAIN_ROW_SCREEN_MIXER: close_menu_to_screen(UI_MODE_MIXER); break;
        case MAIN_ROW_SCREEN_ARP:   close_menu_to_screen(UI_MODE_ARP); break;
        case MAIN_ROW_SCREEN_DROP:  close_menu_to_screen(UI_MODE_DROP); break;
        case MAIN_ROW_SCREEN_DRONE: close_menu_to_screen(UI_MODE_DRONE); break;
        case MAIN_ROW_SCREEN_PROG:  close_menu_to_screen(UI_MODE_PROG); break;
#if CONFIG_SYNTH_DEV_MENU
        case MAIN_ROW_DEV:          close_menu_to_screen(UI_MODE_DEV); break;
#endif
#if CONFIG_SYNTH_CUSTOM_FM
        case MAIN_ROW_SCREEN_FM:    close_menu_to_screen(UI_MODE_FM); break;
#endif
#if CONFIG_SYNTH_CUSTOM_WT
        case MAIN_ROW_SCREEN_WT:    close_menu_to_screen(UI_MODE_WT); break;
#endif

        case MAIN_ROW_ADD_LAYER:
            if (ui_state.num_layers < SEQ_MAX_LAYERS) synth_ui_request_add_layer();
            ui_state.menu_open = false;
            break;
        case MAIN_ROW_REMOVE_LAYER:
            synth_ui_request_delete_active_layer();
            ui_state.menu_open = false;
            break;

        case MAIN_ROW_LAYER:
            layermenu_menu_set_voice_target(VT_SELECTED_TRACK);
            open_page_from_main(MENU_PAGE_LAYER);
            break;
        case MAIN_ROW_CHORDS:       open_page_from_main(MENU_PAGE_CHORDS); break;
        case MAIN_ROW_BOUNCE:       open_page_from_main(MENU_PAGE_BOUNCE); break;
        case MAIN_ROW_PROG_GEN:     open_page_from_main(MENU_PAGE_PROG_GEN); break;
        case MAIN_ROW_FX:           open_page_from_main(MENU_PAGE_FX_HUB); break;
        case MAIN_ROW_SETTINGS:     open_page_from_main(MENU_PAGE_SETTINGS); break;
#if CONFIG_SYNTH_PROJECT_STORE
        case MAIN_ROW_PROJECTS:     open_page_from_main(MENU_PAGE_PROJECTS); break;
#endif
#if CONFIG_SYNTH_WIRELESS
        case MAIN_ROW_WIRELESS:     open_page_from_main(MENU_PAGE_WIRELESS); break;
#endif
        default:
            break;
    }
}

static bool click_main_row(uint8_t row)
{
    if (main_row_has_value(row)) return !ui_state.menu_editing;
    run_main_row(row);
    return NOT_EDITING_AFTER_CLICK;
}

static bool click_layer_row(uint8_t row)
{
    if (row == layermenu_menu_row_index(LM_UNISON)) {
        open_page(MENU_PAGE_LAYER_UNISON);
        return NOT_EDITING_AFTER_CLICK;
    }
    if (row == layermenu_menu_row_index(LM_PCM)) {
        open_page(MENU_PAGE_LAYER_PCM);
        return NOT_EDITING_AFTER_CLICK;
    }
    return layermenu_menu_handle_click(row);
}

static bool click_fx_hub_row(uint8_t row)
{
    uint8_t bus;
    if (fxhub_item_is_dynamics(row)) {
        open_page_from_fx_hub(MENU_PAGE_DYNAMICS);
    } else if (fxhub_item_is_bus(row, &bus)) {
        fx_menu_set_bus(bus);
        open_page_from_fx_hub(MENU_PAGE_FX_BUS);
    }
    return ui_state.menu_editing;
}

static bool click_fx_bus_row(uint8_t row)
{
    return editing_after_click(fx_menu_item_is_value(row));
}

static bool click_dynamics_row(uint8_t row)
{
    if (dynamics_menu_item_is_duck_shape(row)) synth_ui_duck_open();
    return editing_after_click(dynamics_menu_item_is_value(row));
}

static bool click_settings_row(uint8_t row)
{
    return editing_after_click(settings_menu_item_is_value(row));
}

static const menu_page_t MENU_PAGES[MENU_PAGE_COUNT] = {
    [MENU_PAGE_MAIN] = {
        .fixed_title = "MENU",
        .row_count   = main_row_count,
        .build_rows  = build_main_rows,
        .click_row   = click_main_row,
        .edit_row    = edit_main_row,
    },
    [MENU_PAGE_LAYER] = {
        .title            = layermenu_menu_title,
        .row_count        = layermenu_menu_item_count,
        .build_rows       = layermenu_menu_build_items,
        .row_is_back      = layermenu_menu_item_is_back,
        .go_back          = leave_layer_page,
        .click_row        = click_layer_row,
        .edit_row         = layermenu_menu_edit_value,
        .reset            = layermenu_menu_clamp_selected_track,
        .resets_on_reopen = true,
    },
    [MENU_PAGE_LAYER_UNISON] = {
        .title       = layer_uni_menu_title,
        .row_count   = layer_uni_menu_item_count,
        .build_rows  = layer_uni_menu_build_items,
        .row_is_back = layer_uni_menu_item_is_back,
        .go_back     = return_to_layer_page,
        .click_row   = layer_uni_menu_handle_click,
        .edit_row    = layer_uni_menu_edit_value,
    },
    [MENU_PAGE_LAYER_PCM] = {
        .title       = layer_pcm_menu_title,
        .row_count   = layer_pcm_menu_item_count,
        .build_rows  = layer_pcm_menu_build_items,
        .row_is_back = layer_pcm_menu_item_is_back,
        .go_back     = return_to_layer_page,
        .click_row   = layer_pcm_menu_handle_click,
        .edit_row    = layer_pcm_menu_edit_value,
    },
    [MENU_PAGE_FX_HUB] = {
        .fixed_title = "GLOBAL FX",
        .row_count   = fxhub_item_count,
        .build_rows  = fxhub_build_items,
        .row_is_back = fxhub_item_is_back,
        .go_back     = return_to_main,
        .click_row   = click_fx_hub_row,
    },
    [MENU_PAGE_FX_BUS] = {
        .title       = fx_menu_title,
        .row_count   = fx_menu_item_count,
        .build_rows  = fx_menu_build_items,
        .row_is_back = fx_menu_item_is_back,
        .go_back     = return_to_fx_hub,
        .click_row   = click_fx_bus_row,
        .edit_row    = fx_menu_edit_value,
    },
    [MENU_PAGE_DYNAMICS] = {
        .fixed_title = "DYNAMICS",
        .row_count   = dynamics_menu_item_count,
        .build_rows  = dynamics_menu_build_items,
        .row_is_back = dynamics_menu_item_is_back,
        .go_back     = return_to_fx_hub,
        .click_row   = click_dynamics_row,
        .edit_row    = dynamics_menu_edit_value,
    },
    [MENU_PAGE_SETTINGS] = {
        .fixed_title = "SETTINGS",
        .row_count   = settings_menu_item_count,
        .build_rows  = settings_menu_build_items,
        .row_is_back = settings_menu_item_is_back,
        .go_back     = return_to_main,
        .click_row   = click_settings_row,
        .edit_row    = settings_menu_edit_value,
    },
#if CONFIG_SYNTH_PROJECT_STORE
    [MENU_PAGE_PROJECTS] = {
        .fixed_title      = "PROJECTS",
        .row_count        = projects_menu_item_count,
        .build_rows       = projects_menu_build_items,
        .row_is_back      = projects_menu_item_is_back,
        .go_back          = return_to_main,
        .click_row        = projects_menu_handle_click,
        .edit_row         = projects_menu_edit_value,
        .reset            = projects_menu_reset,
        .resets_on_reopen = true,
    },
#endif
    [MENU_PAGE_CHORDS] = {
        .title       = chords_menu_title,
        .row_count   = chords_menu_item_count,
        .build_rows  = chords_menu_build_items,
        .row_is_back = chords_menu_item_is_back,
        .go_back     = return_to_main,
        .click_row   = chords_menu_handle_click,
        .edit_row    = chords_menu_edit_value,
        .reset       = chords_menu_reset,
    },
    [MENU_PAGE_BOUNCE] = {
        .title       = bounce_menu_title,
        .row_count   = bounce_menu_item_count,
        .build_rows  = bounce_menu_build_items,
        .row_is_back = bounce_menu_item_is_back,
        .go_back     = return_to_main,
        .click_row   = bounce_menu_handle_click,
        .edit_row    = bounce_menu_edit_value,
        .reset       = bounce_menu_reset,
    },
    [MENU_PAGE_PROG_GEN] = {
        .title       = proggen_menu_title,
        .row_count   = proggen_menu_item_count,
        .build_rows  = proggen_menu_build_items,
        .row_is_back = proggen_menu_item_is_back,
        .go_back     = return_to_main,
        .click_row   = proggen_menu_handle_click,
        .edit_row    = proggen_menu_edit_value,
    },
#if CONFIG_SYNTH_WIRELESS
    [MENU_PAGE_WIRELESS] = {
        .fixed_title = "WIRELESS",
        .row_count   = wireless_menu_item_count,
        .build_rows  = wireless_menu_build_items,
        .row_is_back = wireless_menu_item_is_back,
        .go_back     = return_to_main,
        .click_row   = wireless_menu_handle_click,
        .edit_row    = wireless_menu_edit_value,
    },
#endif
};

const char *menu_page_title(void)
{
    const menu_page_t *page = &MENU_PAGES[s_page];
    return page->title ? page->title() : page->fixed_title;
}

bool menu_bounce_page_open(void)
{
    return ui_state.menu_open && s_page == MENU_PAGE_BOUNCE;
}

bool synth_ui_wireless_page_is_open(void)
{
    return ui_state.menu_open && s_page == MENU_PAGE_WIRELESS;
}

void menu_build_view(menu_view_t *out)
{
    const menu_page_t *page = &MENU_PAGES[s_page];
    out->items   = page->build_rows();
    out->count   = page->row_count();
    out->cursor  = ui_state.menu_cursor;
    out->editing = ui_state.menu_editing;

    bool is_layer_page = page == &MENU_PAGES[MENU_PAGE_LAYER];
    bool cursor_row_vanished = out->cursor >= out->count;
    if (is_layer_page && cursor_row_vanished) out->cursor = (uint8_t)(out->count - 1u);
}

uint32_t menu_view_build_and_hash(menu_view_t *out)
{
    menu_build_view(out);
    uint32_t hash = FNV1A_OFFSET;
    hash = FNV1A_VALUE(hash, out->cursor);
    hash = FNV1A_VALUE(hash, out->editing);
    for (uint8_t row = 0; row < out->count; row++) {
        hash = FNV1A_VALUE(hash, out->items[row].label);
        hash = FNV1A_VALUE(hash, out->items[row].value);
    }
    return hash;
}

static void refresh_reopened_page(void)
{
    if (on_layer_sub_page()) {
        layermenu_menu_clamp_selected_track();
        return_to_layer_page();
    } else if (MENU_PAGES[s_page].resets_on_reopen) {
        MENU_PAGES[s_page].reset();
    }
    uint8_t row_count = MENU_PAGES[s_page].row_count();
    if (ui_state.menu_cursor >= row_count) ui_state.menu_cursor = (uint8_t)(row_count - 1);
}

void synth_ui_menu_toggle(void)
{
    if (synth_ui_adsr_is_active()) return;
    ui_state.menu_open    = !ui_state.menu_open;
    ui_state.menu_editing = false;
    if (ui_state.menu_open) refresh_reopened_page();
    ui_force_redraw = true;
    ESP_LOGI(TAG, "menu %s", ui_state.menu_open ? "open" : "closed");
}

bool synth_ui_menu_is_active(void)
{
    return ui_state.menu_open;
}

bool synth_ui_menu_rename_active(void)
{
#if CONFIG_SYNTH_PROJECT_STORE
    return ui_state.menu_open && s_page == MENU_PAGE_PROJECTS && projects_menu_is_renaming();
#else
    return false;
#endif
}

void synth_ui_menu_rename_save(void)
{
#if CONFIG_SYNTH_PROJECT_STORE
    if (synth_ui_menu_rename_active()) projects_menu_rename_commit();
#endif
}

void synth_ui_menu_rename_discard(void)
{
#if CONFIG_SYNTH_PROJECT_STORE
    if (synth_ui_menu_rename_active()) projects_menu_rename_cancel();
#endif
}

bool menu_on_sub_page(void)
{
    return ui_state.menu_open && s_page != MENU_PAGE_MAIN;
}

bool synth_ui_menu_go_main(void)
{
    if (!menu_on_sub_page()) return false;
    return_to_main();
    ui_force_redraw = true;
    return true;
}

static voice_target_kind_t voice_target_of_screen(ui_mode_t screen)
{
    switch (screen) {
        case UI_MODE_ARP:   return VT_ARP;
        case UI_MODE_DROP:  return VT_DROP;
        case UI_MODE_DRONE: return VT_DRONE;
        default:            return VT_SELECTED_TRACK;
    }
}

static layer_item_id_t layer_page_landing_row(voice_target_kind_t kind)
{
    switch (kind) {
        case VT_SELECTED_TRACK: return LM_GATE;
        case VT_DRONE:          return LM_UNISON;
        default:                return LM_LEVEL;
    }
}

static void land_on_layer_page(voice_target_kind_t kind)
{
    layermenu_menu_set_voice_target(kind);
    show_page(MENU_PAGE_LAYER, layermenu_menu_row_index(layer_page_landing_row(kind)));
}

static void open_menu_on_layer_page(void)
{
    voice_target_kind_t kind = voice_target_of_screen(ui_state.ui_mode);
    bool was_closed_on_it = s_page == MENU_PAGE_LAYER && layermenu_menu_voice_target() == kind;
    if (!was_closed_on_it) {
        s_parked_main_cursor = MAIN_ROW_LAYER;
        land_on_layer_page(kind);
    }
    synth_ui_menu_toggle();
}

static void open_layer_page_from_wireless(void)
{
    land_on_layer_page(VT_LIVE);
    ui_force_redraw = true;
}

void synth_ui_menu_toggle_layer_page(void)
{
    if (!ui_state.menu_open) {
        if (!synth_ui_adsr_is_active()) open_menu_on_layer_page();
    } else if (s_page == MENU_PAGE_LAYER) {
        synth_ui_menu_toggle();
    } else if (s_page == MENU_PAGE_WIRELESS) {
        open_layer_page_from_wireless();
    }
}

bool synth_ui_menu_handle_encoder(long delta)
{
    if (!ui_state.menu_open) return false;
    if (delta == 0) return true;

    const menu_page_t *page = &MENU_PAGES[s_page];
    if (!ui_state.menu_editing) {
        ui_state.menu_cursor =
            (uint8_t)ui_wrap_index((int)ui_state.menu_cursor + (int)delta, page->row_count());
    } else if (page->edit_row) {
        page->edit_row(ui_state.menu_cursor, (int)delta);
    }
    ui_force_redraw = true;
    return true;
}

bool synth_ui_menu_handle_button(void)
{
    if (!ui_state.menu_open) return false;

    clamp_cursor_to_layer_rows();
    const menu_page_t *page = &MENU_PAGES[s_page];
    uint8_t row = ui_state.menu_cursor;
    if (page->row_is_back && page->row_is_back(row)) page->go_back();
    else                                             ui_state.menu_editing = page->click_row(row);
    clamp_cursor_to_layer_rows();

    ui_force_redraw = true;
    return true;
}
