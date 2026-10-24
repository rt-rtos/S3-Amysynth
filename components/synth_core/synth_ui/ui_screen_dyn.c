#include "synth_ui/synth_ui_internal.h"
#include "bus_dyn.h"
#include "amy_fx.h"
#include "fx_bus.h"
#include <stdio.h>

/* ════════════════════════════════════════════════════════════════════════
 *  DYNAMICS PAGE (FX hub -> "Dynamics")
 * ════════════════════════════════════════════════════════════════════════
 * Item model for the bus dynamics stages that are not per bus (bus_dyn.h):
 * the duck rows, then the limiter's; page state and input routing live in
 * ui_screen_menu.c. Every row edits bus_dyn's state through its setters;
 * the page keeps no copy. Shape opens the duck's graph (ui_duck_graph.c),
 * a second view of Depth, Attack, Hold and Release. */

typedef enum {
    DYN_DUCK = 0,
    DYN_DUCK_SRC,
    DYN_DUCK_SHAPE,
    DYN_DUCK_DEPTH,
    DYN_DUCK_ATTACK,
    DYN_DUCK_HOLD,
    DYN_DUCK_RELEASE,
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

/* The bus each Duck <bus> row toggles in the duck's bus mask. */
static uint8_t mask_row_bus(dyn_item_id_t id)
{
    return id == DYN_DUCK_MAIN ? FX_BUS_HOME
         : id == DYN_DUCK_DRONES ? fx_group_own_bus(FX_GROUP_DRONES)
         : FX_BUS_CLIPS;
}

uint8_t dyn_menu_item_count(void)
{
    return DYN_COUNT;
}

const menu_item_view_t *dyn_menu_build_items(void)
{
    int32_t on = bus_dyn_get_duck(BUS_DYN_DUCK_ON);
    snprintf(s_items[DYN_DUCK].label, MENU_LABEL_LEN, "Duck");
    snprintf(s_items[DYN_DUCK].value, MENU_VALUE_LEN, "%s",
             !on ? "OFF" : !bus_dyn_duck_available() ? "No Key"
                 : bus_dyn_duck_needs_split() ? "Needs Split" : "ON");

    snprintf(s_items[DYN_DUCK_SRC].label, MENU_LABEL_LEN, "Duck Src");
    snprintf(s_items[DYN_DUCK_SRC].value, MENU_VALUE_LEN, "Trk %u",
             (unsigned)(uint8_t)(bus_dyn_get_duck(BUS_DYN_DUCK_SRC) + 1));

    snprintf(s_items[DYN_DUCK_SHAPE].label, MENU_LABEL_LEN, "Shape");
    snprintf(s_items[DYN_DUCK_SHAPE].value, MENU_VALUE_LEN, ">");

    snprintf(s_items[DYN_DUCK_DEPTH].label, MENU_LABEL_LEN, "Depth");
    snprintf(s_items[DYN_DUCK_DEPTH].value, MENU_VALUE_LEN, "%u dB",
             (unsigned)(uint8_t)bus_dyn_get_duck(BUS_DYN_DUCK_DEPTH));
    snprintf(s_items[DYN_DUCK_ATTACK].label, MENU_LABEL_LEN, "Attack");
    snprintf(s_items[DYN_DUCK_ATTACK].value, MENU_VALUE_LEN, "%u ms",
             (unsigned)(uint8_t)bus_dyn_get_duck(BUS_DYN_DUCK_ATTACK));
    snprintf(s_items[DYN_DUCK_HOLD].label, MENU_LABEL_LEN, "Hold");
    snprintf(s_items[DYN_DUCK_HOLD].value, MENU_VALUE_LEN, "%u ms",
             (unsigned)(uint16_t)bus_dyn_get_duck(BUS_DYN_DUCK_HOLD));
    snprintf(s_items[DYN_DUCK_RELEASE].label, MENU_LABEL_LEN, "Release");
    snprintf(s_items[DYN_DUCK_RELEASE].value, MENU_VALUE_LEN, "%u ms",
             (unsigned)(uint16_t)bus_dyn_get_duck(BUS_DYN_DUCK_RELEASE));

    int32_t mask = bus_dyn_get_duck(BUS_DYN_DUCK_MASK);
    for (dyn_item_id_t id = DYN_DUCK_MAIN; id <= DYN_DUCK_CLIPS; id++) {
        uint8_t bus = mask_row_bus(id);
        snprintf(s_items[id].label, MENU_LABEL_LEN, "Duck %s", fx_bus_label(bus));
        snprintf(s_items[id].value, MENU_VALUE_LEN, "%s", (mask & (1 << bus)) ? "ON" : "OFF");
    }

    snprintf(s_items[DYN_DUCK_VEL].label, MENU_LABEL_LEN, "Vel");
    snprintf(s_items[DYN_DUCK_VEL].value, MENU_VALUE_LEN, "%s",
             bus_dyn_get_duck(BUS_DYN_DUCK_VEL) ? "ON" : "OFF");

    /* Limiter: ON, or the last block's gain reduction while it reduces. */
    int32_t gr = bus_dyn_lim_gr_x10db();
    snprintf(s_items[DYN_LIM].label, MENU_LABEL_LEN, "Limiter");
    if (!bus_dyn_get_lim(BUS_DYN_LIM_ON))
        snprintf(s_items[DYN_LIM].value, MENU_VALUE_LEN, "OFF");
    else if (!bus_dyn_lim_available())
        snprintf(s_items[DYN_LIM].value, MENU_VALUE_LEN, "No RAM");
    else if (gr > 0)
        snprintf(s_items[DYN_LIM].value, MENU_VALUE_LEN, "ON -%u.%u dB",
                 (unsigned)(uint8_t)((gr > 999 ? 999 : gr) / 10), (unsigned)(uint8_t)(gr % 10));
    else
        snprintf(s_items[DYN_LIM].value, MENU_VALUE_LEN, "ON");

    int32_t ceil = bus_dyn_get_lim(BUS_DYN_LIM_CEILING);   /* dB x10 re the clip knee */
    snprintf(s_items[DYN_LIM_CEILING].label, MENU_LABEL_LEN, "Ceiling");
    uint8_t ceil_abs = (uint8_t)(ceil < 0 ? -ceil : ceil);
    snprintf(s_items[DYN_LIM_CEILING].value, MENU_VALUE_LEN, "%s%u.%u dB",
             ceil < 0 ? "-" : "", (unsigned)(ceil_abs / 10u), (unsigned)(ceil_abs % 10u));
    snprintf(s_items[DYN_LIM_RELEASE].label, MENU_LABEL_LEN, "Lim Release");
    snprintf(s_items[DYN_LIM_RELEASE].value, MENU_VALUE_LEN, "%u ms",
             (unsigned)(uint16_t)bus_dyn_get_lim(BUS_DYN_LIM_RELEASE));
    snprintf(s_items[DYN_LIM_LOOKAHEAD].label, MENU_LABEL_LEN, "Lookahead");
    snprintf(s_items[DYN_LIM_LOOKAHEAD].value, MENU_VALUE_LEN, "%s",
             bus_dyn_get_lim(BUS_DYN_LIM_LOOKAHEAD) ? "ON" : "OFF");

    snprintf(s_items[DYN_BACK].label, MENU_LABEL_LEN, "< Back");
    s_items[DYN_BACK].value[0] = '\0';

    return s_items;
}

bool dyn_menu_item_is_value(uint8_t idx)
{
    return idx < DYN_BACK && idx != DYN_DUCK_SHAPE;
}

bool dyn_menu_item_is_shape(uint8_t idx)
{
    return idx == DYN_DUCK_SHAPE;
}

bool dyn_menu_item_is_back(uint8_t idx)
{
    return idx == DYN_BACK;
}

static void step_duck(bus_dyn_duck_field_t f, int dir, int step)
{
    bus_dyn_set_duck(f, bus_dyn_get_duck(f) + dir * step);
}

void dyn_menu_edit_value(uint8_t idx, int delta)
{
    int dir = (delta > 0) ? 1 : (delta < 0 ? -1 : 0);
    if (dir == 0) return;

    switch ((dyn_item_id_t)idx) {
        case DYN_DUCK: {
            /* A toggle: either direction flips it. The duck keys on a drum
             * track and acts on buses the drums are not on, so turning it on
             * splits the Drums group off bus 0 as the bus page's Split row
             * does. */
            bool on = !bus_dyn_get_duck(BUS_DYN_DUCK_ON);
            bus_dyn_set_duck(BUS_DYN_DUCK_ON, on);
            if (on && !fx_group_is_split(FX_GROUP_DRUMS))
                amy_fx_set_bus_split(FX_GROUP_DRUMS, true);
            break;
        }
        case DYN_DUCK_SRC:     step_duck(BUS_DYN_DUCK_SRC, dir, 1); break;
        case DYN_DUCK_DEPTH:   step_duck(BUS_DYN_DUCK_DEPTH, dir, 1); break;
        case DYN_DUCK_ATTACK:  step_duck(BUS_DYN_DUCK_ATTACK, dir, 1); break;
        case DYN_DUCK_HOLD:    step_duck(BUS_DYN_DUCK_HOLD, dir, 10); break;
        case DYN_DUCK_RELEASE: step_duck(BUS_DYN_DUCK_RELEASE, dir, 10); break;
        case DYN_DUCK_MAIN:
        case DYN_DUCK_DRONES:
        case DYN_DUCK_CLIPS:
            bus_dyn_set_duck(BUS_DYN_DUCK_MASK, bus_dyn_get_duck(BUS_DYN_DUCK_MASK) ^
                             (1 << mask_row_bus((dyn_item_id_t)idx)));
            break;
        case DYN_DUCK_VEL:
            bus_dyn_set_duck(BUS_DYN_DUCK_VEL, !bus_dyn_get_duck(BUS_DYN_DUCK_VEL));
            break;
        case DYN_LIM:
            bus_dyn_set_lim(BUS_DYN_LIM_ON, !bus_dyn_get_lim(BUS_DYN_LIM_ON));
            break;
        case DYN_LIM_CEILING:  /* 0.5 dB per detent */
            bus_dyn_set_lim(BUS_DYN_LIM_CEILING, bus_dyn_get_lim(BUS_DYN_LIM_CEILING) + dir * 5);
            break;
        case DYN_LIM_RELEASE:
            bus_dyn_set_lim(BUS_DYN_LIM_RELEASE, bus_dyn_get_lim(BUS_DYN_LIM_RELEASE) + dir * 10);
            break;
        case DYN_LIM_LOOKAHEAD:
            bus_dyn_set_lim(BUS_DYN_LIM_LOOKAHEAD, !bus_dyn_get_lim(BUS_DYN_LIM_LOOKAHEAD));
            break;
        default:
            break;
    }
}
