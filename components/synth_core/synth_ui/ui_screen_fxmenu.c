#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_menu_row.h"
#include "amy.h"
#include "amy_fx.h"
#include "fx_bus.h"
#include "bus_dyn.h"
#include "display_dist.h"
#include "seq_clamp.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#define ARRAY_COUNT(array) ((int)(sizeof(array) / sizeof((array)[0])))

typedef enum {
    FXH_BUS_FIRST = 0,
    FXH_BUS_LAST = FXH_BUS_FIRST + FX_BUS_COUNT - 1,
    FXH_DYN,
    FXH_BACK,
    FXH_COUNT
} fxhub_item_id_t;

static menu_item_view_t s_hub_items[FXH_COUNT];

uint8_t fxhub_item_count(void)
{
    return FXH_COUNT;
}

const menu_item_view_t *fxhub_build_items(void)
{
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) {
        char label[MENU_LABEL_LEN];
        snprintf(label, sizeof label, "Bus %u %s", (unsigned)(bus + 1u), fx_bus_label(bus));
        const char *state = (bus == FX_BUS_MAIN) ? "" : fx_bus_is_active(bus) ? "ON " : "OFF ";
        menu_row_set(&s_hub_items[FXH_BUS_FIRST + bus], label, "%s>", state);
    }
    menu_row_set(&s_hub_items[FXH_DYN], "Dynamics", ">");
    menu_row_set_action(&s_hub_items[FXH_BACK], "< Back");
    return s_hub_items;
}

bool fxhub_item_is_bus(uint8_t idx, uint8_t *bus_out)
{
    if (idx > FXH_BUS_LAST) return false;
    if (bus_out) *bus_out = (uint8_t)(idx - FXH_BUS_FIRST);
    return true;
}

bool fxhub_item_is_dynamics(uint8_t idx)
{
    return idx == FXH_DYN;
}

bool fxhub_item_is_back(uint8_t idx)
{
    return idx == FXH_BACK;
}

typedef enum {
    FXI_SPLIT = 0,
    FXI_DIST_TYPE,
    FXI_DIST_DRIVE,
    FXI_DIST_BITS,
    FXI_DIST_RATE,
    FXI_DIST_MIX,
    FXI_EQ_LOW,
    FXI_EQ_MID,
    FXI_EQ_HIGH,
    FXI_CHORUS_LEVEL,
    FXI_CHORUS_RATE,
    FXI_CHORUS_DEPTH,
    FXI_CHORUS_DELAY,
    FXI_ECHO_LEVEL,
    FXI_ECHO_FEEDBACK,
    FXI_ECHO_MODE,
    FXI_ECHO_NOTE,
    FXI_ECHO_TIME,
    FXI_ECHO_TONE,
    FXI_REVERB_LEVEL,
    FXI_REVERB_LIVENESS,
    FXI_REVERB_DAMPING,
    FXI_REVERB_XOVER,
    FXI_COMP,
    FXI_COMP_THRESHOLD,
    FXI_COMP_RATIO,
    FXI_COMP_KNEE,
    FXI_COMP_ENV_FIRST,
    FXI_COMP_ENV_LAST = FXI_COMP_ENV_FIRST + DYN_ENV_ROW_COUNT - 1,
    FXI_COMP_MAKEUP,
    FXI_COMP_MIX,
    FXI_COMP_SIDECHAIN_SOURCE,
    FXI_COMP_SIDECHAIN_FILTER,
    FXI_LEVEL,
    FXI_BACK,
    FXI_COUNT
} fx_menu_item_id_t;

#define PERCENT_STEP     5
#define EQ_GAIN_LIMIT_DB 15

typedef struct {
    int amy_default;
    int step;
    int min;
    int max;
} extended_param_t;

static const extended_param_t k_chorus_rate_centihz = {
    .amy_default = (int)(CHORUS_DEFAULT_LFO_FREQ * 100), .step = 5, .min = 5, .max = 1000 };
static const extended_param_t k_chorus_depth_percent = {
    .amy_default = (int)(CHORUS_DEFAULT_MOD_DEPTH * 100), .step = PERCENT_STEP, .min = 0, .max = 100 };
static const extended_param_t k_chorus_delay_samples = {
    .amy_default = CHORUS_DEFAULT_MAX_DELAY, .step = 16,
    .min = FX_CHORUS_DELAY_MIN_SAMPLES, .max = FX_CHORUS_DELAY_MAX_SAMPLES };
