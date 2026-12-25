#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_menu_row.h"
#include "bus_dyn.h"
#include "amy_fx.h"
#include "fx_bus.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#define ARRAY_COUNT(array) ((int)(sizeof(array) / sizeof((array)[0])))

#define LIM_CEILING_STEP_X10DB 5
#define LIM_RELEASE_STEP_MS    10
#define ENV_HOLD_STEP_MS       10

typedef enum {
    DYN_DUCK = 0,
    DYN_DUCK_MODE,
    DYN_DUCK_SRC,
    DYN_DUCK_SHAPE,
    DYN_DUCK_DEPTH,
    DYN_DUCK_ENV_FIRST,
    DYN_DUCK_ENV_LAST = DYN_DUCK_ENV_FIRST + DYN_ENV_ROW_COUNT - 1,
    DYN_DUCK_MAIN,
    DYN_DUCK_DRONES,
    DYN_DUCK_CLIPS,
    DYN_DUCK_VEL,
    DYN_LIM,
    DYN_LIM_CEILING,
    DYN_LIM_RELEASE,
    DYN_LIM_LOOKAHEAD,
    DYN_BACK,
    DYN_COUNT
} dyn_item_id_t;

static menu_item_view_t s_items[DYN_COUNT];

static const char *on_off(bool on)
{
    return on ? "ON" : "OFF";
}

static int duck_value(bus_dyn_duck_field_t field)
{
    return (int)bus_dyn_get_duck(field);
}

static int lim_value(bus_dyn_lim_field_t field)
{
    return (int)bus_dyn_get_lim(field);
}

static uint8_t ducked_bus_of_row(dyn_item_id_t row)
{
    switch (row) {
        case DYN_DUCK_MAIN:   return FX_BUS_MAIN;
        case DYN_DUCK_DRONES: return fx_group_own_bus(FX_GROUP_DRONES);
        default:              return FX_BUS_CLIPS;
    }
}

static bool is_duck_env_row(uint8_t idx)
{
    return idx >= DYN_DUCK_ENV_FIRST && idx <= DYN_DUCK_ENV_LAST;
}

static dyn_env_row_t duck_env_row(uint8_t idx)
{
    return (dyn_env_row_t)(idx - DYN_DUCK_ENV_FIRST);
}

static const char *duck_status(void)
{
    if (!duck_value(BUS_DYN_DUCK_ON)) return "OFF";
    if (!bus_dyn_duck_hit_signal_available()) return "No Key";
    if (bus_dyn_duck_lacks_drums_bus()) return "Needs Split";
    return "ON";
}

static void build_ducked_bus_rows(const char *mode_name)
{
    int ducked_buses = duck_value(BUS_DYN_DUCK_MASK);
    for (dyn_item_id_t row = DYN_DUCK_MAIN; row <= DYN_DUCK_CLIPS; row++) {
        uint8_t bus = ducked_bus_of_row(row);
        char label[MENU_LABEL_LEN];
        snprintf(label, sizeof label, "%s %s", mode_name, fx_bus_label(bus));
        menu_row_set(&s_items[row], label, "%s", on_off(ducked_buses & (1 << bus)));
    }
}

static void build_duck_rows(void)
{
    static const char *const k_env_labels[DYN_ENV_ROW_COUNT] = {
        [DYN_ENV_ROW_ATTACK]   = "Attack",
        [DYN_ENV_ROW_HOLD]     = "Hold",
        [DYN_ENV_ROW_REL_MODE] = "Rel Mode",
        [DYN_ENV_ROW_REL_NOTE] = "Rel Note",
        [DYN_ENV_ROW_RELEASE]  = "Release",
    };
    const char *mode_name = duck_value(BUS_DYN_DUCK_MODE) == BUS_DYN_DUCK_MODE_GATE ? "Gate" : "Duck";
    char source_label[MENU_LABEL_LEN];
    snprintf(source_label, sizeof source_label, "%s Src", mode_name);

    menu_row_set(&s_items[DYN_DUCK], mode_name, "%s", duck_status());
    menu_row_set(&s_items[DYN_DUCK_MODE], "Mode", "%s", mode_name);
    menu_row_set(&s_items[DYN_DUCK_SRC], source_label, "Trk %d", duck_value(BUS_DYN_DUCK_SRC) + 1);
    menu_row_set(&s_items[DYN_DUCK_SHAPE], "Shape", ">");
    menu_row_set(&s_items[DYN_DUCK_DEPTH], "Depth", "%d dB", duck_value(BUS_DYN_DUCK_DEPTH_DB));
    dyn_env_rows_build(BUS_DYN_ENV_DUCK, k_env_labels, &s_items[DYN_DUCK_ENV_FIRST]);
    build_ducked_bus_rows(mode_name);
    menu_row_set(&s_items[DYN_DUCK_VEL], "Vel", "%s", on_off(duck_value(BUS_DYN_DUCK_FOLLOWS_VELOCITY)));
}

