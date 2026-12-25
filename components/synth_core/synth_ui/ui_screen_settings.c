#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_menu_row.h"
#include "synth_ui/ui_turn.h"
#include "sequencer_core.h"
#include "transport_stop.h"
#include "amy_fx.h"

typedef enum {
    SETTING_PRESET_FX = 0,
    SETTING_STOP_MODE,
    SETTING_FADE_LENGTH,
    SETTING_START_MODE,
    SETTING_PHRASE,
    SETTING_BACK,
    SETTING_COUNT
} setting_row_t;

static const char *const STOP_MODE_NAMES[TSTOP_MODE_COUNT] = {
    [TSTOP_LET_RING]            = "RING",
    [TSTOP_CUT]                 = "CUT",
    [TSTOP_CUT_AT_QUARTER_NOTE] = "CUT 1/4",
    [TSTOP_FADE]                = "FADE",
};
static const char *const FADE_LENGTH_NAMES[TSTOP_FADE_COUNT] = {
    [TSTOP_FADE_QUARTER_NOTE] = "1/4",
    [TSTOP_FADE_1_BAR]        = "1 BAR",
    [TSTOP_FADE_2_BARS]       = "2 BAR",
    [TSTOP_FADE_4_BARS]       = "4 BAR",
};

static menu_item_view_t s_rows[SETTING_COUNT];

uint8_t settings_menu_item_count(void)
{
    return SETTING_COUNT;
}

static void set_phrase_row(void)
{
    uint8_t bars = ui_clock_phrase_bars(ui_clock_get_phrase_idx());
    if (bars == 0) menu_row_set(&s_rows[SETTING_PHRASE], "Phrase", "OFF");
    else           menu_row_set(&s_rows[SETTING_PHRASE], "Phrase", "%u BAR", (unsigned)bars);
}

const menu_item_view_t *settings_menu_build_items(void)
{
    menu_row_set(&s_rows[SETTING_PRESET_FX], "Preset FX", amy_fx_patches_may_change_bus_fx ? "ON" : "OFF");
    menu_row_set(&s_rows[SETTING_STOP_MODE], "Stop", "%s", STOP_MODE_NAMES[transport_stop_get_mode()]);
    menu_row_set(&s_rows[SETTING_FADE_LENGTH], "Fade", "%s",
                 FADE_LENGTH_NAMES[transport_stop_get_fade_idx()]);
    menu_row_set(&s_rows[SETTING_START_MODE], "Start",
                 sequencer_core_get_silent_preroll() ? "SILENT" : "TAILS");
    set_phrase_row();
    menu_row_set_action(&s_rows[SETTING_BACK], "< Back");
    return s_rows;
}

bool settings_menu_item_is_value(uint8_t row)
{
    return row < SETTING_BACK;
}

bool settings_menu_item_is_back(uint8_t row)
{
    return row == SETTING_BACK;
}

static void toggle_presets_alter_fx(void)
{
    amy_fx_patches_may_change_bus_fx = !amy_fx_patches_may_change_bus_fx;
    if (!amy_fx_patches_may_change_bus_fx) amy_fx_restore_all_buses();
}

static uint8_t step_choice(uint8_t choice, int direction, int choice_count)
{
    return (uint8_t)ui_wrap_index(choice + direction, choice_count);
}

void settings_menu_edit_value(uint8_t row, int delta)
{
    int direction = ui_turn_direction(delta);
    if (direction == 0) return;
    switch (row) {
        case SETTING_PRESET_FX:
            toggle_presets_alter_fx();
            break;
        case SETTING_STOP_MODE:
            transport_stop_set_mode(
                step_choice((uint8_t)transport_stop_get_mode(), direction, TSTOP_MODE_COUNT));
            break;
        case SETTING_FADE_LENGTH:
            transport_stop_set_fade_idx(
                step_choice(transport_stop_get_fade_idx(), direction, TSTOP_FADE_COUNT));
            break;
        case SETTING_START_MODE:
            sequencer_core_set_silent_preroll(!sequencer_core_get_silent_preroll());
            break;
        case SETTING_PHRASE:
            ui_clock_set_phrase_idx(
                step_choice(ui_clock_get_phrase_idx(), direction, UI_CLOCK_PHRASE_COUNT));
            break;
        default:
            break;
    }
}
