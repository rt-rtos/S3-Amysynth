/* bus_dyn_duck.c - the note-keyed duck stage and its Gate mode (bus_dyn.h).
 * The shared envelope is stepped once per sub-block toward the hit's target
 * while its gate is open, then toward 0; the gain is the envelope's
 * reduction (Duck) or the floor less it (Gate), and each masked bus ramps
 * linearly from the previous sub-block's gain to this one's. Render task
 * only. */

#include "bus_dyn_internal.h"

/* log2(10) / 20 in s8.23: dB to the log2 domain exp2_lut takes. */
#define DUCK_DB_TO_LOG2 1393322

/* The raw fields as last seen and what is derived from them. */
static int32_t s_seen[BUS_DYN_DUCK_FIELD_COUNT];
static int32_t s_seen_split;
static bool    s_derived;
static int32_t s_depth_l2;        /* depth, log2 units, s8.23 */
static int32_t s_depth_ovr;       /* depth / 0.9: the gate's target */
static int32_t s_gate_subs;       /* the attack time in whole sub-blocks, >= 1 */
static uint32_t s_mask;           /* buses the envelope acts on */
static bool    s_take_hits;       /* duck on and the Drums group split */
static bool    s_gate_mode;       /* duck_mode Gate */
static bool    s_floor_on;        /* Gate, taking hits, depth > 0: the buses sit below unity */

/* Envelope and per-bus gain state. */
static dyn_env_t s_env;
static int32_t s_gate;            /* sub-blocks left with the hit's target */
static int32_t s_target;          /* -depth / 0.9 x velocity, latched at the hit */
static int32_t s_floor;           /* -depth x velocity: where the attack stops */
static int32_t s_gain[FX_BUS_COUNT] = { [0 ... FX_BUS_COUNT - 1] = BUS_DYN_UNITY };
static bool    s_any_ducked;      /* some s_gain[] is not unity */

static inline int32_t mul_s823(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 23);
}

/* Re-derive from the raw fields when one of them changed. */
static void duck_sync(void)
{
    if (dyn_env_sync(&s_env, BUS_DYN_ENV_DUCK)) {
        int32_t g = (int32_t)(((int64_t)s_env.seen[0] * AMY_SAMPLE_RATE + BUS_DYN_SUB * 10000 - 1) /
                              (BUS_DYN_SUB * 10000));
        s_gate_subs = g > 0 ? g : 1;
    }
    bool changed = !s_derived;
    for (int f = 0; f < BUS_DYN_DUCK_FIELD_COUNT; f++) {
        int32_t v = bus_dyn_rt_load(&g_bus_dyn_rt.duck[f]);
        if (v != s_seen[f]) { s_seen[f] = v; changed = true; }
    }
    int32_t split = bus_dyn_rt_load(&g_bus_dyn_rt.split_ok);
    if (split != s_seen_split) { s_seen_split = split; changed = true; }
    if (!changed) return;
    s_derived   = true;
    s_depth_l2  = s_seen[BUS_DYN_DUCK_DEPTH] * DUCK_DB_TO_LOG2;
    s_depth_ovr = (int32_t)((int64_t)s_depth_l2 * 10 / 9);
    s_mask      = (uint32_t)s_seen[BUS_DYN_DUCK_MASK] & ~(uint32_t)BUS_DYN_DUCK_NEVER_MASK;
    s_take_hits = s_seen[BUS_DYN_DUCK_ON] && s_seen_split;
    s_gate_mode = s_seen[BUS_DYN_DUCK_MODE] != 0;
    s_floor_on  = s_gate_mode && s_take_hits && s_depth_l2;
}

void bus_dyn_duck_apply(bus_dyn_block_t *blk, uint32_t key)
{
    duck_sync();
    /* A hit reopens the gate from where the envelope stands, at this block's
     * start. Hits are ignored while the duck is off or the Drums group is
     * not split; an envelope already running finishes. */
    if (key && s_take_hits) {
        int32_t vel = s_seen[BUS_DYN_DUCK_VEL]
                    ? (int32_t)(((int64_t)(key & 0x7F) * BUS_DYN_UNITY) / 127) : BUS_DYN_UNITY;
        s_gate   = s_gate_subs;
        s_target = -mul_s823(s_depth_ovr, vel);
        s_floor  = -mul_s823(s_depth_l2, vel);
    }
    if (!s_floor_on && !s_gate && !s_env.r && !s_env.hold_left && !s_any_ducked) return;

    for (int k = 0; k < BUS_DYN_NSUB; k++) {
        int32_t t = 0;
        if (s_gate) { s_gate--; t = s_target; }
        int32_t r0 = s_env.r;
        if (dyn_env_step(&s_env, t)) {
            /* The attack stops at the floor, and never pulls r back up to it. */
            int32_t lo = r0 < s_floor ? r0 : s_floor;
            if (s_env.r < lo) s_env.r = lo;
        }
        /* Gate: the floor opened by r, never above unity (r can sit below a
         * Depth just lowered). Unity while not taking hits. */
        int32_t x = s_env.r;
        if (s_gate_mode) {
            x = s_take_hits ? -s_depth_l2 - s_env.r : 0;
            if (x > 0) x = 0;
        }
        int32_t g = x ? exp2_lut(x) : BUS_DYN_UNITY;
        for (uint8_t b = 0; b < blk->nb; b++) {
            int32_t target = (s_mask & (1u << b)) ? g : BUS_DYN_UNITY;
            if (target == BUS_DYN_UNITY && s_gain[b] == BUS_DYN_UNITY) continue;
            int32_t *l = blk->buf[b] + k * BUS_DYN_SUB;
            dyn_ramp2_cut(l, l + BUS_DYN_BS, s_gain[b], target);
            s_gain[b] = target;
        }
    }
    s_any_ducked = false;
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) s_any_ducked |= s_gain[b] != BUS_DYN_UNITY;
}