static void build_limiter_rows(void)
{
    int reduction_x10db = (int)bus_dyn_lim_gain_reduction_x10db();
    menu_item_view_t *limiter_row = &s_items[DYN_LIM];
    if (!lim_value(BUS_DYN_LIM_ON))
        menu_row_set(limiter_row, "Limiter", "OFF");
    else if (!bus_dyn_lim_available())
        menu_row_set(limiter_row, "Limiter", "No RAM");
    else if (reduction_x10db > 0)
        menu_row_set(limiter_row, "Limiter", "ON -%d.%d dB", reduction_x10db / 10, reduction_x10db % 10);
    else
        menu_row_set(limiter_row, "Limiter", "ON");

    int ceiling_x10db = lim_value(BUS_DYN_LIM_CEILING_X10DB);
    menu_row_set(&s_items[DYN_LIM_CEILING], "Ceiling", "%s%d.%d dB", ceiling_x10db < 0 ? "-" : "",
                 abs(ceiling_x10db) / 10, abs(ceiling_x10db) % 10);
    menu_row_set(&s_items[DYN_LIM_RELEASE], "Lim Release", "%d ms", lim_value(BUS_DYN_LIM_RELEASE_MS));
    menu_row_set(&s_items[DYN_LIM_LOOKAHEAD], "Lookahead", "%s", on_off(lim_value(BUS_DYN_LIM_LOOKAHEAD)));
}

uint8_t dynamics_menu_item_count(void)
{
    return DYN_COUNT;
}

const menu_item_view_t *dynamics_menu_build_items(void)
{
    build_duck_rows();
    build_limiter_rows();
    menu_row_set_action(&s_items[DYN_BACK], "< Back");
    return s_items;
}

bool dynamics_menu_item_is_value(uint8_t idx)
{
    if (is_duck_env_row(idx)) return dyn_env_row_is_value(BUS_DYN_ENV_DUCK, duck_env_row(idx));
    return idx < DYN_BACK && idx != DYN_DUCK_SHAPE;
}

bool dynamics_menu_item_is_duck_shape(uint8_t idx)
{
    return idx == DYN_DUCK_SHAPE;
}

bool dynamics_menu_item_is_back(uint8_t idx)
{
    return idx == DYN_BACK;
}

static void step_duck(bus_dyn_duck_field_t field, int change)
{
    bus_dyn_set_duck(field, bus_dyn_get_duck(field) + change);
}

static void toggle_duck(bus_dyn_duck_field_t field)
{
    bus_dyn_set_duck(field, !bus_dyn_get_duck(field));
}

static void step_lim(bus_dyn_lim_field_t field, int change)
{
    bus_dyn_set_lim(field, bus_dyn_get_lim(field) + change);
}

static void toggle_lim(bus_dyn_lim_field_t field)
{
    bus_dyn_set_lim(field, !bus_dyn_get_lim(field));
}

static void toggle_ducked_bus(uint8_t bus)
{
    bus_dyn_set_duck(BUS_DYN_DUCK_MASK, bus_dyn_get_duck(BUS_DYN_DUCK_MASK) ^ (1 << bus));
}

void dynamics_menu_edit_value(uint8_t idx, int delta)
{
    if (delta == 0) return;
    int dir = (delta > 0) ? 1 : -1;

    if (is_duck_env_row(idx)) {
        dyn_env_row_edit(BUS_DYN_ENV_DUCK, duck_env_row(idx), dir);
        return;
    }

    switch ((dyn_item_id_t)idx) {
        case DYN_DUCK:
            toggle_duck(BUS_DYN_DUCK_ON);
            if (bus_dyn_duck_lacks_drums_bus()) amy_fx_set_bus_split(FX_GROUP_DRUMS, true);
            break;
        case DYN_DUCK_MODE:  toggle_duck(BUS_DYN_DUCK_MODE); break;
        case DYN_DUCK_SRC:   step_duck(BUS_DYN_DUCK_SRC, dir); break;
        case DYN_DUCK_DEPTH: step_duck(BUS_DYN_DUCK_DEPTH_DB, dir); break;
        case DYN_DUCK_MAIN:
        case DYN_DUCK_DRONES:
        case DYN_DUCK_CLIPS:
            toggle_ducked_bus(ducked_bus_of_row((dyn_item_id_t)idx));
            break;
        case DYN_DUCK_VEL:      toggle_duck(BUS_DYN_DUCK_FOLLOWS_VELOCITY); break;
        case DYN_LIM:           toggle_lim(BUS_DYN_LIM_ON); break;
        case DYN_LIM_CEILING:   step_lim(BUS_DYN_LIM_CEILING_X10DB, dir * LIM_CEILING_STEP_X10DB); break;
        case DYN_LIM_RELEASE:   step_lim(BUS_DYN_LIM_RELEASE_MS, dir * LIM_RELEASE_STEP_MS); break;
        case DYN_LIM_LOOKAHEAD: toggle_lim(BUS_DYN_LIM_LOOKAHEAD); break;
        default:
            break;
    }
}

