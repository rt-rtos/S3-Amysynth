#include "bus_dyn_internal.h"

#define SHIPPED_DUCK_ERROR_S823 4
#define DUCK_DB_TO_LOG2_S823    (DB_TO_LOG2_S823 + SHIPPED_DUCK_ERROR_S823)
#define X10MS_PER_SECOND        10000

static int32_t s_settings[BUS_DYN_DUCK_FIELD_COUNT];
static int32_t s_drums_split;
static bool    s_settings_loaded;
static log2_s823_t s_depth_log2;
static log2_s823_t s_aim_past_depth_log2;
static int32_t s_attack_subblocks;
static uint32_t s_ducked_buses;
static bool    s_accepts_hits;
static bool    s_gate_mode;
static bool    s_attenuates_between_hits;

static dyn_env_t s_env;
static int32_t s_attack_subblocks_left;
static log2_s823_t s_hit_aim_gain_log2;
static log2_s823_t s_hit_lowest_gain_log2;
static s823_t  s_bus_gain[FX_BUS_COUNT] = { [0 ... FX_BUS_COUNT - 1] = DYN_UNITY_GAIN };
static bool    s_any_bus_ducked;

static int32_t subblocks_rounded_up(int32_t x10ms)
{
    const int32_t units_per_subblock = DYN_SUBBLOCK_FRAMES * X10MS_PER_SECOND;
    return (int32_t)(((int64_t)x10ms * AMY_SAMPLE_RATE + units_per_subblock - 1) / units_per_subblock);
}

static bool reload_settings(void)
{
    bool changed = !s_settings_loaded;
    for (int f = 0; f < BUS_DYN_DUCK_FIELD_COUNT; f++)
        changed |= dyn_reload_if_changed(&s_settings[f], &g_dyn_ui_to_render.duck[f]);
    int32_t drums_split = dyn_load(&g_dyn_ui_to_render.drums_split);
    if (drums_split != s_drums_split) {
        s_drums_split = drums_split;
        changed = true;
    }
    if (!changed) return false;
    s_settings_loaded = true;
    return true;
}

static void refresh_settings(void)
{
    if (dyn_env_reload_settings(&s_env, BUS_DYN_ENV_DUCK)) {
        int32_t subblocks = subblocks_rounded_up(s_env.attack_x10ms);
        s_attack_subblocks = subblocks > 0 ? subblocks : 1;
    }
    if (!reload_settings()) return;
    s_depth_log2 = s_settings[BUS_DYN_DUCK_DEPTH_DB] * DUCK_DB_TO_LOG2_S823;
    s_aim_past_depth_log2 = dyn_env_target_reaching_in_set_time(s_depth_log2);
    s_ducked_buses = (uint32_t)s_settings[BUS_DYN_DUCK_MASK] & ~(uint32_t)DYN_DRUMS_BUS_MASK;
    s_accepts_hits = s_settings[BUS_DYN_DUCK_ON] && s_drums_split;
    s_gate_mode = s_settings[BUS_DYN_DUCK_MODE] != BUS_DYN_DUCK_MODE_DUCK;
    s_attenuates_between_hits = s_gate_mode && s_accepts_hits && s_depth_log2;
}

static void start_attack(uint32_t hit)
{
    s823_t strength = s_settings[BUS_DYN_DUCK_FOLLOWS_VELOCITY]
        ? (s823_t)(((int64_t)(hit & DYN_HIT_VELOCITY_MASK) * S823_ONE) / DYN_VELOCITY_MAX) : S823_ONE;
    s_attack_subblocks_left = s_attack_subblocks;
    s_hit_aim_gain_log2 = -mul_s823(s_aim_past_depth_log2, strength);
    s_hit_lowest_gain_log2 = -mul_s823(s_depth_log2, strength);
}

static void ramp_buses_to(dyn_block_t *block, int subblock, s823_t ducked_gain)
{
    for (uint8_t b = 0; b < block->bus_count; b++) {
        s823_t gain = (s_ducked_buses & (1u << b)) ? ducked_gain : DYN_UNITY_GAIN;
        if (gain == DYN_UNITY_GAIN && s_bus_gain[b] == DYN_UNITY_GAIN) continue;
        SAMPLE *left = dyn_subblock_left(block->bus[b], subblock);
        dyn_gain_ramp_attenuating(left, dyn_right_of(left), s_bus_gain[b], gain);
        s_bus_gain[b] = gain;
    }
}

static void stop_attack_at_lowest_gain(log2_s823_t before)
{
    log2_s823_t lowest = before < s_hit_lowest_gain_log2 ? before : s_hit_lowest_gain_log2;
    if (s_env.gain_log2 < lowest) s_env.gain_log2 = lowest;
}

static log2_s823_t gate_gain_log2(void)
{
    log2_s823_t closed_gain_log2 = -s_depth_log2;
    log2_s823_t opened_by_hit_log2 = -s_env.gain_log2;
    return closed_gain_log2 + opened_by_hit_log2;
}

void dyn_duck_apply(dyn_block_t *block, uint32_t hit)
{
    refresh_settings();
    if (hit && s_accepts_hits) start_attack(hit);
    bool idle = !s_attenuates_between_hits && !s_attack_subblocks_left && !s_env.gain_log2 &&
                !s_env.hold_subblocks_left && !s_any_bus_ducked;
    if (idle) return;

    for (int k = 0; k < DYN_SUBBLOCKS; k++) {
        log2_s823_t target = 0;
        if (s_attack_subblocks_left) {
            s_attack_subblocks_left--;
            target = s_hit_aim_gain_log2;
        }
        log2_s823_t before = s_env.gain_log2;
        bool attacking = dyn_env_step_toward(&s_env, target);
        if (attacking) stop_attack_at_lowest_gain(before);

        log2_s823_t gain_log2 = s_env.gain_log2;
        if (s_gate_mode) {
            gain_log2 = s_accepts_hits ? gate_gain_log2() : 0;
            if (gain_log2 > 0) gain_log2 = 0;
        }
        s823_t gain = gain_log2 ? exp2_lut(gain_log2) : DYN_UNITY_GAIN;
        ramp_buses_to(block, k, gain);
    }
    s_any_bus_ducked = false;
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) s_any_bus_ducked |= s_bus_gain[b] != DYN_UNITY_GAIN;
}
