/* bus_dyn_duck.c - the note-keyed duck stage (bus_dyn.h). The envelope is
 * stepped once per sub-block in the dB domain (0 = no duck, 1 = full
 * depth); each ducked bus ramps linearly from the previous sub-block's gain
 * to this one's. Render task only. */

#include "bus_dyn_internal.h"

/* log2(10) / 20 in s8.23: dB to the log2 domain exp2_lut takes. */
#define DUCK_DB_TO_LOG2 1393322

typedef enum { DUCK_IDLE = 0, DUCK_ATTACK, DUCK_HOLD, DUCK_RELEASE } duck_stage_t;

/* The raw fields as last seen and what is derived from them. */
static int32_t s_seen[BUS_DYN_DUCK_FIELD_COUNT];
static int32_t s_seen_split;
static bool    s_derived;
static int32_t s_depth_l2;        /* depth, log2 units, s8.23 */
static int32_t s_att_inc;         /* envelope rise per sub-block, s8.23 */
static int32_t s_rel_dec;         /* envelope fall per sub-block, s8.23 */
static int32_t s_hold_subs;       /* sub-blocks at full depth */
static uint32_t s_mask;           /* buses the envelope acts on */
static bool    s_take_hits;       /* duck on and the Drums group split */

/* Envelope and per-bus gain state. */
static duck_stage_t s_stage;
static int32_t s_env;             /* 0..BUS_DYN_UNITY */
static int32_t s_hold_left;
static int32_t s_vel = BUS_DYN_UNITY;   /* depth scale latched at the hit */
static int32_t s_gain[FX_BUS_COUNT] = { [0 ... FX_BUS_COUNT - 1] = BUS_DYN_UNITY };
static bool    s_any_ducked;      /* some s_gain[] is not unity */

static inline int32_t mul_s823(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 23);
}

/* Envelope steps per sub-block for a segment of ms milliseconds; a whole
 * step at 0 ms. */
static int32_t seg_step(int32_t ms)
{
    if (ms <= 0) return BUS_DYN_UNITY;
    int32_t step = (int32_t)((int64_t)BUS_DYN_UNITY * BUS_DYN_SUB * 1000 /
                             ((int64_t)AMY_SAMPLE_RATE * ms));
    return step > 0 ? step : 1;
}

/* Re-derive from the raw fields when one of them changed. */
static void duck_sync(void)
{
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
    s_att_inc   = seg_step(s_seen[BUS_DYN_DUCK_ATTACK]);
    s_rel_dec   = seg_step(s_seen[BUS_DYN_DUCK_RELEASE]);
    s_hold_subs = (int32_t)(((int64_t)s_seen[BUS_DYN_DUCK_HOLD] * AMY_SAMPLE_RATE / 1000 +
                             BUS_DYN_SUB / 2) / BUS_DYN_SUB);
    s_mask      = (uint32_t)s_seen[BUS_DYN_DUCK_MASK] & ~(uint32_t)BUS_DYN_DUCK_NEVER_MASK;
    s_take_hits = s_seen[BUS_DYN_DUCK_ON] && s_seen_split;
}

/* One sub-block of the envelope. */
static void env_step(void)
{
    switch (s_stage) {
    case DUCK_ATTACK:
        s_env += s_att_inc;
        if (s_env >= BUS_DYN_UNITY) {
            s_env = BUS_DYN_UNITY;
            s_hold_left = s_hold_subs;
            s_stage = s_hold_subs > 0 ? DUCK_HOLD : DUCK_RELEASE;
        }
        break;
    case DUCK_HOLD:
        if (--s_hold_left <= 0) s_stage = DUCK_RELEASE;
        break;
    case DUCK_RELEASE:
        s_env -= s_rel_dec;
        if (s_env <= 0) { s_env = 0; s_stage = DUCK_IDLE; }
        break;
    default:
        break;
    }
}

void bus_dyn_duck_apply(bus_dyn_block_t *blk, uint32_t key)
{
    duck_sync();
    /* A hit restarts the envelope from where it stands, at this block's
     * start. Hits are ignored while the duck is off or the Drums group is
     * not split; an envelope already running finishes. */
    if (key && s_take_hits) {
        s_stage = DUCK_ATTACK;
        s_vel = s_seen[BUS_DYN_DUCK_VEL]
              ? (int32_t)(((int64_t)(key & 0x7F) * BUS_DYN_UNITY) / 127) : BUS_DYN_UNITY;
    }
    if (s_stage == DUCK_IDLE && !s_any_ducked) return;

    for (int k = 0; k < BUS_DYN_NSUB; k++) {
        env_step();
        int32_t x = mul_s823(mul_s823(s_depth_l2, s_env), s_vel);
        int32_t g = x > 0 ? exp2_lut(-x) : BUS_DYN_UNITY;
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
