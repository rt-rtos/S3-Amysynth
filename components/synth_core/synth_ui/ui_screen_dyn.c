#include "synth_ui/synth_ui_internal.h"
#include "bus_dyn.h"
#include "amy_fx.h"
#include "fx_bus.h"
#include <stdio.h>

/* ════════════════════════════════════════════════════════════════════════
 *  DYNAMICS PAGE (FX hub -> "Dynamics")
 * ════════════════════════════════════════════════════════════════════════
 * Item model for the bus dynamics stages that are not per bus (bus_dyn.h):
 * the duck rows (Mode Duck or Gate, which names the stage's rows), then the
 * limiter's; page state and input routing live in
 * ui_screen_menu.c. Every row edits bus_dyn's state through its setters;
 * the page keeps no copy. Shape opens the duck's graph (ui_duck_graph.c),
 * a second view of Depth, Attack, Hold and Release. The envelope rows
 * helper at the end serves this page's duck and the bus page's compressor
 * alike. */

typedef enum {
    DYN_DUCK = 0,
    DYN_DUCK_MODE,
    DYN_DUCK_SRC,
    DYN_DUCK_SHAPE,
    DYN_DUCK_DEPTH,
    DYN_DUCK_ATTACK,    /* the envelope rows, dyn_env_row_t order */
    DYN_DUCK_HOLD,
    DYN_DUCK_REL_MODE,
    DYN_DUCK_REL_NOTE,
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

_Static_assert(DYN_DUCK_RELEASE - DYN_DUCK_ATTACK + 1 == DYN_ENV_ROWS,
               "the duck's envelope rows must be the shared set");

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
    const char *stage = bus_dyn_get_duck(BUS_DYN_DUCK_MODE) ? "Gate" : "Duck";
    snprintf(s_items[DYN_DUCK].label, MENU_LABEL_LEN, "%s", stage);
    snprintf(s_items[DYN_DUCK].value, MENU_VALUE_LEN, "%s",
             !on ? "OFF" : !bus_dyn_duck_available() ? "No Key"
                 : bus_dyn_duck_needs_split() ? "Needs Split" : "ON");

    snprintf(s_items[DYN_DUCK_MODE].label, MENU_LABEL_LEN, "Mode");
    snprintf(s_items[DYN_DUCK_MODE].value, MENU_VALUE_LEN, "%s", stage);

    snprintf(s_items[DYN_DUCK_SRC].label, MENU_LABEL_LEN, "%s Src", stage);
    snprintf(s_items[DYN_DUCK_SRC].value, MENU_VALUE_LEN, "Trk %u",
             (unsigned)(uint8_t)(bus_dyn_get_duck(BUS_DYN_DUCK_SRC) + 1));

    snprintf(s_items[DYN_DUCK_SHAPE].label, MENU_LABEL_LEN, "Shape");
    snprintf(s_items[DYN_DUCK_SHAPE].value, MENU_VALUE_LEN, ">");

    snprintf(s_items[DYN_DUCK_DEPTH].label, MENU_LABEL_LEN, "Depth");
    snprintf(s_items[DYN_DUCK_DEPTH].value, MENU_VALUE_LEN, "%u dB",
             (unsigned)(uint8_t)bus_dyn_get_duck(BUS_DYN_DUCK_DEPTH));
    static const char *const k_env_labels[DYN_ENV_ROWS] = {
        "Attack", "Hold", "Rel Mode", "Rel Note", "Release",
    };
    dyn_env_rows_build(BUS_DYN_ENV_DUCK, k_env_labels, &s_items[DYN_DUCK_ATTACK]);

    int32_t mask = bus_dyn_get_duck(BUS_DYN_DUCK_MASK);
    for (dyn_item_id_t id = DYN_DUCK_MAIN; id <= DYN_DUCK_CLIPS; id++) {
        uint8_t bus = mask_row_bus(id);
        snprintf(s_items[id].label, MENU_LABEL_LEN, "%s %s", stage, fx_bus_label(bus));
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
    if (idx >= DYN_DUCK_ATTACK && idx <= DYN_DUCK_RELEASE)
        return dyn_env_row_is_value(BUS_DYN_ENV_DUCK, (dyn_env_row_t)(idx - DYN_DUCK_ATTACK));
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
        case DYN_DUCK_MODE:    /* a toggle: either direction flips it */
            bus_dyn_set_duck(BUS_DYN_DUCK_MODE, !bus_dyn_get_duck(BUS_DYN_DUCK_MODE));
            break;
        case DYN_DUCK_SRC:     step_duck(BUS_DYN_DUCK_SRC, dir, 1); break;
        case DYN_DUCK_DEPTH:   step_duck(BUS_DYN_DUCK_DEPTH, dir, 1); break;
        case DYN_DUCK_ATTACK:
        case DYN_DUCK_HOLD:
        case DYN_DUCK_REL_MODE:
        case DYN_DUCK_REL_NOTE:
        case DYN_DUCK_RELEASE:
            dyn_env_row_edit(BUS_DYN_ENV_DUCK, (dyn_env_row_t)(idx - DYN_DUCK_ATTACK), dir);
            break;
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

/* ── Envelope rows (synth_ui_internal.h) ─────────────────────────────────── */

/* Attack x10 ms: 0.1 ms below 2 ms, 0.5 ms below 10 ms, then 1 ms. */
static const fx_tier_t k_env_att_tiers[] = { { 20, 1 }, { 100, 5 }, { 0, 10 } };
/* Release ms: 10 below 200, 50 below 1000, then 100. */
static const fx_tier_t k_env_rel_tiers[] = { { 200, 10 }, { 1000, 50 }, { 0, 100 } };

void dyn_env_rows_build(uint8_t stage, const char *const labels[DYN_ENV_ROWS],
                        menu_item_view_t *first)
{
    menu_item_view_t *it = first;
    for (int r = 0; r < DYN_ENV_ROWS; r++)
        snprintf(it[r].label, MENU_LABEL_LEN, "%s", labels[r]);

    unsigned att = (uint16_t)bus_dyn_get_env(stage, BUS_DYN_ENV_ATTACK);
    snprintf(it[DYN_ENV_ATTACK].value, MENU_VALUE_LEN, "%u.%u ms", att / 10, att % 10);
    snprintf(it[DYN_ENV_HOLD].value, MENU_VALUE_LEN, "%u ms",
             (unsigned)(uint16_t)bus_dyn_get_env(stage, BUS_DYN_ENV_HOLD));

    /* As the echo's rows: the row the mode does not use stays visible in
     * parentheses, read-only. In Sync, Release shows the ms the note works
     * out to, and a note longer than the release range is marked "*"
     * (clamped to BUS_DYN_ENV_RELEASE_MAX_MS). */
    bool sync = bus_dyn_get_env(stage, BUS_DYN_ENV_REL_SYNC) != 0;
    note_div_t div = (note_div_t)bus_dyn_get_env(stage, BUS_DYN_ENV_REL_DIV);
    snprintf(it[DYN_ENV_REL_MODE].value, MENU_VALUE_LEN, "%s", sync ? "Sync" : "Free");
    if (!sync)
        snprintf(it[DYN_ENV_REL_NOTE].value, MENU_VALUE_LEN, "(%s)", note_div_label(div));
    else
        snprintf(it[DYN_ENV_REL_NOTE].value, MENU_VALUE_LEN, "%s%s", note_div_label(div),
                 note_div_ms(div, (float)seq_get_bpm()) > (float)BUS_DYN_ENV_RELEASE_MAX_MS
                     ? "*" : "");
    snprintf(it[DYN_ENV_RELEASE].value, MENU_VALUE_LEN, sync ? "(%u ms)" : "%u ms",
             (unsigned)(uint16_t)bus_dyn_env_release_ms(stage));
}

bool dyn_env_row_is_value(uint8_t stage, dyn_env_row_t row)
{
    bool sync = bus_dyn_get_env(stage, BUS_DYN_ENV_REL_SYNC) != 0;
    if (row == DYN_ENV_REL_NOTE) return sync;
    if (row == DYN_ENV_RELEASE) return !sync;
    return row < DYN_ENV_ROWS;
}

void dyn_env_row_edit(uint8_t stage, dyn_env_row_t row, int dir)
{
    switch (row) {
        case DYN_ENV_ATTACK:
            bus_dyn_set_env(stage, BUS_DYN_ENV_ATTACK,
                            fx_tier_step((int)bus_dyn_get_env(stage, BUS_DYN_ENV_ATTACK), dir,
                                         k_env_att_tiers, 3));
            break;
        case DYN_ENV_HOLD:
            bus_dyn_set_env(stage, BUS_DYN_ENV_HOLD, bus_dyn_get_env(stage, BUS_DYN_ENV_HOLD) + dir * 10);
            break;
        case DYN_ENV_REL_MODE:   /* a toggle: either direction flips it */
            bus_dyn_set_env(stage, BUS_DYN_ENV_REL_SYNC, !bus_dyn_get_env(stage, BUS_DYN_ENV_REL_SYNC));
            break;
        case DYN_ENV_REL_NOTE:
            bus_dyn_set_env(stage, BUS_DYN_ENV_REL_DIV, bus_dyn_get_env(stage, BUS_DYN_ENV_REL_DIV) + dir);
            break;
        case DYN_ENV_RELEASE:
            bus_dyn_set_env(stage, BUS_DYN_ENV_RELEASE,
                            fx_tier_step((int)bus_dyn_get_env(stage, BUS_DYN_ENV_RELEASE), dir,
                                         k_env_rel_tiers, 3));
            break;
        default:
            break;
    }
}