static const extended_param_t k_echo_feedback_percent = {
    .amy_default = ECHO_DEFAULT_FEEDBACK * 100, .step = PERCENT_STEP, .min = 0, .max = 99 };
static const extended_param_t k_echo_delay_ms = {
    .amy_default = (int)ECHO_DEFAULT_DELAY_MS, .step = 10, .min = 0, .max = FX_ECHO_MAX_MS };
static const extended_param_t k_echo_tone_percent = {
    .amy_default = ECHO_DEFAULT_FILTER_COEF * 100, .step = PERCENT_STEP, .min = -99, .max = 99 };
static const extended_param_t k_reverb_liveness_percent = {
    .amy_default = (int)(REVERB_DEFAULT_LIVENESS * 100), .step = PERCENT_STEP, .min = 0, .max = 100 };
static const extended_param_t k_reverb_damping_percent = {
    .amy_default = (int)(REVERB_DEFAULT_DAMPING * 100), .step = PERCENT_STEP, .min = 0, .max = 100 };
static const extended_param_t k_reverb_crossover_hz = {
    .amy_default = (int)REVERB_DEFAULT_XOVER_HZ, .step = 250, .min = 500, .max = 8000 };

static int value_in_force(int16_t stored, const extended_param_t *param)
{
    return (stored == FX_PARAM_UNSET) ? param->amy_default : stored;
}

static void step_extended_param(int16_t *stored, const extended_param_t *param, int dir)
{
    int stepped = value_in_force(*stored, param) + dir * param->step;
    *stored = (int16_t)SEQ_CLAMP_INT(stepped, param->min, param->max);
}

static menu_item_view_t s_fx_items[FXI_COUNT];

static uint8_t s_page_bus = FX_BUS_MAIN;

void fx_menu_set_bus(uint8_t bus)
{
    s_page_bus = (bus < FX_BUS_COUNT) ? bus : FX_BUS_MAIN;
}

const char *fx_menu_title(void)
{
    static char s_title[24];
    snprintf(s_title, sizeof s_title, "BUS %u FX  %s",
             (unsigned)(s_page_bus + 1u), fx_bus_label(s_page_bus));
    return s_title;
}

static bool bus_can_split(uint8_t bus)
{
    return bus != FX_BUS_MAIN && bus != FX_BUS_CLIPS;
}

static bool is_comp_env_row(uint8_t idx)
{
    return idx >= FXI_COMP_ENV_FIRST && idx <= FXI_COMP_ENV_LAST;
}

static dyn_env_row_t comp_env_row(uint8_t idx)
{
    return (dyn_env_row_t)(idx - FXI_COMP_ENV_FIRST);
}

static void build_split_row(uint8_t bus)
{
    menu_item_view_t *row = &s_fx_items[FXI_SPLIT];
    if (bus_can_split(bus))
        menu_row_set(row, "Split", "%s", fx_group_is_split(fx_group_of_bus(bus)) ? "ON" : "OFF");
    else
        menu_row_set(row, "Bus", "%s", bus == FX_BUS_MAIN ? "home" : "clips");
}

static void build_dist_rows(const fx_state_t *fx)
{
    menu_item_view_t *rows = s_fx_items;
    menu_row_set(&rows[FXI_DIST_TYPE],  "Dist",      "%s",   seq_dist_stage_label(fx->bus_dist_stage_mask));
    menu_row_set(&rows[FXI_DIST_DRIVE], "Dst Drive", "%d",   fx->bus_dist_drive);
    menu_row_set(&rows[FXI_DIST_BITS],  "Dst Bits",  "%d",   fx->bus_dist_bits);
    menu_row_set(&rows[FXI_DIST_RATE],  "Dst Rate",  "%d",   fx->bus_dist_rate);
    menu_row_set(&rows[FXI_DIST_MIX],   "Dst Mix",   "%d%%", fx->bus_dist_mix_pct);
}

static void build_eq_rows(const fx_state_t *fx)
{
    menu_item_view_t *rows = s_fx_items;
    menu_row_set(&rows[FXI_EQ_LOW],  "EQ Low",  "%+ddB", fx->eq_low_db);
    menu_row_set(&rows[FXI_EQ_MID],  "EQ Mid",  "%+ddB", fx->eq_mid_db);
    menu_row_set(&rows[FXI_EQ_HIGH], "EQ High", "%+ddB", fx->eq_high_db);
}