static const ui_step_tier_t k_attack_x10ms_tiers[] = { { 20, 1 }, { 100, 5 }, { INT_MAX, 10 } };
static const ui_step_tier_t k_release_ms_tiers[] = { { 200, 10 }, { 1000, 50 }, { INT_MAX, 100 } };

static bool release_is_synced(uint8_t env_owner)
{
    return bus_dyn_get_env(env_owner, BUS_DYN_ENV_REL_SYNC) != 0;
}

void dyn_env_rows_build(uint8_t env_owner, const char *const labels[DYN_ENV_ROW_COUNT],
                        menu_item_view_t *rows)
{
    bool synced = release_is_synced(env_owner);
    int attack_x10ms = (int)bus_dyn_get_env(env_owner, BUS_DYN_ENV_ATTACK_X10MS);
    int hold_ms = (int)bus_dyn_get_env(env_owner, BUS_DYN_ENV_HOLD_MS);
    note_div_t release_note = (note_div_t)bus_dyn_get_env(env_owner, BUS_DYN_ENV_REL_DIV);
    int release_ms = (int)bus_dyn_env_release_in_force_ms(env_owner);

    menu_row_set(&rows[DYN_ENV_ROW_ATTACK], labels[DYN_ENV_ROW_ATTACK], "%d.%d ms",
                 attack_x10ms / 10, attack_x10ms % 10);
    menu_row_set(&rows[DYN_ENV_ROW_HOLD], labels[DYN_ENV_ROW_HOLD], "%d ms", hold_ms);
    menu_row_set(&rows[DYN_ENV_ROW_REL_MODE], labels[DYN_ENV_ROW_REL_MODE], "%s", synced ? "Sync" : "Free");
    menu_row_set_sync_note(&rows[DYN_ENV_ROW_REL_NOTE], labels[DYN_ENV_ROW_REL_NOTE], release_note,
                           synced, BUS_DYN_ENV_RELEASE_MAX_MS);
    menu_row_set(&rows[DYN_ENV_ROW_RELEASE], labels[DYN_ENV_ROW_RELEASE], synced ? "(%d ms)" : "%d ms",
                 release_ms);
}

bool dyn_env_row_is_value(uint8_t env_owner, dyn_env_row_t row)
{
    if (row == DYN_ENV_ROW_REL_NOTE) return release_is_synced(env_owner);
    if (row == DYN_ENV_ROW_RELEASE) return !release_is_synced(env_owner);
    return row < DYN_ENV_ROW_COUNT;
}

static void step_env(uint8_t env_owner, bus_dyn_env_field_t field, int change)
{
    bus_dyn_set_env(env_owner, field, bus_dyn_get_env(env_owner, field) + change);
}

static void step_env_tiered(uint8_t env_owner, bus_dyn_env_field_t field, int dir,
                            const ui_step_tier_t *tiers, int tier_count)
{
    int value = (int)bus_dyn_get_env(env_owner, field);
    bus_dyn_set_env(env_owner, field, ui_tiered_step(value, dir, tiers, tier_count));
}

void dyn_env_row_edit(uint8_t env_owner, dyn_env_row_t row, int dir)
{
    switch (row) {
        case DYN_ENV_ROW_ATTACK:
            step_env_tiered(env_owner, BUS_DYN_ENV_ATTACK_X10MS, dir, k_attack_x10ms_tiers,
                            ARRAY_COUNT(k_attack_x10ms_tiers));
            break;
        case DYN_ENV_ROW_HOLD:
            step_env(env_owner, BUS_DYN_ENV_HOLD_MS, dir * ENV_HOLD_STEP_MS);
            break;
        case DYN_ENV_ROW_REL_MODE:
            bus_dyn_set_env(env_owner, BUS_DYN_ENV_REL_SYNC, !release_is_synced(env_owner));
            break;
        case DYN_ENV_ROW_REL_NOTE:
            step_env(env_owner, BUS_DYN_ENV_REL_DIV, dir);
            break;
        case DYN_ENV_ROW_RELEASE:
            step_env_tiered(env_owner, BUS_DYN_ENV_RELEASE_MS, dir, k_release_ms_tiers,
                            ARRAY_COUNT(k_release_ms_tiers));
            break;
        default:
            break;
    }
}