static void build_chorus_rows(const fx_state_t *fx)
{
    menu_item_view_t *rows = s_fx_items;
    int rate_centihz = value_in_force(fx->chorus_rate_centihz, &k_chorus_rate_centihz);
    menu_row_set(&rows[FXI_CHORUS_LEVEL], "Chorus", "%d%%", fx->chorus_level_pct);
    menu_row_set(&rows[FXI_CHORUS_RATE], "Cho Rate", "%d.%02dHz", rate_centihz / 100, rate_centihz % 100);
    menu_row_set(&rows[FXI_CHORUS_DEPTH], "Cho Depth", "%d%%",
                 value_in_force(fx->chorus_depth_pct, &k_chorus_depth_percent));
    menu_row_set(&rows[FXI_CHORUS_DELAY], "Cho Delay", "%dsmp",
                 value_in_force(fx->chorus_delay_samples, &k_chorus_delay_samples));
}

static void build_echo_rows(uint8_t bus, const fx_state_t *fx)
{
    menu_item_view_t *rows = s_fx_items;
    int rounded_time_ms = (int)(amy_fx_echo_time_ms(bus) + 0.5f);
    menu_row_set(&rows[FXI_ECHO_LEVEL], "Echo", "%d%%", fx->echo_level_pct);
    menu_row_set(&rows[FXI_ECHO_FEEDBACK], "Echo Fbk", "%d%%",
                 value_in_force(fx->echo_feedback_pct, &k_echo_feedback_percent));
    menu_row_set(&rows[FXI_ECHO_MODE], "Echo Mode", "%s", fx->echo_sync ? "Sync" : "Free");
    menu_row_set_sync_note(&rows[FXI_ECHO_NOTE], "Echo Note", (note_div_t)fx->echo_div,
                           fx->echo_sync, FX_ECHO_MAX_MS);
    menu_row_set(&rows[FXI_ECHO_TIME], "Echo Time", fx->echo_sync ? "(%dms)" : "%dms", rounded_time_ms);
    menu_row_set(&rows[FXI_ECHO_TONE], "Echo Tone", "%+d",
                 value_in_force(fx->echo_tone_pct, &k_echo_tone_percent));
}

static void build_reverb_rows(const fx_state_t *fx)
{
    menu_item_view_t *rows = s_fx_items;
    menu_row_set(&rows[FXI_REVERB_LEVEL], "Reverb", "%d%%", fx->reverb_level_pct);
    menu_row_set(&rows[FXI_REVERB_LIVENESS], "Rev Live", "%d%%",
                 value_in_force(fx->reverb_liveness_pct, &k_reverb_liveness_percent));
    menu_row_set(&rows[FXI_REVERB_DAMPING], "Rev Damp", "%d%%",
                 value_in_force(fx->reverb_damping_pct, &k_reverb_damping_percent));
    menu_row_set(&rows[FXI_REVERB_XOVER], "Rev Xover", "%dHz",
                 value_in_force(fx->reverb_xover_hz, &k_reverb_crossover_hz));
}

static int comp_value(uint8_t bus, bus_dyn_comp_field_t field)
{
    return (int)bus_dyn_get_comp(bus, field);
}

static void build_comp_sidechain_rows(uint8_t bus)
{
    menu_item_view_t *source_row = &s_fx_items[FXI_COMP_SIDECHAIN_SOURCE];
    int source = comp_value(bus, BUS_DYN_COMP_SIDECHAIN_SRC);
    int source_bus = source - BUS_DYN_COMP_SIDECHAIN_SRC_BUS0;
    if (source == BUS_DYN_COMP_SIDECHAIN_SRC_SELF)
        menu_row_set(source_row, "Comp SC", "Self");
    else
        menu_row_set(source_row, "Comp SC", "Bus %d %s", source_bus + 1, fx_bus_label((uint8_t)source_bus));

    menu_item_view_t *filter_row = &s_fx_items[FXI_COMP_SIDECHAIN_FILTER];
    int filter_setting = comp_value(bus, BUS_DYN_COMP_SIDECHAIN_FILTER);
    if (filter_setting == 0)
        menu_row_set(filter_row, "Comp SCF", "OFF");
    else
        menu_row_set(filter_row, "Comp SCF", "%s %d", filter_setting < 0 ? "LP" : "HP",
                     abs(filter_setting));
}

static void build_comp_rows(uint8_t bus)
{
    static const char *const k_env_labels[DYN_ENV_ROW_COUNT] = {
        [DYN_ENV_ROW_ATTACK]   = "Comp Atk",
        [DYN_ENV_ROW_HOLD]     = "Comp Hold",
        [DYN_ENV_ROW_REL_MODE] = "Comp Rel Mode",
        [DYN_ENV_ROW_REL_NOTE] = "Comp Rel Note",
        [DYN_ENV_ROW_RELEASE]  = "Comp Rel",
    };
    menu_item_view_t *rows = s_fx_items;

    int reduction_x10db = (int)bus_dyn_comp_gain_reduction_x10db(bus);
    if (!comp_value(bus, BUS_DYN_COMP_ON))
        menu_row_set(&rows[FXI_COMP], "Comp", "OFF");
    else
        menu_row_set(&rows[FXI_COMP], "Comp", reduction_x10db > 0 ? "ON -%d.%d" : "ON %d.%d",
                     reduction_x10db / 10, reduction_x10db % 10);

    menu_row_set(&rows[FXI_COMP_THRESHOLD], "Comp Thr", "%d dB", comp_value(bus, BUS_DYN_COMP_THR_DB));

    int ratio_x10 = comp_value(bus, BUS_DYN_COMP_RATIO_X10);
    if (ratio_x10 >= BUS_DYN_COMP_RATIO_INF_X10)
        menu_row_set(&rows[FXI_COMP_RATIO], "Comp Ratio", "inf:1");
    else
        menu_row_set(&rows[FXI_COMP_RATIO], "Comp Ratio", "%d.%d:1", ratio_x10 / 10, ratio_x10 % 10);

    menu_row_set(&rows[FXI_COMP_KNEE], "Comp Knee", "%d dB", comp_value(bus, BUS_DYN_COMP_KNEE_DB));
    dyn_env_rows_build(BUS_DYN_ENV_COMP(bus), k_env_labels, &rows[FXI_COMP_ENV_FIRST]);
    menu_row_set(&rows[FXI_COMP_MAKEUP], "Comp Makeup", "+%d dB", comp_value(bus, BUS_DYN_COMP_MAKEUP_DB));
    menu_row_set(&rows[FXI_COMP_MIX], "Comp Mix", "%d%%", comp_value(bus, BUS_DYN_COMP_MIX_PCT));
    build_comp_sidechain_rows(bus);
}

uint8_t fx_menu_item_count(void)
{
    return FXI_COUNT;
}

const menu_item_view_t *fx_menu_build_items(void)
{
    uint8_t bus = s_page_bus;
    const fx_state_t *fx = &amy_fx_bus_state[bus];

    build_split_row(bus);
    build_dist_rows(fx);
    build_eq_rows(fx);
    build_chorus_rows(fx);
    build_echo_rows(bus, fx);
    build_reverb_rows(fx);
    build_comp_rows(bus);
    menu_row_set(&s_fx_items[FXI_LEVEL], "Level", "%d%%", fx->level_pct);
    menu_row_set_action(&s_fx_items[FXI_BACK], "< Back");
    return s_fx_items;
}

bool fx_menu_item_is_value(uint8_t idx)
{
    if (idx >= FXI_BACK) return false;
    if (is_comp_env_row(idx))
        return dyn_env_row_is_value(BUS_DYN_ENV_COMP(s_page_bus), comp_env_row(idx));
    if (idx == FXI_SPLIT) return bus_can_split(s_page_bus);
    if (idx == FXI_ECHO_NOTE) return amy_fx_bus_state[s_page_bus].echo_sync;
    if (idx == FXI_ECHO_TIME) return !amy_fx_bus_state[s_page_bus].echo_sync;
    return true;
}

bool fx_menu_item_is_back(uint8_t idx)
{
    return idx == FXI_BACK;
}

int ui_tiered_step(int value, int dir, const ui_step_tier_t *tiers, int tier_count)
{
    int tier = 0;
    if (dir > 0) {
        while (tier < tier_count - 1 && value >= tiers[tier].upto) tier++;
        int step = tiers[tier].step;
        int steps_rounded_down = value / step;
        return (steps_rounded_down + 1) * step;
    }
    while (tier < tier_count - 1 && value > tiers[tier].upto) tier++;
    int step = tiers[tier].step;
    int steps_rounded_up = (value + step - 1) / step;
    return (steps_rounded_up - 1) * step;
}

static const ui_step_tier_t k_comp_ratio_x10_tiers[] = {
    { 40, 5 }, { BUS_DYN_COMP_RATIO_INF_X10 - 1, 10 }, { INT_MAX, 1 } };
static const ui_step_tier_t k_sidechain_filter_tiers[] = { { 10, 1 }, { INT_MAX, 5 } };

static int sign_of(int value)
{
    return (value > 0) - (value < 0);
}

static uint8_t step_percent(uint8_t percent, int change)
{
    return (uint8_t)SEQ_CLAMP_INT(percent + change, 0, 100);
}

static int8_t step_eq_gain(int8_t gain_db, int dir)
{
    return (int8_t)SEQ_CLAMP_INT(gain_db + dir, -EQ_GAIN_LIMIT_DB, EQ_GAIN_LIMIT_DB);
}

static void toggle_bus_split(uint8_t bus)
{
    fx_group_t group = fx_group_of_bus(bus);
    amy_fx_set_bus_split(group, !fx_group_is_split(group));
}

static void step_comp(uint8_t bus, bus_dyn_comp_field_t field, int change)
{
    bus_dyn_set_comp(bus, field, bus_dyn_get_comp(bus, field) + change);
}

static void step_comp_ratio(uint8_t bus, int dir)
{
    int ratio_x10 = ui_tiered_step(comp_value(bus, BUS_DYN_COMP_RATIO_X10), dir, k_comp_ratio_x10_tiers,
                                   ARRAY_COUNT(k_comp_ratio_x10_tiers));
    bus_dyn_set_comp(bus, BUS_DYN_COMP_RATIO_X10, ratio_x10);
}

static void step_sidechain_filter(uint8_t bus, int dir)
{
    int filter_setting = comp_value(bus, BUS_DYN_COMP_SIDECHAIN_FILTER);
    int side = filter_setting ? sign_of(filter_setting) : dir;
    int distance_from_off = ui_tiered_step(abs(filter_setting), dir * side, k_sidechain_filter_tiers,
                                           ARRAY_COUNT(k_sidechain_filter_tiers));
    bus_dyn_set_comp(bus, BUS_DYN_COMP_SIDECHAIN_FILTER, side * distance_from_off);
}

void fx_menu_edit_value(uint8_t idx, int delta)
{
    int dir = sign_of(delta);
    if (dir == 0) return;

    uint8_t bus = s_page_bus;
    fx_state_t *fx = &amy_fx_bus_state[bus];

    if (is_comp_env_row(idx)) {
        dyn_env_row_edit(BUS_DYN_ENV_COMP(bus), comp_env_row(idx), dir);
        return;
    }

    switch ((fx_menu_item_id_t)idx) {
        case FXI_SPLIT:
            toggle_bus_split(bus);
            break;

        case FXI_DIST_TYPE:
            fx->bus_dist_stage_mask = seq_dist_stage_step(fx->bus_dist_stage_mask, dir);
            amy_fx_push_dist(bus);
            break;
        case FXI_DIST_DRIVE:
            fx->bus_dist_drive = SEQ_CLAMP_U8(fx->bus_dist_drive + dir, DIST_DRIVE_MIN, DIST_DRIVE_MAX);
            amy_fx_push_dist(bus);
            break;
        case FXI_DIST_BITS:
            fx->bus_dist_bits = SEQ_CLAMP_U8(fx->bus_dist_bits + dir, DIST_BITS_MIN, DIST_BITS_MAX);
            amy_fx_push_dist(bus);
            break;
        case FXI_DIST_RATE:
            fx->bus_dist_rate = SEQ_CLAMP_U8(fx->bus_dist_rate + dir, DIST_RATE_MIN, DIST_RATE_MAX);
            amy_fx_push_dist(bus);
            break;
        case FXI_DIST_MIX:
            fx->bus_dist_mix_pct = step_percent(fx->bus_dist_mix_pct, dir * (int)DIST_MIX_STEP);
            amy_fx_push_dist(bus);
            break;

        case FXI_EQ_LOW:
            fx->eq_low_db = step_eq_gain(fx->eq_low_db, dir);
            amy_fx_push_eq(bus);
            break;
        case FXI_EQ_MID:
            fx->eq_mid_db = step_eq_gain(fx->eq_mid_db, dir);
            amy_fx_push_eq(bus);
            break;
        case FXI_EQ_HIGH:
            fx->eq_high_db = step_eq_gain(fx->eq_high_db, dir);
            amy_fx_push_eq(bus);
            break;

        case FXI_CHORUS_LEVEL:
            fx->chorus_level_pct = step_percent(fx->chorus_level_pct, dir * PERCENT_STEP);
            amy_fx_push_chorus(bus);
            break;
        case FXI_CHORUS_RATE:
            step_extended_param(&fx->chorus_rate_centihz, &k_chorus_rate_centihz, dir);
            amy_fx_push_chorus(bus);
            break;
        case FXI_CHORUS_DEPTH:
            step_extended_param(&fx->chorus_depth_pct, &k_chorus_depth_percent, dir);
            amy_fx_push_chorus(bus);
            break;
        case FXI_CHORUS_DELAY:
            step_extended_param(&fx->chorus_delay_samples, &k_chorus_delay_samples, dir);
            amy_fx_push_chorus(bus);
            break;

        case FXI_ECHO_LEVEL:
            fx->echo_level_pct = step_percent(fx->echo_level_pct, dir * PERCENT_STEP);
            amy_fx_push_echo(bus);
            break;
        case FXI_ECHO_FEEDBACK:
            step_extended_param(&fx->echo_feedback_pct, &k_echo_feedback_percent, dir);
            amy_fx_push_echo(bus);
            break;
        case FXI_ECHO_MODE:
            fx->echo_sync = !fx->echo_sync;
            amy_fx_push_echo(bus);
            break;
        case FXI_ECHO_NOTE:
            fx->echo_div = SEQ_CLAMP_U8(fx->echo_div + dir, 0, NOTE_DIV_STD_COUNT - 1);
            amy_fx_push_echo(bus);
            break;
        case FXI_ECHO_TIME:
            step_extended_param(&fx->echo_delay_ms, &k_echo_delay_ms, dir);
            amy_fx_push_echo(bus);
            break;
        case FXI_ECHO_TONE:
            step_extended_param(&fx->echo_tone_pct, &k_echo_tone_percent, dir);
            amy_fx_push_echo(bus);
            break;

        case FXI_REVERB_LEVEL:
            fx->reverb_level_pct = step_percent(fx->reverb_level_pct, dir * PERCENT_STEP);
            amy_fx_push_reverb(bus);
            break;
        case FXI_REVERB_LIVENESS:
            step_extended_param(&fx->reverb_liveness_pct, &k_reverb_liveness_percent, dir);
            amy_fx_push_reverb(bus);
            break;
        case FXI_REVERB_DAMPING:
            step_extended_param(&fx->reverb_damping_pct, &k_reverb_damping_percent, dir);
            amy_fx_push_reverb(bus);
            break;
        case FXI_REVERB_XOVER:
            step_extended_param(&fx->reverb_xover_hz, &k_reverb_crossover_hz, dir);
            amy_fx_push_reverb(bus);
            break;

        case FXI_COMP:
            bus_dyn_set_comp(bus, BUS_DYN_COMP_ON, !bus_dyn_get_comp(bus, BUS_DYN_COMP_ON));
            break;
        case FXI_COMP_THRESHOLD:        step_comp(bus, BUS_DYN_COMP_THR_DB, dir); break;
        case FXI_COMP_RATIO:            step_comp_ratio(bus, dir); break;
        case FXI_COMP_KNEE:             step_comp(bus, BUS_DYN_COMP_KNEE_DB, dir); break;
        case FXI_COMP_MAKEUP:           step_comp(bus, BUS_DYN_COMP_MAKEUP_DB, dir); break;
        case FXI_COMP_MIX:              step_comp(bus, BUS_DYN_COMP_MIX_PCT, dir * PERCENT_STEP); break;
        case FXI_COMP_SIDECHAIN_SOURCE: step_comp(bus, BUS_DYN_COMP_SIDECHAIN_SRC, dir); break;
        case FXI_COMP_SIDECHAIN_FILTER: step_sidechain_filter(bus, dir); break;

        case FXI_LEVEL:
            amy_fx_set_bus_level(bus, SEQ_CLAMP_U8(fx->level_pct + dir * PERCENT_STEP, 0, FX_BUS_LEVEL_MAX_PCT));
            break;
        default:
            break;
    }
}
